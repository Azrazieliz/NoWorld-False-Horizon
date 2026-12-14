#include "Combat/OGCanonicalCombatOperations.h"
#include "Combat/OGCombatLog.h"
#include "World/OGOwnedEquipmentService.h"
#include "World/OGItemDurabilityState.h"
#include "World/OGPhysicalItemStack.h"
#include "Progression/OGCharacterDevelopmentService.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Math/OGCheckedCombatClock.h"
#include "Runtime/OGFoundationCharacterRuntime.h"
#include "Persistence/OGWorldStore.h"
#include "Events/OGWorldEvent.h"
#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
using FDurabilityMutation=TFunctionRef<bool(const FOGEntityId& Wearer,const FOGEntityId& Item,int32 Amount,
    bool Restore,const FOGEntityId& SourceEvent,int64 Tick,FString& Error)>;

bool BuildOperationReceiptId(const FOGEntityId& Battle,const FOGEntityId& Action,int32 Index,
    const FOGEntityId& Target,FOGEntityId& Out)
{
    const FString Key=TEXT("combat.canonical_operation|")+Battle.ToString()+TEXT("|")+Action.ToString()+
        TEXT("|")+LexToString(Index)+TEXT("|")+Target.ToString();
    FGuid Id;
    if (!FGuid::ParseExact(FMD5::HashAnsiString(*Key),EGuidFormats::Digits,Id) || !Id.IsValid()) return false;
    Out=FOGEntityId(Id);
    return true;
}

bool ReadParticipant(IOGWorldStore& Store,const FOGCombatUnitState& Unit,int64 Tick,
    TSharedPtr<FJsonObject>& State,FString& Error)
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
    if (Found!=(Kind==TEXT("character_manifestation")) ||
        (Found && (Copy.ManifestationId!=Unit.UnitEntityId || Copy.IdentityId!=Unit.IdentityId ||
            Copy.ActiveVersionId!=Unit.SkillSet.CurrentForm || !Copy.IsLiveLifecycle() ||
            Copy.AcquisitionWorldTick<0 || Copy.AcquisitionWorldTick>Tick)))
    { Error=TEXT("Canonical operation participant no longer matches its admitted Manifestation."); return false; }
    return !Found || FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,Tick,Error);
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

bool IsInjury(const FOGNativeAbilityEffectOperation& Op)
{ return Op.Id==FOGContentId(TEXT("core:operation.character_injury")); }
bool IsEquipmentDamage(const FOGNativeAbilityEffectOperation& Op)
{ return Op.Id==FOGContentId(TEXT("core:operation.equipment_damage")); }
bool IsEquipmentRestore(const FOGNativeAbilityEffectOperation& Op)
{ return Op.Id==FOGContentId(TEXT("core:operation.equipment_restore")); }

void WriteEquipmentStats(FJsonObject& Out,const TCHAR* Suffix,const FOGCombatUnitState& Unit)
{
    const FString S(Suffix);
    Out.SetStringField(TEXT("max_hp_exact_")+S,Unit.Stats.MaxHp.ToExactString());
    Out.SetStringField(TEXT("hp_exact_")+S,Unit.CurrentHp.ToExactString());
    Out.SetStringField(TEXT("attack_exact_")+S,Unit.Stats.Attack.ToExactString());
    Out.SetStringField(TEXT("defense_exact_")+S,Unit.Stats.Defense.ToExactString());
    Out.SetNumberField(TEXT("speed_")+S,Unit.Stats.Speed);
    Out.SetStringField(TEXT("default_action_delay_exact_")+S,LexToString(Unit.DefaultActionDelay));
}

