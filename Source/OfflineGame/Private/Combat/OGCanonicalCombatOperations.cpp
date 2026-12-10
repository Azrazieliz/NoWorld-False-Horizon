#include "Combat/OGCanonicalCombatOperations.h"
#include "Runtime/OGFoundationCharacterRuntime.h"
#include "Persistence/OGWorldStore.h"
#include "Events/OGWorldEvent.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
bool ReadParticipant(IOGWorldStore& Store,const FOGCombatUnitState& Unit,TSharedPtr<FJsonObject>& State,FString& Error)
{
    bool Found=false; FName Kind; FString Json; int64 Revision=0;
    if (!Unit.UnitEntityId.IsValid() || !Unit.IdentityId.IsValid() || !Unit.SkillSet.CurrentForm.IsValid())
    { Error=TEXT("Canonical operation participant has incomplete identity."); return false; }
    if (!Store.TryReadEntity(Unit.UnitEntityId,Found,Kind,Json,Revision,Error)) return false;
    if (!Found || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),State) || !State ||
        State->HasField(TEXT("diagnosticFixture")))
    { Error=TEXT("Canonical operation requires an actual existing character record."); return false; }
    FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(Unit.UnitEntityId,Found,Copy,Error)) return false;
    if (Found && (Copy.IdentityId!=Unit.IdentityId || Copy.ActiveVersionId!=Unit.SkillSet.CurrentForm ||
        Copy.LifecycleState!=TEXT("active")))
    { Error=TEXT("Canonical operation participant no longer matches its admitted Manifestation."); return false; }
    return true;
}
bool ReadInjury(const TSharedPtr<FJsonObject>& State,FString& Name,int32& Severity,FString& Error)
{
    Name.Reset(); Severity=0; double Number=0;
    if (State->HasField(TEXT("injury_state")) && !State->TryGetStringField(TEXT("injury_state"),Name))
    { Error=TEXT("Existing injury state is invalid."); return false; }
    if (State->HasField(TEXT("injury_severity_bps")) &&
        (!State->TryGetNumberField(TEXT("injury_severity_bps"),Number) || !FMath::IsFinite(Number) ||
         Number<0 || Number>10000 || static_cast<int32>(Number)!=Number))
    { Error=TEXT("Existing injury severity is invalid."); return false; }
    Severity=static_cast<int32>(Number); return true;
}
}

bool FOGCanonicalCombatOperations::Validate(const FOGNativeAbilityEffectOperation& Op,bool& Harmful,FString& Error)
{
    Harmful=false; Error.Reset();
    if (Op.Operation!=EOGNativeEffectOperation::CanonicalOperation || Op.CanonicalOperationVersion!=1 ||
        Op.Id!=FOGContentId(TEXT("core:operation.character_injury")))
    { Error=TEXT("No compatible installed canonical operation handler for this ID/version."); return false; }
    if (Op.CanonicalState.IsNone() || Op.CanonicalMagnitudeBps<0 || Op.CanonicalMagnitudeBps>10000 ||
        Op.Stacks!=1 || Op.MaximumRemovals!=1 || Op.bOnlyOwnSource ||
        Op.DispelSelection!=EOGNativeDispelSelection::Any || !Op.RemovalPriority.SourceRuleId.IsEmpty() ||
        Op.RemovalPriority.Authority!=0 || Op.RemovalPriority.Specificity!=0 || Op.RemovalPriority.SourceRank!=0)
    { Error=TEXT("Character injury requires a typed authored state and severity, without unrelated stack/dispel instructions."); return false; }
    Harmful=Op.CanonicalMagnitudeBps>0; return true;
}

