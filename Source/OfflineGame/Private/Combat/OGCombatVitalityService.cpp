#include "Combat/OGCombatVitalityService.h"
#include "OGQualifiedVitality.h"
#include "World/OGSovereigntyJson.h"
#include "Progression/OGRankService.h"
#include "Progression/OGCharacterProgressionService.h"
#include "World/OGPhysicalItemStack.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGCombatActionJournal.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "World/OGOwnedEquipmentService.h"
#include "Progression/OGCharacterDevelopmentService.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
constexpr const TCHAR* VitalityField=TEXT("native_combat_vitality");
bool IsCombatReceipt(FName Type)
{
    return FOGCombatActionJournal::IsEncounterReceipt(Type);
}
bool IsOwnedStatTransition(FName Type)
{
    return Type==TEXT("equipment_changed") || Type==TEXT("character.development_applied") || Type==TEXT("character.advancement_applied") ||
        Type==TEXT("character.grand_convergence") || Type==TEXT("character.version_transition") || Type==TEXT("equipment.transferred") ||
        Type==TEXT("equipment.durability_changed") || Type==TEXT("object_action_applied");
}
bool ValidateManifestationProjection(IOGWorldStore& Store,const FOGCombatUnitState& Unit,FString& Error)
{
    bool Found=false; FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(Unit.UnitEntityId,Found,Copy,Error)) return false;
    if (Found && (Copy.IdentityId!=Unit.IdentityId || Copy.ActiveVersionId!=Unit.SkillSet.CurrentForm ||
        !Copy.IsLiveLifecycle()))
    { Error=TEXT("Vitality projection no longer matches the active canonical Manifestation."); return false; }
    return true;
}
FOGEntityId VitalityRowId(const FOGEntityId& Entity)
{
    FGuid Guid;
    FGuid::ParseExact(FMD5::HashAnsiString(*(Entity.ToString()+TEXT("|native_combat_vitality_v1"))),EGuidFormats::Digits,Guid);
    return FOGEntityId(Guid);
}
bool Parse(const FString& Text,TSharedPtr<FJsonObject>& Out)
{ return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) && Out.IsValid(); }
bool GuidField(const FJsonObject& Object,const TCHAR* Key,FOGEntityId& Out)
{
    FString Text; FGuid Value;
    if (!Object.TryGetStringField(Key,Text) || !FGuid::Parse(Text,Value) || !Value.IsValid()) return false;
    Out=FOGEntityId(Value); return true;
}
bool LifeId(const FJsonObject& Object,const FOGEntityId& Entity,FOGEntityId& Out,FString& Error)
{
    Out=Entity;
    if (Object.HasField(TEXT("combat_reward_life_id")) && !GuidField(Object,TEXT("combat_reward_life_id"),Out))
    { Error=TEXT("Canonical combat life identity is malformed."); return false; }
    return true;
}
bool LargeField(const FJsonObject& Object,const TCHAR* Key,FOGLargeNumber& Out,bool RequireExact)
{
    const TSharedPtr<FJsonObject>* Number=nullptr; FString Text; int64 Significand=0,Exponent=0;
    if (!Object.TryGetObjectField(Key,Number) || !Number || !Number->IsValid() ||
        !(*Number)->TryGetStringField(TEXT("significand_exact"),Text) || !LexTryParseString(Significand,*Text) ||
        Text!=LexToString(Significand) || Significand<0 || Significand>FOGLargeNumber::MaxSignificand ||
        !(*Number)->TryGetStringField(TEXT("exponent10_exact"),Text) || !LexTryParseString(Exponent,*Text) ||
        Text!=LexToString(Exponent) || Exponent<MIN_int32 || Exponent>MAX_int32) return false;
    FOGLargeNumber Candidate(Significand,static_cast<int32>(Exponent));
    if ((*Number)->HasField(TEXT("exact_decimal")))
    {
        if (!(*Number)->TryGetStringField(TEXT("exact_decimal"),Text) ||
            !FOGLargeNumber::TryParseExactString(Text,Candidate) ||
            Candidate.Significand!=Significand || Candidate.Exponent10!=Exponent || Candidate.GetSign()<0)
            return false;
    }
    else if (RequireExact) return false;
    Out=MoveTemp(Candidate); return true;
}
TSharedRef<FJsonObject> LargeJson(FOGLargeNumber Value)
{
    Value.Normalize(); auto Out=MakeShared<FJsonObject>();
    Out->SetStringField(TEXT("significand_exact"),LexToString(Value.Significand));
    Out->SetStringField(TEXT("exponent10_exact"),LexToString(Value.Exponent10));
    Out->SetStringField(TEXT("exact_decimal"),Value.ToExactString()); return Out;
}
bool ReadRoot(const IOGWorldStore& Store,const FOGEntityId& Entity,FName& Kind,TSharedPtr<FJsonObject>& Root,FString& Error)
{
    bool Found=false; FString Json; int64 Revision=0;
    if (!Entity.IsValid() || !Store.TryReadEntity(Entity,Found,Kind,Json,Revision,Error)) return false;
    if (!Found || !Parse(Json,Root) || Root->HasField(TEXT("diagnosticFixture")))
    { Error=TEXT("Combat vitality requires an existing canonical entity and valid protected state."); return false; }
    FName SavedKind; FString SavedJson; int64 SavedRevision=0; bool HasSaved=false;
    if (!Store.TryReadEntity(VitalityRowId(Entity),HasSaved,SavedKind,SavedJson,SavedRevision,Error)) return false;
    if (HasSaved)
    {
        TSharedPtr<FJsonObject> Saved;
        const TSharedPtr<FJsonObject>* State=nullptr;
        if (SavedKind!=TEXT("combat_vitality") || !Parse(SavedJson,Saved) ||
            !Saved->TryGetObjectField(VitalityField,State) || !State || !State->IsValid())
        { Error=TEXT("Combat vitality record identity is occupied by incompatible state."); return false; }
        Root->SetObjectField(VitalityField,*State);
    }
    return true;
}
bool Decode(const FOGEntityId& Entity,const FJsonObject& Root,bool& Found,FOGStoredCombatVitality& Out,FString& Error)
{
    Found=false; Out=FOGStoredCombatVitality(); FOGEntityId CurrentLife;
    if (!LifeId(Root,Entity,CurrentLife,Error)) return false;
    if (!Root.HasField(VitalityField)) return true;
    const TSharedPtr<FJsonObject>* Saved=nullptr;
    if (!Root.TryGetObjectField(VitalityField,Saved) || !Saved || !Saved->IsValid())
    { Error=TEXT("Stored combat vitality is malformed."); return false; }
    const auto& V=**Saved; double Schema=0; FString Identity,Version,Tick;
    if (!V.TryGetNumberField(TEXT("schema"),Schema) || (Schema!=1 && Schema!=2) ||
        !GuidField(V,TEXT("entity_id"),Out.EntityId) || Out.EntityId!=Entity ||
        !GuidField(V,TEXT("life_id"),Out.LifeId) || !GuidField(V,TEXT("battle_id"),Out.BattleId) ||
        !GuidField(V,TEXT("receipt_id"),Out.ReceiptId) ||
        !V.TryGetStringField(TEXT("identity_id"),Identity) || !V.TryGetStringField(TEXT("version_id"),Version) ||
        !V.TryGetStringField(TEXT("world_tick_exact"),Tick) || !LexTryParseString(Out.WorldTick,*Tick) ||
        Tick!=LexToString(Out.WorldTick) || Out.WorldTick<0 ||
        !LargeField(V,TEXT("hp"),Out.CurrentHp,Schema==2) || !LargeField(V,TEXT("maximum_hp"),Out.MaximumHpAtCommit,Schema==2) ||
        Out.MaximumHpAtCommit.GetSign()<=0 || FOGLargeNumber::Compare(Out.CurrentHp,Out.MaximumHpAtCommit)>0)
    { Error=TEXT("Stored combat vitality has invalid exact values or provenance."); return false; }
    Out.IdentityId=FOGContentId(Identity); Out.VersionId=FOGContentId(Version);
    Out.ReceiptSchema=static_cast<int32>(Schema);
    if (!Out.IdentityId.IsValid() || !Out.VersionId.IsValid())
    { Error=TEXT("Stored combat vitality has invalid character identity/version."); return false; }
    // Only the existing canonical life epoch can authorize a real respawn.
    Found=Out.LifeId==CurrentLife; return true;
}
bool MatchesNumber(const FJsonObject& Row,const TCHAR* Display,const TCHAR* Exact,
    const FOGLargeNumber& Expected,bool RequireExact)
{
    FString Text; FOGLargeNumber Parsed;
    if (!Expected.HasValidExactEncoding() ||
        !Row.TryGetStringField(Display,Text) || Text!=Expected.ToDebugString()) return false;
    if (Row.HasField(Exact))
        return Row.TryGetStringField(Exact,Text) && FOGLargeNumber::TryParseExactString(Text,Parsed) &&
            Parsed==Expected;
    return !RequireExact && !Expected.HasExactAccumulation();
}
bool MatchesVitalityAfter(const FJsonObject& Row,const FOGStoredCombatVitality& Saved,bool Consumable)
{
    if (!MatchesNumber(Row,TEXT("hp_after"),TEXT("hp_exact_after"),Saved.CurrentHp,Saved.ReceiptSchema>=2))
        return false;
    if (Saved.ReceiptSchema<2) return true;
    if (!MatchesNumber(Row,TEXT("max_hp_after"),TEXT("max_hp_exact_after"),Saved.MaximumHpAtCommit,true))
        return false;
    if (Consumable) return true; // inherited from the already proven vitality record
    FString Identity,Version;
    return Row.TryGetStringField(TEXT("identity_id"),Identity) && Identity==Saved.IdentityId.ToString() &&
        Row.TryGetStringField(TEXT("version_after"),Version) && Version==Saved.VersionId.ToString();
}
bool ValidateVitalityStep(const IOGWorldStore& Store,const FOGStoredCombatVitality& Saved,
    TOptional<FOGStoredCombatVitality>& Previous,FString& Error)
{
    Previous.Reset();
    bool Found=false; FOGWorldEvent Event; TSharedPtr<FJsonObject> Payload; FString Battle;
    if (!Store.TryReadWorldEvent(Saved.ReceiptId,Found,Event,Error)) return false;
    if (!Found || Event.EventId!=Saved.ReceiptId || Event.WorldTick!=Saved.WorldTick || !Event.RelatedEntities.Contains(Saved.EntityId) ||
        !Parse(Event.PayloadJson,Payload) || !Payload->TryGetStringField(TEXT("battle_id"),Battle) ||
        Battle!=Saved.BattleId.ToString())
    { Error=TEXT("Stored health lost its actual gameplay receipt."); return false; }
    const bool Opening=Event.EventType==TEXT("combat.encounter_started");
    const bool Allowed=IsCombatReceipt(Event.EventType);
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr; int32 Matches=0;
    FString Recipient;
    const bool Consumable=Event.EventType==TEXT("object_action_applied") &&
        Payload->TryGetStringField(TEXT("health_recipient_id"),Recipient) && Recipient==Saved.EntityId.ToString();
    FString TransitionSchema;
    FString TransitionEntity,TransitionRuler,Subject;
    const bool ObjectTransition=Event.EventType==TEXT("object_action_applied") &&
        Payload->TryGetStringField(TEXT("vitality_transition_entity_id"),TransitionEntity) &&
        TransitionEntity==Saved.EntityId.ToString() &&
        Payload->TryGetStringField(TEXT("ruler_id"),TransitionRuler) &&
        TransitionRuler==Event.PrimaryEntity.ToString() &&
        (Payload->TryGetStringField(TEXT("repaired_item_id"),Subject) ||
         Payload->TryGetStringField(TEXT("enhanced_item_id"),Subject)) && !Subject.IsEmpty() && !Consumable;
    const bool OwnedTransition=IsOwnedStatTransition(Event.EventType) &&
        (Event.EventType==TEXT("object_action_applied")?ObjectTransition:Event.PrimaryEntity==Saved.EntityId) &&
        Payload->TryGetStringField(TEXT("vitality_transition_schema"),TransitionSchema) &&
        TransitionSchema==TEXT("noworld.owned_vitality_transition.v1");
    bool QualifiedRecovery=false;
    if (Event.EventType==TEXT("character.vitality_restored") && Event.PrimaryEntity==Saved.EntityId)
    {
        FOGEntityId Qualification; FOGWorldEvent Proof; bool ProofFound=false;
        if (!GuidField(*Payload,TEXT("qualification_receipt_id"),Qualification) || !Event.RelatedEntities.Contains(Qualification) ||
            !Store.TryReadWorldEvent(Qualification,ProofFound,Proof,Error)) return false;
        QualifiedRecovery=ProofFound && Proof.EventId==Qualification && Proof.EventType==TEXT("character.advancement_qualified") &&
            Proof.PrimaryEntity==Saved.EntityId && Proof.WorldTick==Event.WorldTick;
        if (QualifiedRecovery && !OGQualifiedVitality::Previous(Store,Saved,Event,Payload,Proof,Previous,Error))
        { if (Error.IsEmpty()) Error=TEXT("Stored healing lost its exact qualified operation, prior health or same-life chronology."); return false; }
    }
    if ((Allowed || Consumable || OwnedTransition || QualifiedRecovery) && Payload->TryGetArrayField(Opening?TEXT("opening_units"):TEXT("unit_deltas"),Rows) && Rows)
        for (const auto& Value:*Rows)
        {
            if (!Value || Value->Type!=EJson::Object) continue;
            const auto Row=Value->AsObject(); FString Id;
            if (!Row || !Row->TryGetStringField(TEXT("unit_id"),Id) || Id!=Saved.EntityId.ToString()) continue;
            if (!MatchesVitalityAfter(*Row,Saved,Consumable))
            { Error=TEXT("Stored exact vitality conflicts with its gameplay receipt."); return false; }
            if (Consumable && Payload->HasField(TEXT("retained_health_share")) &&
                !OGQualifiedVitality::PreviousConsumable(Store,Saved,Event,Payload,Row,Previous,Error))
            { if (Error.IsEmpty()) Error=TEXT("Stored recovery lost its exact share, life or preceding vitality."); return false; }
            ++Matches;
        }
    if (Matches!=1) { Error=TEXT("Stored health has no unique proven HP result."); return false; }
    return true;
}
bool ValidateSavedReceipt(const IOGWorldStore& Store,const FOGStoredCombatVitality& Saved,FString& Error)
{
    // Every link must strictly precede its child in the immutable ledger,
    // including at equal ticks. Long recovery sequences use constant stack.
    FOGStoredCombatVitality Current=Saved;
    for (;;)
    {
        TOptional<FOGStoredCombatVitality> Previous;
        if (!ValidateVitalityStep(Store,Current,Previous,Error)) return false;
        if (!Previous.IsSet()) return true;
        Current=MoveTemp(Previous.GetValue());
    }
}
// The opening receipt has a deterministic ID. The recovery record is
// indexed by its actual Ruler, not by the participant's possibly different
// current owner. No duplicate reservation table or inferred UI authority.
bool ReadCommittedEncounterReservation(IOGWorldStore& Store,const FOGStoredCombatVitality& Saved,
    FOGEntityId& Owner,bool& ProviderRequired,FString& Error,FOGEntityId* BoundaryReceipt=nullptr)
{
    Owner=FOGEntityId(); ProviderRequired=false;
    if (BoundaryReceipt) *BoundaryReceipt={};
    bool Found=false; FOGWorldEvent Opening;
    const auto OpeningId=FOGCombatActionJournal::EncounterOpeningReceiptId(Saved.BattleId);
    if (!Store.TryReadWorldEvent(OpeningId,Found,Opening,Error)) return false;
    if (!Found)
    {
        // Historical vitality predating deterministic opening receipts can
        // still establish the encounter owner from a genuine combat receipt.
        if (!Store.TryReadWorldEvent(Saved.ReceiptId,Found,Opening,Error)) return false;
        if (!Found || !IsCombatReceipt(Opening.EventType))
        { Error=TEXT("Cannot establish the prior encounter owner from historical vitality."); return false; }
    }
    else if (Opening.EventType!=TEXT("combat.encounter_started"))
    { Error=TEXT("Encounter opening receipt identity is occupied by a different event."); return false; }
    TSharedPtr<FJsonObject> Proof; FOGEntityId Battle;
    if (!Opening.PrimaryEntity.IsValid() || Opening.WorldTick>Saved.WorldTick ||
        !Opening.RelatedEntities.Contains(Saved.EntityId) || !Parse(Opening.PayloadJson,Proof) ||
        !GuidField(*Proof,TEXT("battle_id"),Battle) || Battle!=Saved.BattleId)
    { Error=TEXT("Prior encounter owner has no exact participant receipt."); return false; }

    FName Kind; FString Json; int64 Revision=0;
    if (!Store.TryReadEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(Opening.PrimaryEntity),
        Found,Kind,Json,Revision,Error)) return false;
    if (!Found) return true; // legacy standalone receipt without a recoverable GameCore session
    TSharedPtr<FJsonObject> Recovery; FString Schema,State,TickText; int64 Tick=0;
    FOGEntityId Ruler,RecoveredBattle,Receipt;
    if (Kind!=TEXT("native_encounter_recovery") || !Parse(Json,Recovery) ||
        !Recovery->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.native_encounter_recovery.v1") ||
        !GuidField(*Recovery,TEXT("ruler_id"),Ruler) || Ruler!=Opening.PrimaryEntity ||
        !GuidField(*Recovery,TEXT("battle_id"),RecoveredBattle) ||
        !GuidField(*Recovery,TEXT("receipt_id"),Receipt) ||
        !Recovery->TryGetStringField(TEXT("state"),State) ||
        (State!=TEXT("available") && State!=TEXT("provider_required") && State!=TEXT("completed")) ||
        !Recovery->TryGetStringField(TEXT("world_tick_exact"),TickText) || !LexTryParseString(Tick,*TickText) ||
        TickText!=LexToString(Tick) || Tick<0)
    { Error=TEXT("The encounter's canonical recovery record is malformed."); return false; }
    FOGWorldEvent Last; TSharedPtr<FJsonObject> LastProof; FOGEntityId LastBattle;
    if (!Store.TryReadWorldEvent(Receipt,Found,Last,Error)) return false;
    if (!Found || !IsCombatReceipt(Last.EventType) || Last.PrimaryEntity!=Ruler ||
        !Last.RelatedEntities.Contains(RecoveredBattle) || Last.WorldTick<Opening.WorldTick || Last.WorldTick>Tick ||
        !Parse(Last.PayloadJson,LastProof) || !GuidField(*LastProof,TEXT("battle_id"),LastBattle) ||
        LastBattle!=RecoveredBattle)
    { Error=TEXT("Encounter recovery authority has lost its matching combat receipt."); return false; }
    double CommittedStatus=0;
    const auto Expected=State==TEXT("completed")?EOGTurnBattleStatus::Completed:EOGTurnBattleStatus::Running;
    if (!LastProof->TryGetNumberField(TEXT("battle_status_after"),CommittedStatus) ||
        CommittedStatus!=static_cast<uint8>(Expected))
    { Error=TEXT("The recovery marker contradicts the actual committed encounter outcome."); return false; }
    if (Recovery->HasField(TEXT("opening_receipt_id")))
    {
        FOGEntityId RecoveredOpeningId,ProvenBattle;
        FOGWorldEvent RecoveredOpening; TSharedPtr<FJsonObject> RecoveredOpeningProof;
        if (!GuidField(*Recovery,TEXT("opening_receipt_id"),RecoveredOpeningId) ||
            RecoveredOpeningId!=FOGCombatActionJournal::EncounterOpeningReceiptId(RecoveredBattle))
        { Error=TEXT("Encounter recovery authority identifies another opening."); return false; }
        if (!Store.TryReadWorldEvent(RecoveredOpeningId,Found,RecoveredOpening,Error)) return false;
        if (!Found || RecoveredOpening.EventType!=TEXT("combat.encounter_started") ||
            RecoveredOpening.PrimaryEntity!=Ruler || !RecoveredOpening.RelatedEntities.Contains(RecoveredBattle) ||
            RecoveredOpening.WorldTick<0 || RecoveredOpening.WorldTick>Last.WorldTick ||
            !Parse(RecoveredOpening.PayloadJson,RecoveredOpeningProof) ||
            !GuidField(*RecoveredOpeningProof,TEXT("battle_id"),ProvenBattle) || ProvenBattle!=RecoveredBattle)
        { Error=TEXT("Encounter recovery authority has no original opening for its combat receipt."); return false; }
    }
    // A different row only releases the old reservation after proving the
    // same owner's replacement, never from an unverified battle ID alone.
    if (RecoveredBattle!=Saved.BattleId) return true;
    if (State==TEXT("completed")) return true;
    Owner=Ruler; ProviderRequired=State==TEXT("provider_required");
    if (BoundaryReceipt) *BoundaryReceipt=Receipt;
    return true;
}