// The current managed equipment resolver is the actual authority for an
// owned Manifestation's additive equipment stats. Do not silently drop an
// item belonging to a different native resolver when reprojecting a fight.
bool ProjectEquipment(IOGWorldStore& Store,const FOGEquipmentCatalog& Catalog,
    const FOGCharacterManifestationRecord& Copy,FOGCombatUnitState& Unit,int64 Tick,FString& Error)
{
    if (!Unit.bHasEquipmentStatProjection)
    { Error=TEXT("Equipment consequence requires the admitted base-stat projection."); return false; }
    TArray<FOGEquipmentBindingRecord> Bindings;
    if (!Store.ListEquipmentBindings(Copy.ManifestationId,Bindings,Error)) return false;
    for (const auto& Binding:Bindings)
    {
        bool Found=false; FOGItemInstanceRecord Item;
        TArray<FOGItemModifierRecord> Modifiers;
        if (!Store.TryReadItemInstance(Binding.ItemId,Found,Item,Error)) return false;
        if (!Found || !Catalog.FindRule(Copy,Binding.SlotId,Item))
        { Error=TEXT("Equipment consequence requires the exact installed rule for every bound item."); return false; }
        // Reprojection replaces all managed equipment stats. A different
        // slot's future custody or condition cannot become part of this action.
        bool Available=false;
        if (!FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error)) return false;
        if (!Available)
        { Error=TEXT("Equipment consequence cannot use a slot from after the action."); return false; }
        if (!Store.ListItemModifiers(Item.ItemId,Modifiers,Error)) return false;
        if (!Modifiers.IsEmpty())
        { Error=TEXT("An equipment modifier requires its own admitted stat resolver."); return false; }
    }
    return FOGOwnedEquipmentService(Store).ProjectCombatUnit(Unit,Catalog,Error) &&
        FOGCharacterDevelopmentService(Store).ProjectCombatUnit(Unit,Error,TOptional<int64>(Tick));
}

bool ApplyEquipment(IOGWorldStore& Store,const FOGEquipmentCatalog* AdmittedEquipment,
    const FOGNativeAbilityEffectOperation& Op,const FOGCombatUnitState& Target,
    const FOGEntityId& EventId,int64 Tick,FOGCombatUnitState& Candidate,
    FJsonObject& Payload,FOGEntityId& ChangedItem,bool& Changed,FString& Error,FDurabilityMutation MutateDurability)
{
    bool Found=false; FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(Target.UnitEntityId,Found,Copy,Error)) return false;
    if (!Found || Copy.ManifestationId!=Target.UnitEntityId || Copy.IdentityId!=Target.IdentityId || Copy.ActiveVersionId!=Target.SkillSet.CurrentForm ||
        !Copy.IsLiveLifecycle() || Copy.AcquisitionWorldTick<0 || Copy.AcquisitionWorldTick>Tick)
    { Error=TEXT("This participant requires its own admitted equipment stat resolver."); return false; }
    if (!FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,Tick,Error)) return false;
    FOGEquipmentCatalog Published;
    // Never initiate bundle discovery/publication in an accepted action transaction.
    if (!AdmittedEquipment && !FOGEquipmentCatalog::LoadInstalled(Published,Error,false)) return false;
    const auto& Catalog=AdmittedEquipment?*AdmittedEquipment:Published;
    if (!Catalog.Validate(Error)) return false;
    if (!Catalog.Slots.ContainsByPredicate([&](const auto& Slot)
        { return Slot.IdentityId==Copy.IdentityId && Slot.VersionId==Copy.ActiveVersionId &&
            Slot.SlotId==Op.CanonicalEquipmentSlot; }))
    { Error=TEXT("Canonical equipment slot is not authored for the admitted target Version."); return false; }
    FOGEquipmentBindingRecord Binding;
    if (!Store.TryReadEquipmentBinding(Target.UnitEntityId,Op.CanonicalEquipmentSlot,Found,Binding,Error)) return false;
    Payload.SetStringField(TEXT("equipment_slot_id"),Op.CanonicalEquipmentSlot.ToString());
    if (!Found)
    {
        if (!Op.bAllowEmptyEquipmentSlot)
        { Error=TEXT("The required authored equipment slot is empty."); return false; }
        Payload.SetStringField(TEXT("equipment_outcome"),TEXT("empty_slot"));
        Changed=false; return true;
    }
    auto Before=Target;
    if (!ProjectEquipment(Store,Catalog,Copy,Before,Tick,Error)) return false;
    if (!FOGCombatStats::StaticStruct()->CompareScriptStruct(&Before.Stats,&Target.Stats,0))
    { Error=TEXT("The encounter's equipment/development stat projection is stale."); return false; }
    FOGItemInstanceRecord Item;
    if (!Store.TryReadItemInstance(Binding.ItemId,Found,Item,Error) || !Found)
    { if (Error.IsEmpty()) Error=TEXT("Equipment binding has no canonical item."); return false; }
    FOGItemDurabilityState Prior;
    if (!FOGItemDurabilityState::Read(Item.DurabilityStateJson,Prior,Error)) return false;
    const bool Restore=IsEquipmentRestore(Op);
    if (!MutateDurability(Target.UnitEntityId,Item.ItemId,Op.CanonicalMagnitudeBps,Restore,EventId,Tick,Error)) return false;
    FOGItemInstanceRecord AfterItem; FOGItemDurabilityState After;
    if (!Store.TryReadItemInstance(Item.ItemId,Found,AfterItem,Error) || !Found ||
        !FOGItemDurabilityState::Read(AfterItem.DurabilityStateJson,After,Error)) return false;
    if (AfterItem.OwnerEntityId!=Item.OwnerEntityId || AfterItem.DefinitionId!=Item.DefinitionId)
    { Error=TEXT("Equipment operation changed item identity or ownership."); return false; }
    if (!ProjectEquipment(Store,Catalog,Copy,Candidate,Tick,Error) || Candidate.Stats.MaxHp.GetSign()<=0)
    { if (Error.IsEmpty()) Error=TEXT("The resulting equipment stats cannot be represented."); return false; }

    // Existing ordinary vitality policy: changed maximum cannot create HP;
    // any excess is removed only when the maximum actually decreases.
    if (FOGLargeNumber::Compare(Candidate.CurrentHp,Candidate.Stats.MaxHp)>0 &&
        FOGLargeNumber::Compare(Candidate.Stats.MaxHp,Target.Stats.MaxHp)<0)
        Candidate.CurrentHp=Candidate.Stats.MaxHp;

    // Preserve the original admitted positive-delay/speed ratio, rather than
    // repeatedly rounding from the last damaged projection. Existing pending
    // scheduled actions are not rescheduled by an equipment mutation.
    if (Candidate.EquipmentDelayReference<=0)
    {
        Candidate.EquipmentDelayReference=Target.DefaultActionDelay;
        Candidate.EquipmentSpeedReference=Target.Stats.Speed;
    }
    if (Candidate.EquipmentSpeedReference>0 &&
        !OGCheckedCombatClock::TryScaleDelay(Candidate.EquipmentDelayReference,
            Candidate.EquipmentSpeedReference,FMath::Max(1,Candidate.Stats.Speed),Candidate.DefaultActionDelay))
    { Error=TEXT("Equipment consequence exceeds the existing action-delay representation."); return false; }
    ChangedItem=Item.ItemId;
    Changed=Prior.ConditionBps!=After.ConditionBps || Prior.bBroken!=After.bBroken;
    Payload.SetStringField(TEXT("equipment_outcome"),Changed?TEXT("condition_changed"):TEXT("condition_unchanged"));
    Payload.SetStringField(TEXT("item_id"),Item.ItemId.ToString());
    Payload.SetStringField(TEXT("item_definition_id"),Item.DefinitionId.ToString());
    Payload.SetNumberField(TEXT("condition_before_bps"),Prior.ConditionBps);
    Payload.SetNumberField(TEXT("condition_after_bps"),After.ConditionBps);
    Payload.SetBoolField(TEXT("broken_before"),Prior.bBroken);
    Payload.SetBoolField(TEXT("broken_after"),After.bBroken);
    WriteEquipmentStats(Payload,TEXT("before"),Target);
    WriteEquipmentStats(Payload,TEXT("after"),Candidate);
    return true;
}
}