bool FOGCanonicalCombatOperations::Execute(IOGWorldStore& Store,const FOGEntityId& BattleId,
    const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Source,const FOGCombatUnitState& Target,
    const FOGNativeAbilityEffectOperation& Op,int32 Index,int64 Tick,FOGEntityId& Receipt,FString& Error)
{
    Receipt=FOGEntityId(); bool Harmful=false;
    if (!Validate(Op,Harmful,Error)) return false;
    FOGCanonicalReadStamp Stamp;
    if (!IsInGameThread() || !Store.IsWriteTransactionActive() || !Store.TryGetActiveTransactionReadStamp(Stamp) ||
        !BattleId.IsValid() || !Action.ActionId.IsValid() || Source.UnitEntityId!=Action.SourceUnitId ||
        !Action.SkillId.IsValid() || Index<0 || Tick<0 ||
        (Op.bToSource?Target.UnitEntityId!=Action.SourceUnitId:!Action.TargetUnitIds.Contains(Target.UnitEntityId)))
    { Error=TEXT("Canonical operations require the admitted source, target and active owner transaction."); return false; }
    TSharedPtr<FJsonObject> SourceState,TargetState;
    if (!ReadParticipant(Store,Source,SourceState,Error) || !ReadParticipant(Store,Target,TargetState,Error)) return false;
    FString Before; int32 BeforeSeverity=0;
    if (!ReadInjury(TargetState,Before,BeforeSeverity,Error)) return false;
    const FString Key=TEXT("combat.canonical_operation|")+BattleId.ToString()+TEXT("|")+Action.ActionId.ToString()+
        TEXT("|")+LexToString(Index)+TEXT("|")+Target.UnitEntityId.ToString();
    FGuid Id;
    if (!FGuid::ParseExact(FMD5::HashAnsiString(*Key),EGuidFormats::Digits,Id) || !Id.IsValid())
    { Error=TEXT("Cannot derive canonical operation identity."); return false; }
    const FOGEntityId EventId(Id); bool Found=false; FOGWorldEvent Previous;
    if (!Store.TryReadWorldEvent(EventId,Found,Previous,Error)) return false;
    if (Found) { Error=TEXT("This authored operation was already committed for this action and target."); return false; }
    FOGFoundationCharacterContext Context; Context.EntityId=Target.UnitEntityId;
    if (!FOGFoundationCharacterRuntime(Store).SetInjury(Context,Op.CanonicalState,Op.CanonicalMagnitudeBps,EventId,Tick,Error)) return false;
    TSharedPtr<FJsonObject> AfterState; FString After; int32 AfterSeverity=0;
    if (!ReadParticipant(Store,Target,AfterState,Error) || !ReadInjury(AfterState,After,AfterSeverity,Error)) return false;
    if (FName(*After)!=Op.CanonicalState || AfterSeverity!=Op.CanonicalMagnitudeBps)
    { Error=TEXT("Canonical injury mutation did not produce its declared consequence."); return false; }
    auto Payload=MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("battle_id"),BattleId.ToString());
    Payload->SetStringField(TEXT("action_id"),Action.ActionId.ToString());
    Payload->SetStringField(TEXT("source_unit_id"),Source.UnitEntityId.ToString());
    Payload->SetStringField(TEXT("target_unit_id"),Target.UnitEntityId.ToString());
    Payload->SetStringField(TEXT("source_identity_id"),Source.IdentityId.ToString());
    Payload->SetStringField(TEXT("source_version_id"),Source.SkillSet.CurrentForm.ToString());
    Payload->SetStringField(TEXT("target_identity_id"),Target.IdentityId.ToString());
    Payload->SetStringField(TEXT("target_version_id"),Target.SkillSet.CurrentForm.ToString());
    Payload->SetStringField(TEXT("skill_id"),Action.SkillId.ToString());
    Payload->SetStringField(TEXT("operation_id"),Op.Id.ToString());
    Payload->SetNumberField(TEXT("operation_version"),Op.CanonicalOperationVersion);
    Payload->SetNumberField(TEXT("operation_index"),Index);
    Payload->SetStringField(TEXT("injury_state_before"),Before);
    Payload->SetStringField(TEXT("injury_state_after"),After);
    Payload->SetNumberField(TEXT("injury_severity_before_bps"),BeforeSeverity);
    Payload->SetNumberField(TEXT("injury_severity_after_bps"),AfterSeverity);
    FOGWorldEvent Event; Event.EventId=EventId; Event.EventType=TEXT("combat.canonical_operation");
    Event.WorldTick=Tick; Event.PrimaryEntity=Target.UnitEntityId; Event.RelatedEntities.Add(BattleId);
    Event.RelatedEntities.AddUnique(Source.UnitEntityId); Event.RelatedEntities.AddUnique(Target.UnitEntityId);
    Event.bChronicleEligible=true;
    if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Event.PayloadJson)) || !Store.AppendWorldEvent(Event,Error))
    { if (Error.IsEmpty()) Error=TEXT("Cannot record canonical operation receipt."); return false; }
    Receipt=EventId; return true;
}