bool EncodeVitality(const FOGStoredCombatVitality& Saved,FString& Json,FString& Error)
{
    if (!Saved.CurrentHp.HasValidExactEncoding() || !Saved.MaximumHpAtCommit.HasValidExactEncoding())
    { Error=TEXT("Cannot persist malformed exact vitality."); return false; }
    auto State=MakeShared<FJsonObject>(); State->SetNumberField(TEXT("schema"),Saved.ReceiptSchema);
    State->SetStringField(TEXT("entity_id"),Saved.EntityId.ToString());
    State->SetStringField(TEXT("life_id"),Saved.LifeId.ToString());
    State->SetStringField(TEXT("identity_id"),Saved.IdentityId.ToString());
    State->SetStringField(TEXT("version_id"),Saved.VersionId.ToString());
    State->SetStringField(TEXT("battle_id"),Saved.BattleId.ToString());
    State->SetStringField(TEXT("receipt_id"),Saved.ReceiptId.ToString());
    State->SetStringField(TEXT("world_tick_exact"),LexToString(Saved.WorldTick));
    State->SetObjectField(TEXT("hp"),LargeJson(Saved.CurrentHp));
    State->SetObjectField(TEXT("maximum_hp"),LargeJson(Saved.MaximumHpAtCommit));
    auto Record=MakeShared<FJsonObject>(); Record->SetObjectField(VitalityField,State);
    if (FJsonSerializer::Serialize(Record,TJsonWriterFactory<>::Create(&Json))) return true;
    Error=TEXT("Cannot serialize canonical vitality."); return false;
}
const FOGCombatUnitState* UnitById(const FOGTurnBattleState& State,const FOGEntityId& Id)
{ return State.Units.FindByPredicate([&](const auto& Unit){return Unit.UnitEntityId==Id;}); }
bool HasHealthProof(const FJsonObject& Payload,const FOGStoredCombatVitality& Saved,
    const FOGLargeNumber& Before,bool Opening,bool Consumable)
{
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Payload.TryGetArrayField(Opening?TEXT("opening_units"):TEXT("unit_deltas"),Rows) || !Rows) return false;
    int32 Matches=0;
    for (const auto& Value:*Rows)
    {
        if (!Value || Value->Type!=EJson::Object) return false;
        const auto Row=Value->AsObject(); FString Id;
        if (!Row || !Row->TryGetStringField(TEXT("unit_id"),Id)) return false;
        if (Id!=Saved.EntityId.ToString()) continue;
        if (!MatchesNumber(*Row,TEXT("hp_before"),TEXT("hp_exact_before"),Before,Saved.ReceiptSchema>=2) ||
            !MatchesVitalityAfter(*Row,Saved,Consumable)) return false;
        ++Matches;
    }
    return Matches==1;
}
}
bool OGQualifiedVitality::Review(const IOGWorldStore& Store,const FOGWorldEvent& Event,
    const TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    using namespace OGSovereigntyJson;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    const bool HasRows=Payload && Payload->TryGetArrayField(TEXT("operations"),Rows) && Rows;
    if (!Payload || !Payload->HasField(TEXT("recovery_schema")))
    {
        if (HasRows) for (const auto& Value:*Rows)
            if (Value && Value->Type==EJson::Object && Value->AsObject()->HasField(TEXT("restoration")))
            { Error=TEXT("A restored development outcome lost its qualification marker."); return false; }
        return true;
    }
    const auto Mismatch=[&]()
    { if (Error.IsEmpty()) Error=TEXT("The retained development outcome cannot prove its exact health operation."); return false; };
    FOGEntityId Qualification; bool Found=false; FOGWorldEvent Proof; FString Encoding;
    TSharedPtr<FJsonObject> Detail; const TSharedPtr<FJsonObject>* Terms=nullptr;
    if (!HasRows || Event.EventType!=TEXT("character.advancement_applied") ||
        !Payload->TryGetStringField(TEXT("recovery_schema"),Encoding) || Encoding!=OGQualifiedVitality::Schema ||
        !GuidField(*Payload,TEXT("qualification_receipt_id"),Qualification) || !Event.RelatedEntities.Contains(Qualification) ||
        !Store.TryReadWorldEvent(Qualification,Found,Proof,Error) || !Found || Proof.EventId!=Qualification ||
        Proof.PrimaryEntity!=Event.PrimaryEntity || Proof.WorldTick!=Event.WorldTick ||
        Proof.EventType!=TEXT("character.advancement_qualified") || !Parse(Proof.PayloadJson,Detail) ||
        !Detail->TryGetObjectField(TEXT("health_terms"),Terms) || !Terms || !*Terms || (*Terms)->Values.IsEmpty()) return Mismatch();
    for (const TCHAR* Field:{TEXT("actor_id"),TEXT("subject_id"),TEXT("source_event_id"),TEXT("definition_id"),TEXT("root_cause_event_id")})
    {
        FString Expected,Actual;
        if (!Detail->TryGetStringField(Field,Expected) || !Payload->TryGetStringField(Field,Actual) || Actual!=Expected)
            return Mismatch();
    }
    int32 Seen=0;
    for (int32 Index=0;Index<Rows->Num();++Index)
    {
        const auto& Value=(*Rows)[Index];
        if (!Value || Value->Type!=EJson::Object || !Value->AsObject()) return Mismatch();
        const auto Row=Value->AsObject();
        const auto Operation=StableId(TEXT("character_advancement_operation"),Event.EventId.ToString()+TEXT(":")+LexToString(Index));
        const bool Qualified=(*Terms)->HasField(Operation.ToString());
        if (!Qualified && !Row->HasField(TEXT("restoration"))) continue;
        const TSharedPtr<FJsonObject>* Snapshot=nullptr;
        FOGEntityId IdOfOperation,ActualQualification; FOGWorldEvent Recovery; TSharedPtr<FJsonObject> Body;
        bool Comparable=false,Earlier=false; FString Kind;
        if (!Qualified || !Row->TryGetStringField(TEXT("kind"),Kind) || Kind!=TEXT("recovery") ||
            !GuidField(*Row,TEXT("operation_id"),IdOfOperation) || IdOfOperation!=Operation ||
            !Row->TryGetObjectField(TEXT("restoration"),Snapshot) || !Snapshot || !*Snapshot ||
            !Store.TryReadWorldEvent(Operation,Found,Recovery,Error) || !Found || Recovery.EventId!=Operation ||
            Recovery.EventType!=TEXT("character.vitality_restored") || Recovery.PrimaryEntity!=Event.PrimaryEntity ||
            Recovery.WorldTick!=Event.WorldTick || !Parse(Recovery.PayloadJson,Body) ||
            !GuidField(*Body,TEXT("qualification_receipt_id"),ActualQualification) || ActualQualification!=Qualification ||
            !Store.WasEventAppendedBefore(Operation,Event.EventId,Comparable,Earlier,Error) || !Comparable || !Earlier)
            return Mismatch();
        const TArray<TSharedPtr<FJsonValue>>* Deltas=nullptr;
        const TSharedPtr<FJsonObject>* Delta=nullptr;
        if (!Body->TryGetArrayField(TEXT("unit_deltas"),Deltas) || !Deltas || Deltas->Num()!=1 ||
            !(*Deltas)[0] || (*Deltas)[0]->Type!=EJson::Object || !(*Deltas)[0]->AsObject() ||
            !(*Snapshot)->TryGetObjectField(TEXT("unit_delta"),Delta) || !Delta || !*Delta ||
            Write(*Delta)!=Write((*Deltas)[0]->AsObject())) return Mismatch();
        for (const TCHAR* Field:{TEXT("restored_from_zero"),TEXT("canonical_life_transition"),TEXT("health_gained")})
        {
            bool Expected=false,Actual=false;
            if (!Body->TryGetBoolField(Field,Expected) || !(*Snapshot)->TryGetBoolField(Field,Actual) ||
                Actual!=Expected) return Mismatch();
        }
        FOGStoredCombatVitality Saved; Saved.EntityId=Event.PrimaryEntity; Saved.ReceiptId=Operation;
        Saved.WorldTick=Event.WorldTick; Saved.ReceiptSchema=2;
        FString Identity,Version,Exact;
        if (!GuidField(*Body,TEXT("life_id"),Saved.LifeId) || !GuidField(*Body,TEXT("battle_id"),Saved.BattleId) ||
            !(*Delta)->TryGetStringField(TEXT("identity_id"),Identity) || !(*Delta)->TryGetStringField(TEXT("version_after"),Version) ||
            !(*Delta)->TryGetStringField(TEXT("hp_exact_after"),Exact) || !FOGLargeNumber::TryParseExactString(Exact,Saved.CurrentHp) ||
            !(*Delta)->TryGetStringField(TEXT("max_hp_exact_after"),Exact) || !FOGLargeNumber::TryParseExactString(Exact,Saved.MaximumHpAtCommit))
            return Mismatch();
        Saved.IdentityId=FOGContentId(Identity); Saved.VersionId=FOGContentId(Version);
        if (!Saved.IdentityId.IsValid() || !Saved.VersionId.IsValid() || !ValidateSavedReceipt(Store,Saved,Error)) return Mismatch();
        ++Seen;
    }
    if (Seen!=(*Terms)->Values.Num()) return Mismatch();
    return true;
}