bool FOGCanonicalCombatOperations::Validate(const FOGNativeAbilityEffectOperation& Op,bool& Harmful,FString& Error)
{
    Harmful=false; Error.Reset();
    if (Op.Operation!=EOGNativeEffectOperation::CanonicalOperation || Op.CanonicalOperationVersion!=1 ||
        (!IsInjury(Op) && !IsEquipmentDamage(Op) && !IsEquipmentRestore(Op)))
    { Error=TEXT("No compatible installed canonical operation handler for this ID/version."); return false; }
    if (Op.Stacks!=1 || Op.MaximumRemovals!=1 || Op.bOnlyOwnSource ||
        Op.DispelSelection!=EOGNativeDispelSelection::Any || !Op.RemovalPriority.SourceRuleId.IsEmpty() ||
        Op.RemovalPriority.Authority!=0 || Op.RemovalPriority.Specificity!=0 || Op.RemovalPriority.SourceRank!=0)
    { Error=TEXT("Canonical operations cannot carry unrelated stack/dispel instructions."); return false; }
    if (IsInjury(Op))
    {
        if (Op.CanonicalState.IsNone() || Op.CanonicalMagnitudeBps<0 || Op.CanonicalMagnitudeBps>10000 ||
            !Op.CanonicalEquipmentSlot.IsEmpty() || Op.bAllowEmptyEquipmentSlot)
        { Error=TEXT("Character injury requires its typed authored state and severity only."); return false; }
        Harmful=Op.CanonicalMagnitudeBps>0; return true;
    }
    if (!Op.CanonicalState.IsNone() || Op.CanonicalMagnitudeBps<=0 || Op.CanonicalMagnitudeBps>10000 ||
        !Op.CanonicalEquipmentSlot.IsValid())
    { Error=TEXT("Equipment operation requires an exact authored slot and positive condition change."); return false; }
    Harmful=IsEquipmentDamage(Op); return true;
}