bool FOGCombatVitalityService::TryReadCurrentLife(IOGWorldStore& Source,const FOGEntityId& Entity,
    bool& Found,FOGEntityId& Life,FString& Error)
{
    Error.Reset(); Found=false; Life={};
    if (!Entity.IsValid()) { Error=TEXT("A life witness needs an actual entity."); return false; }
    FName Kind; FString Json; int64 Revision=0; bool Present=false;
    if (!Source.TryReadEntity(Entity,Present,Kind,Json,Revision,Error)) return false;
    if (!Present) return true;
    TSharedPtr<FJsonObject> Root; FOGEntityId Current;
    if (!Parse(Json,Root) || !Root || Root->HasField(TEXT("diagnosticFixture")) ||
        !LifeId(*Root,Entity,Current,Error) || !Current.IsValid())
    { if (Error.IsEmpty()) Error=TEXT("Canonical life identity is unavailable or malformed."); return false; }
    Life=Current; Found=true;
    return true;
}

bool FOGCombatVitalityService::Read(const FOGEntityId& Entity,bool& Found,FOGStoredCombatVitality& Out,FString& Error) const
{ return ReadStored(Store,Entity,Found,Out,Error); }
bool FOGCombatVitalityService::ReadStored(const IOGWorldStore& Database,const FOGEntityId& Requested,
    bool& Found,FOGStoredCombatVitality& Out,FString& Error)
{
    const FOGEntityId Entity=Requested;
    Error.Reset(); Found=false; Out=FOGStoredCombatVitality();
    FName Kind; TSharedPtr<FJsonObject> Root;
    return ReadRoot(Database,Entity,Kind,Root,Error) && Decode(Entity,*Root,Found,Out,Error) &&
        (!Found || ValidateSavedReceipt(Database,Out,Error));
}
bool FOGCombatVitalityService::RequireOutsideCommittedEncounter(const FOGEntityId& Entity,FString& Error) const
{
    bool Outside=false;
    if (!IsOutsideCommittedEncounter(Entity,Outside,Error)) return false;
    if (!Outside)
    { Error=TEXT("This participant belongs to an unsettled canonical encounter; finish or recover it before an independent permanent mutation."); return false; }
    return true;
}
bool FOGCombatVitalityService::IsOutsideCommittedEncounter(const FOGEntityId& Entity,bool& Outside,FString& Error) const
{
    Outside=false;
    bool Found=false; FOGStoredCombatVitality Saved;
    if (!Read(Entity,Found,Saved,Error)) return false;
    if (!Found) { Outside=true; return true; }
    FOGEntityId Owner; bool ProviderRequired=false;
    if (!ReadCommittedEncounterReservation(Store,Saved,Owner,ProviderRequired,Error)) return false;
    Outside=!Owner.IsValid();
    return true;
}

bool FOGCombatVitalityService::TryResolveRestoredHealth(const FOGStoredCombatVitality& Saved,int32 RestoreHealthBps,
    FOGLargeNumber& Out,FString& Error)
{
    if (RestoreHealthBps<1 || RestoreHealthBps>10000 || !Saved.MaximumHpAtCommit.HasValidExactEncoding() ||
        Saved.MaximumHpAtCommit.GetSign()<=0 || !Saved.CurrentHp.HasValidExactEncoding() || Saved.CurrentHp.GetSign()<0)
    { Error=TEXT("Cannot resolve exact consumable health restoration."); return false; }
    // A full restore is the authoritative stored maximum, not its combat
    // formula projection. Avoid forming an uncapped sum just to discard it.
    if (RestoreHealthBps==10000) { Out=Saved.MaximumHpAtCommit; return true; }
    FOGLargeNumber Grant;
    if (Saved.MaximumHpAtCommit.HasExactAccumulation())
    {
        // Only the retained maximum has precision beyond formula state.
        // Compare before materializing a share finer than the saved quantum:
        // if already capped, that remainder cannot affect the result.
        int32 Order=0;
        if (!FOGLargeNumber::TryCompareIntegerScaled(Saved.CurrentHp,10000,
            Saved.MaximumHpAtCommit,10000-RestoreHealthBps,Order))
        { Error=TEXT("The retained health threshold cannot be compared."); return false; }
        if (Order>=0) { Out=Saved.MaximumHpAtCommit; return true; }
        if (!FOGLargeNumber::TryRetainedBasisPointShare(Saved.MaximumHpAtCommit,RestoreHealthBps,Grant))
        { Error=TEXT("This exact share is finer than retained vitality can represent."); return false; }
    }
    else Grant=FOGLargeNumber::ScaleByBasisPoints(Saved.MaximumHpAtCommit,RestoreHealthBps);
    if (!FOGLargeNumber::TryAccumulateUpTo(Saved.CurrentHp,Grant,Saved.MaximumHpAtCommit,Out))
    { Error=TEXT("Cannot resolve exact consumable health restoration."); return false; }
    return true;
}

bool FOGCombatVitalityService::CaptureRetainedHealthShare(const FOGEntityId& Recipient,
    int32 RestoreHealthBps,int64 Tick,const FOGLargeNumber& Before,const FOGLargeNumber& Maximum,
    const FOGLargeNumber& After,FJsonObject& Receipt,FString& Error) const
{
    FOGStoredCombatVitality Saved; bool Found=false; FOGLargeNumber Expected;
    FString Action,Fingerprint;
    if (!Store.IsWriteTransactionActive() || !Maximum.HasExactAccumulation() ||
        RestoreHealthBps<=0 || RestoreHealthBps>=10000 || Receipt.HasField(TEXT("retained_health_share")) ||
        !Receipt.TryGetStringField(TEXT("action_id"),Action) || !FOGContentId(Action).IsValid() ||
        !Receipt.TryGetStringField(TEXT("definition_fingerprint"),Fingerprint) || Fingerprint.IsEmpty() ||
        !Read(Recipient,Found,Saved,Error) || !Found || Saved.WorldTick>Tick ||
        Saved.CurrentHp!=Before || Saved.MaximumHpAtCommit!=Maximum || Before.GetSign()<=0 ||
        !TryResolveRestoredHealth(Saved,RestoreHealthBps,Expected,Error) ||
        Expected!=After || FOGLargeNumber::Compare(Expected,Before)<=0)
    { if (Error.IsEmpty()) Error=TEXT("The exact recovery no longer matches the reviewed living recipient."); return false; }
    auto Share=MakeShared<FJsonObject>();
    Share->SetStringField(TEXT("schema"),OGQualifiedVitality::ShareSchema);
    Share->SetStringField(TEXT("action_id"),Action);
    Share->SetStringField(TEXT("definition_fingerprint"),Fingerprint);
    Share->SetStringField(TEXT("life_id"),Saved.LifeId.ToString());
    Share->SetStringField(TEXT("identity_id"),Saved.IdentityId.ToString());
    Share->SetStringField(TEXT("version_id"),Saved.VersionId.ToString());
    Share->SetNumberField(TEXT("maximum_health_bps"),RestoreHealthBps);
    Share->SetStringField(TEXT("previous_vitality_receipt_id"),Saved.ReceiptId.ToString());
    Share->SetNumberField(TEXT("previous_vitality_schema"),Saved.ReceiptSchema);
    Receipt.SetObjectField(TEXT("retained_health_share"),Share);
    return true;
}

bool FOGCombatVitalityService::VerifyRetainedHealthShare(const FOGWorldEvent& Event,FString& Error) const
{
    // A retry can occur after a Version, life or definition changed. Reopen
    // only the immutable original action and its actual vitality chain.
    TSharedPtr<FJsonObject> Payload; const TSharedPtr<FJsonObject>* Share=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    FOGStoredCombatVitality Saved;
    Saved.ReceiptId=Event.EventId; Saved.ReceiptSchema=2; Saved.WorldTick=Event.WorldTick;
    FString Identity,Version,Exact;
    const auto Mismatch=[&]()
    { if (Error.IsEmpty()) Error=TEXT("This inventory action lost its exact retained health evidence."); return false; };
    FOGWorldEvent Durable; bool Found=false;
    if (Event.EventType!=TEXT("object_action_applied") || !Event.PrimaryEntity.IsValid() ||
        !Store.TryReadWorldEvent(Event.EventId,Found,Durable,Error) || !Found ||
        Durable.EventId!=Event.EventId || Durable.EventType!=Event.EventType || Durable.WorldTick!=Event.WorldTick ||
        Durable.PrimaryEntity!=Event.PrimaryEntity || Durable.PayloadJson!=Event.PayloadJson ||
        !Parse(Durable.PayloadJson,Payload) ||
        !Payload->TryGetObjectField(TEXT("retained_health_share"),Share) || !Share || !*Share ||
        !GuidField(*Payload,TEXT("health_recipient_id"),Saved.EntityId) ||
        !GuidField(*Payload,TEXT("battle_id"),Saved.BattleId) ||
        !GuidField(**Share,TEXT("life_id"),Saved.LifeId) ||
        !(*Share)->TryGetStringField(TEXT("identity_id"),Identity) ||
        !(*Share)->TryGetStringField(TEXT("version_id"),Version) ||
        !Payload->TryGetArrayField(TEXT("unit_deltas"),Rows) || !Rows) return Mismatch();
    Saved.IdentityId=FOGContentId(Identity); Saved.VersionId=FOGContentId(Version);
    if (!Saved.IdentityId.IsValid() || !Saved.VersionId.IsValid()) return Mismatch();
    const FJsonObject* Actual=nullptr;
    for (const auto& Value:*Rows)
    {
        FOGEntityId Unit;
        if (!Value || Value->Type!=EJson::Object || !Value->AsObject() ||
            !GuidField(*Value->AsObject(),TEXT("unit_id"),Unit)) return Mismatch();
        if (Unit!=Saved.EntityId) continue;
        if (Actual) return Mismatch();
        Actual=Value->AsObject().Get();
    }
    if (!Actual || !Actual->TryGetStringField(TEXT("hp_exact_after"),Exact) ||
        !FOGLargeNumber::TryParseExactString(Exact,Saved.CurrentHp) ||
        !Actual->TryGetStringField(TEXT("max_hp_exact_after"),Exact) ||
        !FOGLargeNumber::TryParseExactString(Exact,Saved.MaximumHpAtCommit) ||
        !ValidateSavedReceipt(Store,Saved,Error)) return Mismatch();
    return true;
}