bool FOGCanonicalCombatOperations::ReadVerifiedReceipt(IOGWorldStore& Store,const FOGEntityId& BattleId,
    const FOGCombatLogEvent& Log,int64 LatestTick,FOGWorldEvent& Receipt,FString& Error)
{
    bool Found=false;
    if (!Store.TryReadWorldEvent(Log.CanonicalReceiptId,Found,Receipt,Error)) return false;
    TSharedPtr<FJsonObject> Payload;
    FString Battle,Source,Target,Skill,ActionText;
    FGuid ActionId; double Index=-1;
    FOGEntityId Expected;
    if (Log.Type!=EOGCombatLogEventType::CanonicalOperationApplied || !Log.CanonicalReceiptId.IsValid() ||
        !Found || Receipt.EventId!=Log.CanonicalReceiptId || Receipt.EventType!=TEXT("combat.canonical_operation") ||
        Receipt.WorldTick<0 || Receipt.WorldTick>LatestTick || Receipt.PrimaryEntity!=Log.TargetUnitId ||
        !Receipt.RelatedEntities.Contains(BattleId) || !Receipt.RelatedEntities.Contains(Log.SourceUnitId) ||
        !Receipt.RelatedEntities.Contains(Log.TargetUnitId) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Payload) || !Payload ||
        !Payload->TryGetStringField(TEXT("battle_id"),Battle) || Battle!=BattleId.ToString() ||
        !Payload->TryGetStringField(TEXT("source_unit_id"),Source) || Source!=Log.SourceUnitId.ToString() ||
        !Payload->TryGetStringField(TEXT("target_unit_id"),Target) || Target!=Log.TargetUnitId.ToString() ||
        !Payload->TryGetStringField(TEXT("skill_id"),Skill) || Skill!=Log.SkillId.ToString() ||
        !Payload->TryGetStringField(TEXT("action_id"),ActionText) || !FGuid::Parse(ActionText,ActionId) || !ActionId.IsValid() ||
        !Payload->HasTypedField<EJson::Number>(TEXT("operation_index")) ||
        !Payload->TryGetNumberField(TEXT("operation_index"),Index) ||
        !FMath::IsFinite(Index) || Index<0 || Index>MAX_int32 || Index!=static_cast<int32>(Index) ||
        !BuildOperationReceiptId(BattleId,FOGEntityId(ActionId),static_cast<int32>(Index),Log.TargetUnitId,Expected) ||
        Expected!=Log.CanonicalReceiptId)
    { Error=TEXT("Canonical operation receipt does not match the accepted action consequence."); return false; }
    // An unnumbered legacy receipt remains readable only as a raw legacy
    // event. An archived endpoint must always match both immutable fields.
    if (Log.PayloadJson!=TEXT("{}") || Payload->HasField(TEXT("combat_sequence_exact")) ||
        Payload->HasField(TEXT("combat_occurrence_exact")))
    {
        FString Sequence,Occurrence;
        int64 Ordinal=0;
        if (!Payload->TryGetStringField(TEXT("combat_sequence_exact"),Sequence) || Sequence!=LexToString(Log.Sequence) ||
            !Payload->TryGetStringField(TEXT("combat_occurrence_exact"),Occurrence) ||
            !LexTryParseString(Ordinal,*Occurrence) || Ordinal<=0 || Ordinal-1>Log.Sequence ||
            Occurrence!=LexToString(Ordinal) || Log.PayloadJson!=FOGCombatLog::OperationEvidence(Ordinal))
        { Error=TEXT("The retained operation is not the committed encounter occurrence at this position."); return false; }
    }
    return true;
}