bool FOGCombatVitalityService::CommitConsumableRestoration(const FOGEntityId& Recipient,int32 RestoreHealthBps,
    const FOGWorldEvent& Receipt,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || !Receipt.EventId.IsValid() || !Receipt.PrimaryEntity.IsValid() ||
        Receipt.EventType!=TEXT("object_action_applied") || !Receipt.RelatedEntities.Contains(Recipient) ||
        RestoreHealthBps<1 || RestoreHealthBps>10000)
    { Error=TEXT("Consumable recovery requires its committed inventory action transaction."); return false; }

    bool Found=false; FOGWorldEvent Durable; TSharedPtr<FJsonObject> Proof;
    if (!Store.TryReadWorldEvent(Receipt.EventId,Found,Durable,Error)) return false;
    if (!Found || Durable.EventType!=Receipt.EventType || Durable.PrimaryEntity!=Receipt.PrimaryEntity ||
        Durable.WorldTick!=Receipt.WorldTick || Durable.PayloadJson!=Receipt.PayloadJson ||
        !Parse(Durable.PayloadJson,Proof))
    { Error=TEXT("Consumable recovery is missing its matching inventory receipt."); return false; }

    FOGStoredCombatVitality Saved;
    if (!Read(Recipient,Found,Saved,Error)) return false;
    FString Battle,ProvenRecipient;
    if (!Found || Saved.CurrentHp.GetSign()<=0 || Receipt.WorldTick<Saved.WorldTick ||
        !Proof->TryGetStringField(TEXT("battle_id"),Battle) || Battle!=Saved.BattleId.ToString() ||
        !Proof->TryGetStringField(TEXT("health_recipient_id"),ProvenRecipient) || ProvenRecipient!=Recipient.ToString())
    { Error=TEXT("Consumable recovery no longer matches this living character's saved vitality."); return false; }
    FOGEntityId EncounterOwner; bool ProviderRequired=false;
    if (!ReadCommittedEncounterReservation(Store,Saved,EncounterOwner,ProviderRequired,Error)) return false;
    // Inventory use is outside combat; being the encounter's own Ruler
    // does not give an object action permission to write its reserved HP.
    if (EncounterOwner.IsValid())
    { Error=TEXT("An admitted encounter still owns this participant's health state."); return false; }
    FOGLargeNumber After;
    if (!TryResolveRestoredHealth(Saved,RestoreHealthBps,After,Error)) return false;
    const auto PriorId=Saved.ReceiptId;
    const int32 PriorScheme=Saved.ReceiptSchema;
    const bool Retained=Saved.MaximumHpAtCommit.HasExactAccumulation() && RestoreHealthBps<10000;
    if (Proof->HasField(TEXT("retained_health_share"))!=Retained)
    { Error=TEXT("The inventory action lost its retained health contract."); return false; }
    const auto Before=Saved.CurrentHp;
    Saved.CurrentHp=After; Saved.ReceiptSchema=2;
    if (FOGLargeNumber::Compare(After,Before)<=0 || !HasHealthProof(*Proof,Saved,Before,false,true))
    { Error=TEXT("The inventory receipt does not prove the quoted exact health recovery."); return false; }
    Saved.ReceiptId=Receipt.EventId;
    Saved.WorldTick=Receipt.WorldTick;
    if (Retained)
    {
        const TSharedPtr<FJsonObject>* Share=nullptr; int64 Bps=-1;
        TOptional<FOGStoredCombatVitality> Previous;
        if (!Proof->TryGetObjectField(TEXT("retained_health_share"),Share) || !Share || !*Share ||
            !OGSovereigntyJson::Integer(*Share,TEXT("maximum_health_bps"),Bps,-1) || Bps!=RestoreHealthBps ||
            !ValidateVitalityStep(Store,Saved,Previous,Error) || !Previous.IsSet() ||
            Previous.GetValue().ReceiptId!=PriorId || Previous.GetValue().ReceiptSchema!=PriorScheme)
        { if (Error.IsEmpty()) Error=TEXT("This recovery could not prove the exact previous vitality."); return false; }
    }
    FString Json;
    return EncodeVitality(Saved,Json,Error) &&
        Store.UpsertEntity(VitalityRowId(Recipient),TEXT("combat_vitality"),Receipt.WorldTick,Json,Error);
}

bool FOGCombatVitalityService::CommitQualifiedRecovery(const FOGEntityId& Entity,const FOGLargeNumber& Amount,
    int32 MaximumHealthBps,bool PermitResurrection,const FOGEntityId& Qualification,const FOGEntityId& ReceiptId,
    int64 Tick,FString& Error,FJsonObject& Outcome,const FOGEntityId& LiveBattle,const FOGEntityId& LiveCombatReceipt)
{
    if (!Store.IsWriteTransactionActive() || !Qualification.IsValid() || !ReceiptId.IsValid() || Tick<0 ||
        !Amount.HasValidExactEncoding() || Amount.GetSign()<0 || MaximumHealthBps<0 || MaximumHealthBps>10000 ||
        (MaximumHealthBps>0 && !Amount.IsZero()) || (MaximumHealthBps==0 && Amount.IsZero()))
    { Error=TEXT("Authored recovery requires an exact qualified restoration in the issuing action transaction."); return false; }
    bool Found=false; FOGWorldEvent Proof;
    if (!Store.TryReadWorldEvent(Qualification,Found,Proof,Error)) return false;
    if (!Found || Proof.EventId!=Qualification || Proof.EventType!=TEXT("character.advancement_qualified") || Proof.PrimaryEntity!=Entity || Proof.WorldTick!=Tick)
    { Error=TEXT("Recovery has no matching resolved qualification for this individual's current life."); return false; }
    FOGStoredCombatVitality Saved;
    if (!Read(Entity,Found,Saved,Error)) return false;
    if (!Found || Saved.WorldTick>Tick)
    { Error=TEXT("Recovery cannot manufacture absent native vitality or restore another life epoch."); return false; }
    if (Saved.CurrentHp.IsZero() && !PermitResurrection)
    { Error=TEXT("This healing mechanism cannot restore a participant from zero health."); return false; }
    const bool Live=LiveBattle.IsValid() || LiveCombatReceipt.IsValid();
    FOGEntityId LiveRuler;
    if (Live)
    {
        bool ProviderRequired=false; FOGEntityId ReservationReceipt;
        if (!ReadCommittedEncounterReservation(Store,Saved,LiveRuler,ProviderRequired,Error,&ReservationReceipt)) return false;
        if (Saved.BattleId!=LiveBattle || !LiveRuler.IsValid() || ProviderRequired ||
            !LiveCombatReceipt.IsValid() || ReservationReceipt!=LiveCombatReceipt ||
            PermitResurrection || Saved.CurrentHp.GetSign()<=0)
        { Error=TEXT("Live recovery requires the exact still-reserved same-life encounter boundary."); return false; }
    }
    else if (!RequireOutsideCommittedEncounter(Entity,Error)) return false;
    const auto PriorVitality=Saved.ReceiptId;
    const auto Before=Saved.CurrentHp; const auto MaximumBefore=Saved.MaximumHpAtCommit;
    FOGCharacterManifestationRecord Copy; bool HasCopy=false;
    if (!Store.TryReadCharacterManifestation(Entity,HasCopy,Copy,Error)) return false;
    if (HasCopy && !Live)
    {
        FOGContentId Identity,Version; FOGLargeNumber Maximum;
        if (!ResolveOwnedMaximum(Entity,nullptr,Identity,Version,Maximum,Error,Tick)) return false;
        if (Identity!=Saved.IdentityId || Version!=Saved.VersionId)
        { Error=TEXT("Native recovery requires the actual continuing Version to reconcile its retained health first."); return false; }
        Saved.MaximumHpAtCommit=Maximum;
    }
    FOGLargeNumber After;
    if (!OGQualifiedVitality::Resolve(Saved,Amount,MaximumHealthBps,After,Error)) return false;
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("battle_id"),Saved.BattleId.ToString());
    Payload->SetStringField(TEXT("life_id"),Saved.LifeId.ToString()); Payload->SetStringField(TEXT("qualification_receipt_id"),Qualification.ToString());
    // Keep the legacy zero-HP flag for prior predicates. Only an actual
    // individual lifecycle receipt can declare death or revive that life.
    Payload->SetStringField(TEXT("source_event_id"),Qualification.ToString()); Payload->SetBoolField(TEXT("resurrection"),Before.IsZero());
    Payload->SetStringField(TEXT("recovery_schema"),OGQualifiedVitality::Schema);
    if (MaximumHealthBps>0 && MaximumHealthBps<10000 && Saved.MaximumHpAtCommit.HasExactAccumulation())
        Payload->SetStringField(TEXT("health_share_arithmetic"),OGQualifiedVitality::ShareSchema);
    Payload->SetStringField(TEXT("previous_vitality_receipt_id"),PriorVitality.ToString());
    Payload->SetNumberField(TEXT("previous_vitality_schema"),Saved.ReceiptSchema);
    Payload->SetBoolField(TEXT("permits_zero"),PermitResurrection);
    Payload->SetBoolField(TEXT("restored_from_zero"),Before.IsZero());
    Payload->SetBoolField(TEXT("canonical_life_transition"),false);
    Payload->SetBoolField(TEXT("health_gained"),FOGLargeNumber::Compare(After,Before)>0);
    Payload->SetStringField(TEXT("authored_amount_exact"),Amount.ToExactString()); Payload->SetNumberField(TEXT("authored_maximum_health_bps"),MaximumHealthBps);
    if (Live)
    {
        Payload->SetStringField(TEXT("live_combat_receipt_id"),LiveCombatReceipt.ToString());
        Payload->SetStringField(TEXT("live_ruler_id"),LiveRuler.ToString());
    }
    auto Delta=MakeShared<FJsonObject>(); Delta->SetStringField(TEXT("unit_id"),Entity.ToString());
    Delta->SetStringField(TEXT("identity_id"),Saved.IdentityId.ToString()); Delta->SetStringField(TEXT("version_after"),Saved.VersionId.ToString());
    Delta->SetStringField(TEXT("hp_before"),Before.ToDebugString()); Delta->SetStringField(TEXT("hp_exact_before"),Before.ToExactString());
    Delta->SetStringField(TEXT("hp_after"),After.ToDebugString()); Delta->SetStringField(TEXT("hp_exact_after"),After.ToExactString());
    Delta->SetStringField(TEXT("max_hp_before"),MaximumBefore.ToDebugString()); Delta->SetStringField(TEXT("max_hp_exact_before"),MaximumBefore.ToExactString());
    Delta->SetStringField(TEXT("max_hp_after"),Saved.MaximumHpAtCommit.ToDebugString()); Delta->SetStringField(TEXT("max_hp_exact_after"),Saved.MaximumHpAtCommit.ToExactString());
    TArray<TSharedPtr<FJsonValue>> Rows; Rows.Add(MakeShared<FJsonValueObject>(Delta)); Payload->SetArrayField(TEXT("unit_deltas"),Rows);
    FOGWorldEvent Event; Event.EventId=ReceiptId; Event.EventType=TEXT("character.vitality_restored");
    Event.PrimaryEntity=Entity; Event.RelatedEntities={Entity,Qualification,Saved.BattleId}; Event.WorldTick=Tick; Event.bChronicleEligible=true;
    Event.RelatedEntities.AddUnique(PriorVitality);
    if (Live) { Event.RelatedEntities.AddUnique(LiveRuler); Event.RelatedEntities.AddUnique(LiveCombatReceipt); }
    if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Event.PayloadJson)) || !Store.AppendWorldEvent(Event,Error)) return false;
    Saved.CurrentHp=After; Saved.ReceiptId=ReceiptId; Saved.WorldTick=Tick; Saved.ReceiptSchema=2;
    if (!ValidateSavedReceipt(Store,Saved,Error)) return false;
    auto Snapshot=MakeShared<FJsonObject>();
    Snapshot->SetObjectField(TEXT("unit_delta"),Delta);
    Snapshot->SetBoolField(TEXT("restored_from_zero"),Before.IsZero());
    Snapshot->SetBoolField(TEXT("canonical_life_transition"),false);
    Snapshot->SetBoolField(TEXT("health_gained"),FOGLargeNumber::Compare(After,Before)>0);
    Outcome.SetObjectField(TEXT("restoration"),Snapshot);
    FString Json;
    return EncodeVitality(Saved,Json,Error) && Store.UpsertEntity(VitalityRowId(Entity),TEXT("combat_vitality"),Tick,Json,Error);
}
bool FOGCombatVitalityService::ResolveOwnedMaximum(const FOGEntityId& Entity,const FOGEquipmentCatalog* Catalog,
    FOGContentId& Identity,FOGContentId& Version,FOGLargeNumber& Maximum,FString& Error,int64 WorldTick) const
{
    bool Found=false; FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(Entity,Found,Copy,Error)) return false;
    if (!Found || Copy.ManifestationId!=Entity || !Copy.IsLiveLifecycle() ||
        !Copy.IdentityId.IsValid() || !Copy.ActiveVersionId.IsValid())
    { Error=TEXT("Maximum HP projection requires the active canonical Manifestation."); return false; }
    if (!FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,WorldTick,Error)) return false;
    FOGCombatUnitState Unit; Unit.UnitEntityId=Entity; Unit.IdentityId=Copy.IdentityId;
    Unit.SkillSet.CurrentForm=Copy.ActiveVersionId;
    if (!UOGCharacterGameplayDefinition::ResolveInstalledBaseStats(Copy.IdentityId,Copy.ActiveVersionId,Unit.Stats,Error))
        return false;
    TArray<FOGEquipmentBindingRecord> Bindings;
    if (!Store.ListEquipmentBindings(Entity,Bindings,Error)) return false;
    if (!Bindings.IsEmpty())
    {
        FOGEquipmentCatalog Installed;
        if (!Catalog)
        {
            // An accepted canonical transaction may only use already published content.
            if (!FOGEquipmentCatalog::LoadInstalled(Installed,Error,false)) return false;
            Catalog=&Installed;
        }
        // Never omit an equipped definition that belongs to an external
        // mechanical authority and then claim a complete maximum.
        for (const auto& Binding:Bindings)
        {
            FOGItemInstanceRecord Item;
            if (!Store.TryReadItemInstance(Binding.ItemId,Found,Item,Error)) return false;
            if (!Found || !Catalog->Items.ContainsByPredicate([&](const auto& D){return D.DefinitionId==Item.DefinitionId;}))
            { Error=TEXT("Exact maximum HP requires every equipped item's installed mechanical resolver."); return false; }
            bool Available=false;
            if (!FOGPhysicalItemStack::ReadAvailableAt(Item,WorldTick,Available,Error)) return false;
            if (!Available)
            { Error=TEXT("Exact maximum HP cannot include equipment from later than the originating action."); return false; }
        }
        if (!FOGOwnedEquipmentService(Store).ProjectCombatUnit(Unit,*Catalog,Error)) return false;
    }
    if (!FOGCharacterDevelopmentService(Store).ProjectCombatUnit(Unit,Error,TOptional<int64>(WorldTick))) return false;
    if (!Unit.Stats.MaxHp.HasValidExactEncoding() || Unit.Stats.MaxHp.GetSign()<=0)
    { Error=TEXT("Resolved maximum HP is invalid."); return false; }
    Identity=Copy.IdentityId; Version=Copy.ActiveVersionId; Maximum=Unit.Stats.MaxHp; return true;
}

bool FOGCombatVitalityService::CaptureOwnedStatTransition(const FOGEntityId& Entity,const FOGEquipmentCatalog* Catalog,
    FOGOwnedVitalityTransition& Out,FString& Error,int64 WorldTick) const
{
    Out={};
    if (WorldTick<0 || !Entity.IsValid() || !Store.TryGetActiveTransactionFrame(Out.Frame))
    { Error=TEXT("Owned vitality transition must capture its active canonical transaction."); return false; }
    Out.Origin=&Store; Out.Entity=Entity; Out.WorldTick=WorldTick;
    // Preserve no-vitality historical/diagnostic rows. Do not invent a
    // combat receipt or require an authored encounter simply to equip gear.
    bool Found=false,HasRow=false; FName Kind; FString Json; int64 Tick=0;
    if (!Store.TryReadEntity(Entity,Found,Kind,Json,Tick,Error) || !Found)
    { if (Error.IsEmpty()) Error=TEXT("Owned vitality target is missing."); return false; }
    TSharedPtr<FJsonObject> Root;
    if (!Parse(Json,Root))
    { Error=TEXT("Owned vitality target metadata is malformed."); return false; }
    if (!Store.TryReadEntity(VitalityRowId(Entity),HasRow,Kind,Json,Tick,Error)) return false;
    if (!HasRow && !Root->HasField(VitalityField)) return true;
    if (!Read(Entity,Out.bHasVitality,Out.Prior,Error)) return false;
    if (!Out.bHasVitality) return true; // previous life; no invented new life HP
    if (Out.Prior.WorldTick>WorldTick)
    { Error=TEXT("A later vitality observation cannot be used to capture an earlier stat transition."); return false; }
    FOGEntityId EncounterOwner; bool ProviderRequired=false;
    if (!ReadCommittedEncounterReservation(Store,Out.Prior,EncounterOwner,ProviderRequired,Error)) return false;
    if (EncounterOwner.IsValid())
    { Error=TEXT("An independent permanent stat or Version mutation would invalidate the admitted encounter; settle it first."); return false; }
    FOGContentId Identity;
    if (!ResolveOwnedMaximum(Entity,Catalog,Identity,Out.VersionBefore,Out.ResolvedMaximumBefore,Error,WorldTick)) return false;
    if (Identity!=Out.Prior.IdentityId)
    { Error=TEXT("Owned maximum projection cannot borrow vitality from another Identity."); return false; }
    return true;
}

bool FOGCombatVitalityService::CaptureEquipmentStatTransition(const FOGEntityId& ItemId,
    const FOGEquipmentCatalog* Catalog,FOGOwnedVitalityTransition& Out,FString& Error,int64 WorldTick) const
{
    Out={};
    if (WorldTick<0 || !Store.IsWriteTransactionActive())
    { Error=TEXT("Equipment vitality requires an active write transaction."); return false; }
    bool Bound=false; FOGEquipmentBindingRecord Binding;
    if (!Store.TryReadEquipmentBindingByItem(ItemId,Bound,Binding,Error)) return false;
    if (!Bound) return true;
    bool Found=false; FOGItemInstanceRecord Item; FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadItemInstance(ItemId,Found,Item,Error) || !Found)
    { if (Error.IsEmpty()) Error=TEXT("Equipment vitality references a missing item."); return false; }
    if (!Store.TryReadCharacterManifestation(Binding.WearerEntityId,Found,Copy,Error)) return false;
    if (Item.OwnerEntityId!=Binding.WearerEntityId && (!Found || Copy.OwningRulerId!=Item.OwnerEntityId))
    { Error=TEXT("Equipment vitality cannot borrow a foreign physical binding."); return false; }
    // Historical records remain readable, but retired bodies cannot acquire live stat changes.
    if (Found && !Copy.IsLiveLifecycle()) return true;
    return CaptureOwnedStatTransition(Binding.WearerEntityId,Catalog,Out,Error,WorldTick);
}