namespace
{
bool ExecuteCanonicalOperation(IOGWorldStore& Store,const FOGEntityId& BattleId,
    const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Source,FOGCombatUnitState& Target,
    const FOGNativeAbilityEffectOperation& Op,int32 Index,int64 Tick,FOGEntityId& Receipt,FString& Error,
    const FOGEquipmentCatalog* AdmittedEquipment,FDurabilityMutation MutateDurability)
{
    Receipt=FOGEntityId(); bool Harmful=false;
    if (!FOGCanonicalCombatOperations::Validate(Op,Harmful,Error)) return false;
    FOGCanonicalReadStamp Stamp;
    if (!IsInGameThread() || !Store.IsWriteTransactionActive() || !Store.TryGetActiveTransactionReadStamp(Stamp) ||
        !BattleId.IsValid() || !Action.ActionId.IsValid() || Source.UnitEntityId!=Action.SourceUnitId ||
        !Action.SkillId.IsValid() || Index<0 || Tick<0 ||
        (Action.CanonicalOperationSequence==INDEX_NONE ? Action.CanonicalOperationOrdinal!=0 :
            (Action.CanonicalOperationSequence<0 || Action.CanonicalOperationSequence>=MAX_int64 ||
                Action.CanonicalOperationOrdinal<=0 || Action.CanonicalOperationOrdinal-1>Action.CanonicalOperationSequence)) ||
        (Op.bToSource?Target.UnitEntityId!=Action.SourceUnitId:!Action.TargetUnitIds.Contains(Target.UnitEntityId)))
    { Error=TEXT("Canonical operations require the admitted source, target and active owner transaction."); return false; }
    TSharedPtr<FJsonObject> SourceState,TargetState;
    if (!ReadParticipant(Store,Source,Tick,SourceState,Error) || !ReadParticipant(Store,Target,Tick,TargetState,Error)) return false;
    FOGEntityId EventId;
    if (!BuildOperationReceiptId(BattleId,Action.ActionId,Index,Target.UnitEntityId,EventId))
    { Error=TEXT("Cannot derive canonical operation identity."); return false; }
    bool Found=false; FOGWorldEvent Previous;
    if (!Store.TryReadWorldEvent(EventId,Found,Previous,Error)) return false;
    if (Found) { Error=TEXT("This authored operation was already committed for this action and target."); return false; }
    auto Payload=MakeShared<FJsonObject>();
    auto Candidate=Target;
    FOGEntityId ChangedItem; bool Changed=true;
    if (IsInjury(Op))
    {
        FString Before; int32 BeforeSeverity=0;
        if (!ReadInjury(TargetState,Before,BeforeSeverity,Error)) return false;
        FOGFoundationCharacterContext Context; Context.EntityId=Target.UnitEntityId;
        if (!FOGFoundationCharacterRuntime(Store).SetInjury(Context,Op.CanonicalState,Op.CanonicalMagnitudeBps,EventId,Tick,Error,true)) return false;
        TSharedPtr<FJsonObject> AfterState; FString After; int32 AfterSeverity=0;
        if (!ReadParticipant(Store,Target,Tick,AfterState,Error) || !ReadInjury(AfterState,After,AfterSeverity,Error)) return false;
        if (FName(*After)!=Op.CanonicalState || AfterSeverity!=Op.CanonicalMagnitudeBps)
        { Error=TEXT("Canonical injury mutation did not produce its declared consequence."); return false; }
        Changed=FName(*Before)!=FName(*After) || BeforeSeverity!=AfterSeverity;
        Payload->SetStringField(TEXT("injury_outcome"),Changed?TEXT("injury_changed"):TEXT("injury_unchanged"));
        Payload->SetStringField(TEXT("injury_state_before"),Before);
        Payload->SetStringField(TEXT("injury_state_after"),After);
        Payload->SetNumberField(TEXT("injury_severity_before_bps"),BeforeSeverity);
        Payload->SetNumberField(TEXT("injury_severity_after_bps"),AfterSeverity);
    }
    else if (!ApplyEquipment(Store,AdmittedEquipment,Op,Target,EventId,Tick,Candidate,*Payload,ChangedItem,Changed,Error,
        MutateDurability)) return false;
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
    if (Action.CanonicalOperationSequence>=0)
    {
        Payload->SetStringField(TEXT("combat_sequence_exact"),LexToString(Action.CanonicalOperationSequence));
        Payload->SetStringField(TEXT("combat_occurrence_exact"),LexToString(Action.CanonicalOperationOrdinal));
    }
    FOGWorldEvent Event; Event.EventId=EventId; Event.EventType=TEXT("combat.canonical_operation");
    Event.WorldTick=Tick; Event.PrimaryEntity=Target.UnitEntityId; Event.RelatedEntities.Add(BattleId);
    Event.RelatedEntities.AddUnique(Source.UnitEntityId); Event.RelatedEntities.AddUnique(Target.UnitEntityId);
    if (ChangedItem.IsValid()) Event.RelatedEntities.AddUnique(ChangedItem);
    Event.bChronicleEligible=Changed;
    if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Event.PayloadJson)) || !Store.AppendWorldEvent(Event,Error))
    { if (Error.IsEmpty()) Error=TEXT("Cannot record canonical operation receipt."); return false; }
    Target=MoveTemp(Candidate);
    Receipt=EventId; return true;
}
}