bool FOGCombatVitalityService::AppendOwnedStatTransitionReceipt(const FOGOwnedVitalityTransition& Transition,
    const FOGEquipmentCatalog* Catalog,FOGWorldEvent& Receipt,FString& Error)
{
    FOGCanonicalTransactionFrame Now;
    if (Transition.Origin!=&Store || !Store.TryGetActiveTransactionFrame(Now) ||
        Now!=Transition.Frame ||
        !Receipt.EventId.IsValid() || Receipt.WorldTick<0 || Receipt.WorldTick!=Transition.WorldTick ||
        !IsOwnedStatTransition(Receipt.EventType))
    { Error=TEXT("Owned stat transition receipt has lost its originating transaction or entity."); return false; }
    const bool ObjectAction=Receipt.EventType==TEXT("object_action_applied");
    if (ObjectAction)
    {
        TSharedPtr<FJsonObject> Action; FString Ruler,Subject,Selected;
        bool Found=false; FOGCharacterManifestationRecord Copy;
        if (!Store.TryReadCharacterManifestation(Transition.Entity,Found,Copy,Error)) return false;
        if ((!Found && Receipt.PrimaryEntity!=Transition.Entity) ||
            (Found && (!Copy.IsLiveLifecycle() || Copy.OwningRulerId!=Receipt.PrimaryEntity)) ||
            !Parse(Receipt.PayloadJson,Action) ||
            !Action->TryGetStringField(TEXT("ruler_id"),Ruler) || Ruler!=Receipt.PrimaryEntity.ToString() ||
            !(Action->TryGetStringField(TEXT("repaired_item_id"),Subject) ||
              Action->TryGetStringField(TEXT("enhanced_item_id"),Subject)) ||
            !Action->TryGetStringField(TEXT("selected_item_id"),Selected) || Selected!=Subject ||
            Action->HasField(TEXT("health_recipient_id")))
        { Error=TEXT("Object vitality requires an actual owned equipment repair or enhancement receipt."); return false; }
        FGuid Guid;
        if (!FGuid::Parse(Subject,Guid) || !Guid.IsValid())
        { Error=TEXT("Object vitality has an invalid physical subject."); return false; }
        bool Bound=false; FOGEquipmentBindingRecord Binding;
        if (!Store.TryReadEquipmentBindingByItem(FOGEntityId(Guid),Bound,Binding,Error)) return false;
        if (!Bound || Binding.WearerEntityId!=Transition.Entity)
        { Error=TEXT("Object vitality subject does not belong to the captured wearer."); return false; }
    }
    else if (Receipt.PrimaryEntity!=Transition.Entity)
    { Error=TEXT("Owned stat transition primary entity differs from the captured body."); return false; }
    Receipt.RelatedEntities.AddUnique(Transition.Entity);
    if (!Transition.bHasVitality) return Store.AppendWorldEvent(Receipt,Error);
    bool Found=false; FOGStoredCombatVitality Saved;
    if (!Read(Transition.Entity,Found,Saved,Error)) return false;
    const auto& Prior=Transition.Prior;
    if (!Found || Saved.ReceiptId!=Prior.ReceiptId || Saved.LifeId!=Prior.LifeId ||
        Saved.BattleId!=Prior.BattleId || Saved.IdentityId!=Prior.IdentityId || Saved.VersionId!=Prior.VersionId ||
        Saved.CurrentHp!=Prior.CurrentHp || Saved.MaximumHpAtCommit!=Prior.MaximumHpAtCommit ||
        Receipt.WorldTick<Prior.WorldTick)
    { Error=TEXT("Owned vitality changed during the stat transition."); return false; }
    FOGContentId Identity,Version; FOGLargeNumber Maximum;
    if (!ResolveOwnedMaximum(Transition.Entity,Catalog,Identity,Version,Maximum,Error,Receipt.WorldTick)) return false;
    if (Identity!=Saved.IdentityId)
    { Error=TEXT("Owned stat transition cannot change a living entity's Identity."); return false; }
    auto Hp=Prior.CurrentHp;
    if (FOGLargeNumber::Compare(Hp,Transition.ResolvedMaximumBefore)>0) Hp=Transition.ResolvedMaximumBefore;
    if (FOGLargeNumber::Compare(Hp,Maximum)>0) Hp=Maximum;
    if (Hp==Prior.CurrentHp && Maximum==Prior.MaximumHpAtCommit && Version==Prior.VersionId)
        return Store.AppendWorldEvent(Receipt,Error);

    TSharedPtr<FJsonObject> Payload;
    if (!Parse(Receipt.PayloadJson,Payload) || Payload->HasField(TEXT("vitality_transition_schema")) ||
        Payload->HasField(TEXT("unit_deltas")) || Payload->HasField(TEXT("battle_id")))
    { Error=TEXT("Cannot attach owned vitality proof to an incompatible action receipt."); return false; }
    Payload->SetStringField(TEXT("vitality_transition_schema"),TEXT("noworld.owned_vitality_transition.v1"));
    if (ObjectAction) Payload->SetStringField(TEXT("vitality_transition_entity_id"),Transition.Entity.ToString());
    Payload->SetStringField(TEXT("battle_id"),Prior.BattleId.ToString());
    Payload->SetStringField(TEXT("prior_vitality_receipt"),Prior.ReceiptId.ToString());
    auto Row=MakeShared<FJsonObject>();
    Row->SetStringField(TEXT("unit_id"),Transition.Entity.ToString());
    Row->SetStringField(TEXT("identity_id"),Identity.ToString());
    Row->SetStringField(TEXT("version_before"),Transition.VersionBefore.ToString());
    Row->SetStringField(TEXT("version_after"),Version.ToString());
    Row->SetStringField(TEXT("hp_before"),Prior.CurrentHp.ToDebugString());
    Row->SetStringField(TEXT("hp_exact_before"),Prior.CurrentHp.ToExactString());
    Row->SetStringField(TEXT("hp_after"),Hp.ToDebugString());
    Row->SetStringField(TEXT("hp_exact_after"),Hp.ToExactString());
    Row->SetStringField(TEXT("max_hp_before"),Prior.MaximumHpAtCommit.ToDebugString());
    Row->SetStringField(TEXT("max_hp_exact_before"),Prior.MaximumHpAtCommit.ToExactString());
    Row->SetStringField(TEXT("resolved_max_hp_exact_before"),Transition.ResolvedMaximumBefore.ToExactString());
    Row->SetStringField(TEXT("max_hp_after"),Maximum.ToDebugString());
    Row->SetStringField(TEXT("max_hp_exact_after"),Maximum.ToExactString());
    TArray<TSharedPtr<FJsonValue>> Rows; Rows.Add(MakeShared<FJsonValueObject>(Row));
    Payload->SetArrayField(TEXT("unit_deltas"),Rows);
    Receipt.PayloadJson.Reset();
    if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Receipt.PayloadJson)))
    { Error=TEXT("Cannot encode exact owned vitality transition receipt."); return false; }
    Receipt.RelatedEntities.AddUnique(Transition.Entity);
    Saved.CurrentHp=Hp; Saved.MaximumHpAtCommit=Maximum; Saved.VersionId=Version;
    Saved.WorldTick=Receipt.WorldTick; Saved.ReceiptId=Receipt.EventId; Saved.ReceiptSchema=2;
    FString Json;
    return EncodeVitality(Saved,Json,Error) && Store.AppendWorldEvent(Receipt,Error) &&
        Store.UpsertEntity(VitalityRowId(Saved.EntityId),TEXT("combat_vitality"),Receipt.WorldTick,Json,Error);
}

bool FOGCombatVitalityService::Project(FOGCombatUnitState& Unit,FString& Error) const
{
    if (!ValidateManifestationProjection(Store,Unit,Error)) return false;
    bool Found=false; FOGStoredCombatVitality Saved;
    if (!Read(Unit.UnitEntityId,Found,Saved,Error)) return false;
    if (!Found) return true;
    if (Unit.IdentityId!=Saved.IdentityId || Unit.Stats.MaxHp.GetSign()<=0)
    { Error=TEXT("Stored vitality cannot be borrowed by a different identity or unresolved character."); return false; }
    Unit.CurrentHp=FOGLargeNumber::Compare(Saved.CurrentHp,Unit.Stats.MaxHp)>0?Unit.Stats.MaxHp:Saved.CurrentHp;
    if (!Unit.IsAlive()) { Unit.Presence=EOGCombatPresence::Defeated; Unit.OccupiedLaneIndex=INDEX_NONE; }
    return true;
}
bool FOGCombatVitalityService::Commit(const FOGTurnBattleState& Before,const FOGTurnBattleState& After,
    const FOGEntityId& Ruler,const FOGWorldEvent& Receipt,FString& Error)
{
    Error.Reset();
    if (!Store.IsWriteTransactionActive() || !Ruler.IsValid() || !Before.BattleId.IsValid() ||
        Before.BattleId!=After.BattleId || Receipt.PrimaryEntity!=Ruler || !Receipt.EventId.IsValid() ||
        Before.Units.Num()!=After.Units.Num())
    { Error=TEXT("Combat vitality requires the existing encounter's active receipt transaction."); return false; }
    bool Exists=false; FOGWorldEvent Durable; TSharedPtr<FJsonObject> Proof; FString Battle;
    if (!Store.TryReadWorldEvent(Receipt.EventId,Exists,Durable,Error)) return false;
    const bool Opening=Receipt.EventType==TEXT("combat.encounter_started");
    const bool Allowed=Opening || Receipt.EventType==TEXT("combat.turn_action_resolved") || Receipt.EventType==TEXT("combat.native_fields_observed") ||
        Receipt.EventType==TEXT("combat.earned_kits_admitted") ||
        Receipt.EventType==TEXT("combat.world_projectile_launched") || Receipt.EventType==TEXT("combat.world_projectile_contact") || Receipt.EventType==TEXT("combat.world_projectile_retired") ||
        Receipt.EventType==TEXT("combat.world_mode_changed") || Receipt.EventType==TEXT("combat.world_cast_started") ||
        Receipt.EventType==TEXT("combat.world_impact_resolved") || Receipt.EventType==TEXT("combat.world_cast_cancelled") ||
        (Receipt.EventType==TEXT("combat.world_clock_advanced") || Receipt.EventType==TEXT("combat.world_party_configured") || Receipt.EventType==TEXT("combat.world_party_switched") || Receipt.EventType==TEXT("combat.world_withdrawal_changed")) || Receipt.EventType==TEXT("combat.ruler_command");
    if (!Exists || !Allowed || Durable.EventType!=Receipt.EventType || Durable.PrimaryEntity!=Ruler ||
        Durable.WorldTick!=Receipt.WorldTick || Receipt.WorldTick<0 || Durable.PayloadJson!=Receipt.PayloadJson ||
        !Parse(Durable.PayloadJson,Proof) || !Proof->TryGetStringField(TEXT("battle_id"),Battle) || Battle!=After.BattleId.ToString())
    { Error=TEXT("Combat vitality has no matching durable gameplay receipt."); return false; }
    struct FWrite { FOGEntityId Entity; FName Kind; FString Json; };
    TArray<FWrite> Writes; TSet<FOGEntityId> Seen;
    for (const auto& Unit:After.Units)
    {
        const auto* Previous=UnitById(Before,Unit.UnitEntityId);
        if (!Previous || Seen.Contains(Unit.UnitEntityId) || Unit.IdentityId!=Previous->IdentityId ||
            !Unit.IdentityId.IsValid() || !Unit.SkillSet.CurrentForm.IsValid() || Unit.Stats.MaxHp.GetSign()<=0 ||
            !Unit.CurrentHp.HasValidExactEncoding() || !Unit.Stats.MaxHp.HasValidExactEncoding() ||
            Unit.CurrentHp.GetSign()<0 || FOGLargeNumber::Compare(Unit.CurrentHp,Unit.Stats.MaxHp)>0 ||
            (Unit.Presence==EOGCombatPresence::Defeated && Unit.IsAlive()))
        { Error=TEXT("Combat vitality cannot invent participants, invalid HP or ownership."); return false; }
        Seen.Add(Unit.UnitEntityId);
        if (!ValidateManifestationProjection(Store,Unit,Error)) return false;
        FName Kind; TSharedPtr<FJsonObject> Root;
        if (!ReadRoot(Store,Unit.UnitEntityId,Kind,Root,Error)) return false;
        bool Found=false; FOGStoredCombatVitality Prior;
        if (!Decode(Unit.UnitEntityId,*Root,Found,Prior,Error)) return false;
        if (Found)
        {
            if (!ValidateSavedReceipt(Store,Prior,Error)) return false;
            if (Prior.IdentityId!=Unit.IdentityId)
            { Error=TEXT("Canonical combat vitality belongs to another identity."); return false; }
            // Equal HP does not authorize stealing an unsettled encounter's
            // participant. Preserve the existing same-owner legacy provider
            // replacement policy, but never silently replace a recoverable
            // session or another Ruler's provider-required session.
            if (Opening && Prior.BattleId!=Before.BattleId)
            {
                FOGEntityId EncounterOwner; bool ProviderRequired=false;
                if (!ReadCommittedEncounterReservation(Store,Prior,EncounterOwner,ProviderRequired,Error)) return false;
                if (EncounterOwner.IsValid() && (!ProviderRequired || EncounterOwner!=Ruler))
                { Error=TEXT("Cannot admit a body already reserved by an unsettled canonical encounter."); return false; }
            }
            // Equal HP is not evidence that an old encounter still owns this life.
            // Only a new opening may establish another encounter binding.
            if (!Opening && Prior.BattleId!=Before.BattleId)
            { Error=TEXT("Another encounter owns canonical vitality; stale encounter mutation is rejected."); return false; }
            if (Prior.ReceiptId==Receipt.EventId)
            {
                if (Prior.CurrentHp!=Unit.CurrentHp || Prior.MaximumHpAtCommit!=Unit.Stats.MaxHp ||
                    Prior.VersionId!=Unit.SkillSet.CurrentForm || Prior.BattleId!=After.BattleId)
                { Error=TEXT("The same vitality receipt cannot have conflicting HP, maximum, Version or encounter."); return false; }
                continue;
            }
            if (!Opening && (Prior.VersionId!=Previous->SkillSet.CurrentForm ||
                Prior.MaximumHpAtCommit!=Previous->Stats.MaxHp))
            { Error=TEXT("The action starts from a stale canonical Version or maximum HP."); return false; }
            const auto Expected=FOGLargeNumber::Compare(Prior.CurrentHp,Previous->Stats.MaxHp)>0?Previous->Stats.MaxHp:Prior.CurrentHp;
            if (FOGLargeNumber::Compare(Expected,Previous->CurrentHp)!=0 || Prior.WorldTick>Receipt.WorldTick)
            { Error=TEXT("Canonical health changed since this encounter snapshot; stale damage/healing is rejected."); return false; }
        }
        if (!Found && Root->HasField(VitalityField) && !Opening)
        { Error=TEXT("Canonical life changed during this encounter; stale effects cannot affect a new life."); return false; }
        // Even unchanged opening HP belongs to this encounter and life. Inventory
        // recovery receipts inherit that provenance when healing a participant.
        if (!Opening && Found && FOGLargeNumber::Compare(Previous->CurrentHp,Unit.CurrentHp)==0 &&
            FOGLargeNumber::Compare(Prior.CurrentHp,Unit.CurrentHp)==0 &&
            Prior.MaximumHpAtCommit==Unit.Stats.MaxHp && Prior.VersionId==Unit.SkillSet.CurrentForm) continue;
        FOGEntityId Life; if (!LifeId(*Root,Unit.UnitEntityId,Life,Error)) return false;
        FOGStoredCombatVitality Saved;
        Saved.EntityId=Unit.UnitEntityId; Saved.LifeId=Life; Saved.IdentityId=Unit.IdentityId;
        Saved.VersionId=Unit.SkillSet.CurrentForm; Saved.BattleId=After.BattleId; Saved.ReceiptId=Receipt.EventId;
        Saved.WorldTick=Receipt.WorldTick; Saved.CurrentHp=Unit.CurrentHp; Saved.MaximumHpAtCommit=Unit.Stats.MaxHp;
        Saved.ReceiptSchema=2;
        if (!HasHealthProof(*Proof,Saved,Previous->CurrentHp,Opening,false))
        { Error=TEXT("The durable receipt does not prove this actual exact vitality projection."); return false; }
        FWrite Write; Write.Entity=VitalityRowId(Unit.UnitEntityId); Write.Kind=TEXT("combat_vitality");
        if (!EncodeVitality(Saved,Write.Json,Error)) return false;
        Writes.Add(MoveTemp(Write));
    }
    for (const auto& Write:Writes) if (!Store.UpsertEntity(Write.Entity,Write.Kind,Receipt.WorldTick,Write.Json,Error)) return false;
    return true;
}