bool FOGCanonicalCombatOperations::Execute(IOGWorldStore& Store,const FOGEntityId& BattleId,
    const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Source,FOGCombatUnitState& Target,
    const FOGNativeAbilityEffectOperation& Op,int32 Index,int64 Tick,FOGEntityId& Receipt,FString& Error,
    const FOGEquipmentCatalog* AdmittedEquipment)
{
    const auto Mutate=[&Store](const FOGEntityId& Wearer,const FOGEntityId& Item,int32 Amount,bool Restore,
        const FOGEntityId& Event,int64 At,FString& Failure)
    {
        FOGFoundationCharacterContext Context; Context.EntityId=Wearer;
        FOGFoundationCharacterRuntime Runtime(Store);
        return Restore?Runtime.RestoreEquipment(Context,Item,Amount,Event,At,Failure):
            Runtime.DamageEquipment(Context,Item,Amount,Event,At,Failure);
    };
    return ExecuteCanonicalOperation(Store,BattleId,Action,Source,Target,Op,Index,Tick,Receipt,Error,
        AdmittedEquipment,Mutate);
}

bool FOGCanonicalCombatOperations::ExecuteOwned(IOGWorldStore& Store,const FOGEntityId& BattleId,
    const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Source,FOGCombatUnitState& Target,
    const FOGNativeAbilityEffectOperation& Op,int32 Index,int64 Tick,FOGEntityId& Receipt,FString& Error)
{
    Receipt={}; FOGCanonicalReadStamp Authority; FOGCanonicalTransactionFrame Frame;
    FOGEntityId ExpectedReceipt;
    if (!IsInGameThread() || !Store.IsWriteTransactionActive() ||
        !Store.TryGetActiveTransactionReadStamp(Authority) || Authority.TransactionEpoch==0 ||
        !Store.TryGetActiveTransactionFrame(Frame) || Frame.Depth!=Authority.TransactionDepth ||
        !BuildOperationReceiptId(BattleId,Action.ActionId,Index,Target.UnitEntityId,ExpectedReceipt))
    { Error=TEXT("The native operation lost its actual Core-owned transaction and subreceipt."); return false; }
    const auto ExpectedTarget=Target.UnitEntityId;
    const auto Mutate=[&Store,&Authority,&Op,ExpectedTarget,ExpectedReceipt,Tick](
        const FOGEntityId& Wearer,const FOGEntityId& Item,int32 Amount,bool Restore,
        const FOGEntityId& Event,int64 At,FString& Failure)
    {
        if (Wearer!=ExpectedTarget || Event!=ExpectedReceipt || At!=Tick || Amount!=Op.CanonicalMagnitudeBps ||
            Restore!=IsEquipmentRestore(Op) || (!IsEquipmentDamage(Op) && !IsEquipmentRestore(Op)))
        { Failure=TEXT("The equipment consequence differs from its admitted target, operation and subreceipt."); return false; }
        bool Found=false; FOGEquipmentBindingRecord Binding;
        if (!Store.TryReadEquipmentBinding(Wearer,Op.CanonicalEquipmentSlot,Found,Binding,Failure)) return false;
        if (!Found || Binding.ItemId!=Item || Binding.WearerEntityId!=Wearer || Binding.SlotId!=Op.CanonicalEquipmentSlot)
        { Failure=TEXT("The equipment consequence lost its exact authored slot and bound item."); return false; }
        FOGFoundationCharacterContext Context; Context.EntityId=Wearer;
        return FOGFoundationCharacterRuntime(Store).ChangeDurabilityInOwnedCombat(
            Context,Item,Amount,Restore,Event,At,Authority,Failure);
    };
    const bool Applied=ExecuteCanonicalOperation(Store,BattleId,Action,Source,Target,Op,Index,Tick,Receipt,Error,nullptr,Mutate);
    FOGCanonicalTransactionFrame After;
    if (!Store.TryGetActiveTransactionFrame(After) || After!=Frame)
    { Receipt={}; Error=TEXT("The native operation must remain inside its original enclosing action transaction."); return false; }
    return Applied;
}