bool FOGTurnBattle::ReconcileCommittedRank(IOGWorldStore& Store, int64 WorldTick, FString& Error)
{
    Error.Reset();
    // Legacy/native encounters with no admitted Rank policy do not acquire a
    // newly guessed suppression formula through a late projection.
    if (!RankSuppressionResolver) return true;
    FOGRankService Rank(Store);
    TArray<FOGResolvedRankProjection> Projected;
    Projected.Reserve(State.Units.Num());
    for (const auto& Unit : State.Units)
    {
        bool Found = false;
        FOGResolvedRankProjection Current;
        if (!Rank.ResolveEffectiveRankAt(Unit.UnitEntityId, WorldTick, Found, Current, Error)) return false;
        // A trusted combat provider may supply a legacy Rank with no canonical row.
        Projected.Add(Found ? Current : Unit.RankProjection);
    }
    for (int32 Index = 0; Index < State.Units.Num(); ++Index)
        State.Units[Index].RankProjection = MoveTemp(Projected[Index]);
    return true;
}

bool FOGTurnBattle::ReconcileCommittedHealth(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 LastActionTick,
    int64 WorldTick,bool& Changed,FString& Error,const FOGWorldEvent* InventoryEvent)
{
    Changed=false;
    if (State.Status!=EOGTurnBattleStatus::Running) return true;
    if (InventoryEvent && (InventoryEvent->EventType!=TEXT("object_action_applied") ||
        InventoryEvent->PrimaryEntity!=Ruler)) return true;

    FOGCombatVitalityService Vitality(Store);
    TMap<int32,FOGLargeNumber> Updates;
    for (int32 Index=0;Index<State.Units.Num();++Index)
    {
        const auto& Unit=State.Units[Index];
        if (InventoryEvent && !InventoryEvent->RelatedEntities.Contains(Unit.UnitEntityId)) continue;
        if (!ValidateManifestationProjection(Store,Unit,Error)) return false;
        bool Found=false;
        FOGStoredCombatVitality Saved;
        if (!Vitality.Read(Unit.UnitEntityId,Found,Saved,Error)) return false;
        if (!Found)
        {
            if (!Saved.EntityId.IsValid()) continue; // Older encounters can predate durable vitality.
            Error=TEXT("This encounter participant has entered another canonical life.");
            return false;
        }
        if (InventoryEvent && InventoryEvent->EventId!=Saved.ReceiptId) continue;
        if (Saved.IdentityId!=Unit.IdentityId || Saved.BattleId!=State.BattleId ||
            Saved.VersionId!=Unit.SkillSet.CurrentForm || Saved.MaximumHpAtCommit!=Unit.Stats.MaxHp ||
            Saved.WorldTick>WorldTick)
        { Error=TEXT("Encounter vitality has incompatible identity, Version, maximum HP, encounter authority or chronology."); return false; }
        const auto Health=FOGLargeNumber::Compare(Saved.CurrentHp,Unit.Stats.MaxHp)>0
            ? Unit.Stats.MaxHp : Saved.CurrentHp;
        if (FOGLargeNumber::Compare(Health,Unit.CurrentHp)==0) continue;

        FOGWorldEvent Source;
        if (!Store.TryReadWorldEvent(Saved.ReceiptId,Found,Source,Error)) return false;
        bool LiveRecovery=false;
        if (Found && Source.EventType==TEXT("character.vitality_restored") && Source.PrimaryEntity==Unit.UnitEntityId)
        {
            FOGEntityId Owner,CurrentReceipt,ClaimedReceipt,ClaimedRuler,ClaimedLife,PriorReceipt;
            bool ProviderRequired=false,Resurrection=false;
            TSharedPtr<FJsonObject> Payload;
            if (!ReadCommittedEncounterReservation(Store,Saved,Owner,ProviderRequired,Error,&CurrentReceipt)) return false;
            LiveRecovery=Owner==Ruler && !ProviderRequired && Parse(Source.PayloadJson,Payload) &&
                GuidField(*Payload,TEXT("live_combat_receipt_id"),ClaimedReceipt) && ClaimedReceipt==CurrentReceipt &&
                GuidField(*Payload,TEXT("live_ruler_id"),ClaimedRuler) && ClaimedRuler==Ruler &&
                GuidField(*Payload,TEXT("life_id"),ClaimedLife) && ClaimedLife==Saved.LifeId &&
                GuidField(*Payload,TEXT("previous_vitality_receipt_id"),PriorReceipt) &&
                PriorReceipt!=Source.EventId && Source.RelatedEntities.Contains(PriorReceipt) &&
                Source.RelatedEntities.Contains(ClaimedReceipt) && Source.RelatedEntities.Contains(Ruler) &&
                Payload->TryGetBoolField(TEXT("resurrection"),Resurrection) && !Resurrection;
            // The retained receipt must have a real positive same-life HP
            // predecessor. A new life, unproven predecessor, or cross-encounter
            // restoration never authorizes reconciling this snapshot.
            if (LiveRecovery)
            {
                FOGWorldEvent Previous; bool HasPrevious=false;
                if (!Store.TryReadWorldEvent(PriorReceipt,HasPrevious,Previous,Error)) return false;
                TSharedPtr<FJsonObject> PreviousProof; FOGEntityId PreviousBattle;
                LiveRecovery=HasPrevious && Previous.WorldTick<=Source.WorldTick &&
                    Previous.RelatedEntities.Contains(Unit.UnitEntityId) && Parse(Previous.PayloadJson,PreviousProof) &&
                    GuidField(*PreviousProof,TEXT("battle_id"),PreviousBattle) && PreviousBattle==Saved.BattleId;
                const TArray<TSharedPtr<FJsonValue>>* Deltas=nullptr;
                if (LiveRecovery)
                {
                    LiveRecovery=false;
                    if (Payload->TryGetArrayField(TEXT("unit_deltas"),Deltas) && Deltas)
                        for (const auto& Delta:*Deltas)
                        {
                            if (!Delta || Delta->Type!=EJson::Object) continue;
                            const auto Row=Delta->AsObject(); FOGEntityId Subject;
                            FString Exact; FOGLargeNumber PriorHp;
                            if (!Row || !GuidField(*Row,TEXT("unit_id"),Subject) || Subject!=Unit.UnitEntityId ||
                                !Row->TryGetStringField(TEXT("hp_exact_before"),Exact) || !FOGLargeNumber::TryParseExactString(Exact,PriorHp)) continue;
                            FOGStoredCombatVitality Prior=Saved; Prior.CurrentHp=PriorHp; Prior.ReceiptId=Previous.EventId; Prior.WorldTick=Previous.WorldTick;
                            if (PriorHp.GetSign()>0 && FOGLargeNumber::Compare(PriorHp,Unit.CurrentHp)>=0 &&
                                FOGLargeNumber::Compare(Health,PriorHp)>=0 &&
                                MatchesNumber(*Row,TEXT("max_hp_before"),TEXT("max_hp_exact_before"),Saved.MaximumHpAtCommit,true) &&
                                ValidateSavedReceipt(Store,Prior,Error)) LiveRecovery=true;
                        }
                }
            }
        }
        if (!Found || (!LiveRecovery && (Source.EventType!=TEXT("object_action_applied") || Source.PrimaryEntity!=Ruler)) ||
            Saved.BattleId!=State.BattleId || Saved.VersionId!=Unit.SkillSet.CurrentForm || Saved.WorldTick<LastActionTick ||
            !Unit.IsAlive() || FOGLargeNumber::Compare(Health,Unit.CurrentHp)<0)
        { if (Error.IsEmpty()) Error=TEXT("Stored health differs from the encounter without a matching committed restoration."); return false; }
        Updates.Add(Index,Health);
    }
    for (const auto& Pair:Updates) State.Units[Pair.Key].CurrentHp=Pair.Value;
    Changed=!Updates.IsEmpty();
    return true;
}
