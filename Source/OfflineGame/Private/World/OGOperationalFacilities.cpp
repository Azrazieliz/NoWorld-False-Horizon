#include "World/OGOperationalFacilityDefinition.h"

#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGProjectService.h"
#include "Objects/OGObjectActionService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGSettlementIndustry.h"

namespace
{
bool FacilityError(FString& Error, const TCHAR* Message) { Error = Message; return false; }
bool FacilityObject(const FString& Text, TSharedPtr<FJsonObject>& Object)
{ return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Object) && Object.IsValid(); }
FString FacilityJson(const TSharedRef<FJsonObject>& Object)
{ FString Text; FJsonSerializer::Serialize(Object, TJsonWriterFactory<>::Create(&Text)); return Text; }
bool FacilityId(const FJsonObject& Json, const TCHAR* Field, FOGEntityId& Id)
{
    FString Text;
    return Json.TryGetStringField(Field, Text) && FGuid::Parse(Text, Id.Value) && Id.IsValid();
}
bool FacilityTick(const FJsonObject& Json, const TCHAR* Field, int64& Tick)
{
    FString Text;
    return Json.TryGetStringField(Field, Text) && LexTryParseString(Tick, *Text) && Tick >= 0 && Text == LexToString(Tick);
}
bool FacilityAmount(const FJsonObject& Json, const TCHAR* Field, FOGLargeNumber& Amount)
{
    FString Text;
    return Json.TryGetStringField(Field, Text) && FOGLargeNumber::TryParseExactString(Text, Amount) && Amount.GetSign() >= 0;
}
bool FacilityState(IOGWorldStore& Store, const FOGEntityId& Facility, TSharedPtr<FJsonObject>& State, FString& Error)
{
    bool Found = false; FName Kind; FString Json; int64 Revision = 0;
    if (!Store.TryReadEntity(Facility, Found, Kind, Json, Revision, Error)) return false;
    if (!Found || Kind != TEXT("production_facility") || !FacilityObject(Json, State))
        return FacilityError(Error, TEXT("An operational facility requires its Project-created canonical entity."));
    return true;
}
const UOGOperationalFacilityDefinition* FacilityDefinition(const FJsonObject& State)
{
    FString Id;
    if (!State.TryGetStringField(TEXT("facility_type_id"), Id)) return nullptr;
    auto* Library = UOGDefinitionLibrary::Get();
    return Library ? Cast<UOGOperationalFacilityDefinition>(
        Library->Resolve(UOGOperationalFacilityDefinition::DefinitionSystem(), FOGContentId(Id))) : nullptr;
}
bool ReadPhysicalReceipt(IOGWorldStore& Store, const FOGEntityId& Receipt,
    const FOGEntityId& Facility, TSharedPtr<FJsonObject>& Physical, FString& Error)
{
    bool Found = false; FOGWorldEvent Event; TSharedPtr<FJsonObject> Payload;
    const TSharedPtr<FJsonObject>* State = nullptr;
    FOGEntityId Id, SavedReceipt, Cause; int64 Tick = -1;
    if (!Store.TryReadWorldEvent(Receipt, Found, Event, Error)) return false;
    if (!Found || Event.EventType != TEXT("facility.physical_transition") || Event.PrimaryEntity != Facility ||
        !FacilityObject(Event.PayloadJson, Payload) || !Payload->TryGetObjectField(TEXT("physical_state"), State) || !State ||
        !FacilityId(**State, TEXT("facility_id"), Id) || Id != Facility ||
        !FacilityId(**State, TEXT("receipt_event_id"), SavedReceipt) || SavedReceipt != Receipt ||
        !FacilityId(**State, TEXT("cause_event_id"), Cause) ||
        !FacilityTick(**State, TEXT("world_tick_exact"), Tick) || Tick != Event.WorldTick ||
        !Event.RelatedEntities.Contains(Cause))
        return FacilityError(Error, TEXT("Facility physical state lacks its exact canonical consequence receipt."));
    FOGWorldEvent Source;
    if (!Store.TryReadWorldEvent(Cause, Found, Source, Error)) return false;
    if (!Found || Source.WorldTick > Tick)
        return FacilityError(Error, TEXT("Facility physical consequence has no prior canonical cause."));
    Physical = *State; return true;
}
bool PhysicalLatest(IOGWorldStore& Store, const FOGEntityId& Facility,
    const TSharedPtr<FJsonObject>& State, TSharedPtr<FJsonObject>& Physical, FString& Error)
{
    Physical.Reset();
    const TSharedPtr<FJsonObject>* Saved = nullptr;
    if (!State->TryGetObjectField(TEXT("physical_state"), Saved)) return true;
    FOGEntityId Receipt;
    if (!Saved || !FacilityId(**Saved, TEXT("receipt_event_id"), Receipt) ||
        !ReadPhysicalReceipt(Store, Receipt, Facility, Physical, Error)) return false;
    if (FacilityJson((*Saved).ToSharedRef()) != FacilityJson(Physical.ToSharedRef()))
        return FacilityError(Error, TEXT("Facility physical projection disagrees with its receipt."));
    return true;
}
bool FindFacilityConsequence(IOGWorldStore& Store, const FOGEntityId& Cause, const FOGEntityId& Facility,
    int32 Ordinal, FOGEntityId& Receipt, FString& Error)
{
    Receipt = FOGEntityId(); FOGWorldEventCursor Cursor;
    do
    {
        TArray<FOGWorldEvent> Events; FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(Cause, TEXT("facility.physical_transition"), false, 64, Cursor, Events, Next, Error)) return false;
        for (const auto& Event : Events)
        {
            TSharedPtr<FJsonObject> Payload; int32 Index = INDEX_NONE;
            if (Event.PrimaryEntity == Facility && FacilityObject(Event.PayloadJson, Payload) &&
                Payload->TryGetNumberField(TEXT("outcome_ordinal"), Index) && Index == Ordinal)
            { Receipt = Event.EventId; return true; }
        }
        if (Cursor.EventId.IsValid() && Next.EventId == Cursor.EventId)
            return FacilityError(Error, TEXT("Facility consequence history did not advance."));
        Cursor = Next;
    } while (Cursor.EventId.IsValid());
    return true;
}
bool PublishPhysical(IOGWorldStore& Store, const FOGEntityId& Facility,
    const TSharedRef<FJsonObject>& Entity, const TSharedPtr<FJsonObject>& Prior,
    const UOGOperationalFacilityDefinition& Definition, const FOGEntityId& Cause, int32 Ordinal,
    int64 Tick, const FString& Operation, const FOGLargeNumber& Durability,
    const FOGEntityId& Controller, const FString& Condition, FOGEntityId& OutReceipt, FString& Error)
{
    FOGEntityId Location;
    if (!Store.IsWriteTransactionActive() || !FacilityId(*Entity, TEXT("location_id"), Location))
        return FacilityError(Error, TEXT("Facility physical mutation requires its canonical site and transaction."));
    OutReceipt = FOGEntityId::NewId();
    auto Physical = MakeShared<FJsonObject>();
    Physical->SetStringField(TEXT("facility_id"), Facility.ToString());
    Physical->SetStringField(TEXT("location_id"), Location.ToString());
    Physical->SetStringField(TEXT("controller_ruler_id"), Controller.ToString());
    Physical->SetStringField(TEXT("definition_id"), Definition.DefinitionId.ToString());
    Physical->SetStringField(TEXT("durability_exact"), Durability.ToExactString());
    Physical->SetStringField(TEXT("maximum_durability_exact"), Definition.MaximumDurability.ToExactString());
    Physical->SetStringField(TEXT("condition"), Condition);
    Physical->SetStringField(TEXT("operation"), Operation);
    Physical->SetStringField(TEXT("cause_event_id"), Cause.ToString());
    Physical->SetStringField(TEXT("receipt_event_id"), OutReceipt.ToString());
    FString Previous;
    if (Prior) Prior->TryGetStringField(TEXT("receipt_event_id"), Previous);
    Physical->SetStringField(TEXT("previous_receipt_id"), Previous);
    Physical->SetStringField(TEXT("world_tick_exact"), LexToString(Tick));
    const bool Operational = Durability.GetSign() > 0 &&
        FOGLargeNumber::Compare(Durability, Definition.MinimumOperationalDurability) >= 0 &&
        Condition != TEXT("destroyed") && Condition != TEXT("withdrawn") && Condition != TEXT("suppressed");
    Physical->SetBoolField(TEXT("operational"), Operational);
    auto Payload = MakeShared<FJsonObject>();
    Payload->SetNumberField(TEXT("outcome_ordinal"), Ordinal);
    Payload->SetObjectField(TEXT("physical_state"), Physical);
    FOGWorldEvent Event;
    Event.EventId = OutReceipt; Event.EventType = TEXT("facility.physical_transition"); Event.WorldTick = Tick;
    Event.PrimaryEntity = Facility; Event.RelatedEntities = {Cause, Location}; Event.bChronicleEligible = true;
    if (Controller.IsValid()) Event.RelatedEntities.AddUnique(Controller);
    Event.PayloadJson = FacilityJson(Payload);
    Entity->SetObjectField(TEXT("physical_state"), Physical);
    if (!Entity->HasField(TEXT("operating_state")))
    {
        if (Definition.OperationIntervalWorldTicks > MAX_int64 - Tick)
            return FacilityError(Error, TEXT("Facility operation boundary exceeds canonical chronology."));
        auto Operating = MakeShared<FJsonObject>();
        Operating->SetStringField(TEXT("last_world_tick_exact"), LexToString(Tick));
        Operating->SetStringField(TEXT("next_due_world_tick_exact"), LexToString(
            Definition.OperationIntervalWorldTicks > 0 ? Tick + Definition.OperationIntervalWorldTicks : MAX_int64));
        Entity->SetObjectField(TEXT("operating_state"), Operating);
    }
    return Store.AppendWorldEvent(Event, Error) &&
        Store.UpsertEntity(Facility, TEXT("production_facility"), Tick, FacilityJson(Entity), Error);
}
}

bool UOGOperationalFacilityDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System != DefinitionSystem() || OriginalSourceReference.IsEmpty() ||
        !MaximumDurability.HasValidExactEncoding() || MaximumDurability.GetSign() <= 0 ||
        !MinimumOperationalDurability.HasValidExactEncoding() || MinimumOperationalDurability.GetSign() < 0 ||
        FOGLargeNumber::Compare(MinimumOperationalDurability, MaximumDurability) > 0 ||
        OperationIntervalWorldTicks < 0 || (OperationIntervalWorldTicks == 0 && (!Consumes.IsEmpty() || !Produces.IsEmpty())) ||
        (ResourceOwner != TEXT("controller") && ResourceOwner != TEXT("facility") && ResourceOwner != TEXT("location") &&
            (ResourceOwner!=TEXT("territory") || !IsA<UOGSettlementFacilityDefinition>())))
        return FacilityError(Error, TEXT("Facility operation requires authored durability, ownership and production timing."));
    if (OperationIntervalWorldTicks > 0 && !FOGStrategicRuleExecution::ValidatePredicate(OperationAllowedWhen, Error)) return false;
    TSet<FOGEntityId> Dependencies;
    for (const auto& Facility : RequiredOperationalFacilities)
    {
        if (!Facility.IsValid() || Dependencies.Contains(Facility))
            return FacilityError(Error, TEXT("Facility dependencies must identify distinct physical facilities."));
        Dependencies.Add(Facility);
    }
    for (const auto* Amounts : {&Consumes, &Produces})
    {
        TSet<FOGContentId> Resources;
        for (const auto& Amount : *Amounts)
        {
            if (!Amount.ResourceId.IsValid() || Amount.Amount <= 0 || Resources.Contains(Amount.ResourceId))
                return FacilityError(Error, TEXT("Facility resource rates must be distinct authored positive amounts."));
            Resources.Add(Amount.ResourceId);
        }
    }
    return true;
}

bool FOGProjectService::InitializeFacilityFromProject(IOGWorldStore& Store, const FOGEntityId& PhaseReceipt, FString& Error)
{
    bool Found = false; FOGWorldEvent Cause; TSharedPtr<FJsonObject> Payload;
    const TSharedPtr<FJsonObject>* Witness = nullptr;
    FOGEntityId Facility, ProjectId; FString Operation, Status;
    if (!Store.IsWriteTransactionActive() || !Store.TryReadWorldEvent(PhaseReceipt, Found, Cause, Error)) return false;
    if (!Found || Cause.EventType != TEXT("project.phase_resolved") || !FacilityObject(Cause.PayloadJson, Payload) ||
        !Payload->TryGetStringField(TEXT("status"), Status) || Status != TEXT("completed") ||
        !Payload->TryGetObjectField(TEXT("facility_state"), Witness) || !Witness ||
        !FacilityId(**Witness, TEXT("facility_id"), Facility) ||
        !FacilityId(**Witness, TEXT("project_id"), ProjectId) ||
        !(*Witness)->TryGetStringField(TEXT("operation"), Operation))
        return FacilityError(Error, TEXT("Physical commissioning requires a successful authored facility phase."));
    TSharedPtr<FJsonObject> Entity, Prior;
    if (!FacilityState(Store, Facility, Entity, Error)) return false;
    const auto* Definition = FacilityDefinition(*Entity);
    if (!Definition) return true; // Existing non-physical facility definitions retain their original contract.
    if (!Definition->ValidateDefinition(Error) || !PhysicalLatest(Store, Facility, Entity, Prior, Error)) return false;
    FOGEntityId Existing;
    if (!FindFacilityConsequence(Store, PhaseReceipt, Facility, INDEX_NONE, Existing, Error)) return false;
    if (Existing.IsValid()) return true;
    FOGProjectRecord Project;
    if (!Store.TryReadProject(ProjectId, Found, Project, Error) || !Found || Project.OwnerEntityId != Cause.PrimaryEntity)
        return FacilityError(Error, TEXT("Facility phase has lost its issuing Project authority."));
    int64 PreviousTick = 0;
    if (Prior && (!FacilityTick(*Prior, TEXT("world_tick_exact"), PreviousTick) || PreviousTick > Cause.WorldTick))
        return FacilityError(Error, TEXT("Facility Project cannot overwrite newer physical history."));
    FOGLargeNumber Durability = Definition->MaximumDurability;
    FString Condition = TEXT("intact");
    if (Operation == TEXT("commission"))
    { if (Prior) return FacilityError(Error, TEXT("A commissioned facility already has physical history.")); }
    else if (Operation == TEXT("restore"))
    {
        bool WasOperational = false;
        if (Prior && (!Prior->TryGetBoolField(TEXT("operational"), WasOperational) || WasOperational))
            return FacilityError(Error, TEXT("Physical restoration requires a disrupted facility."));
    }
    else if (Operation == TEXT("withdraw"))
    {
        if (Prior && !FacilityAmount(*Prior, TEXT("durability_exact"), Durability)) return false;
        Condition = TEXT("withdrawn");
    }
    else return FacilityError(Error, TEXT("Unknown Project facility physical operation."));
    FOGEntityId Receipt;
    return PublishPhysical(Store, Facility, Entity.ToSharedRef(), Prior, *Definition, PhaseReceipt, INDEX_NONE,
        Cause.WorldTick, Operation, Durability, Project.OwnerEntityId, Condition, Receipt, Error);
}

bool FOGProjectService::ReadFacilityPhysicalAt(IOGWorldStore& Store, const FOGEntityId& Facility,
    int64 Tick, bool& bHasPhysicalState, bool& bOperational, FOGEntityId& Receipt, FString& Error)
{
    bHasPhysicalState = false; bOperational = false; Receipt = FOGEntityId();
    TSharedPtr<FJsonObject> Entity, Physical;
    if (!FacilityState(Store, Facility, Entity, Error) || !PhysicalLatest(Store, Facility, Entity, Physical, Error)) return false;
    TSet<FOGEntityId> Seen;
    while (Physical)
    {
        int64 At = -1; FOGEntityId Current;
        if (!FacilityTick(*Physical, TEXT("world_tick_exact"), At) || !FacilityId(*Physical, TEXT("receipt_event_id"), Current) ||
            Seen.Contains(Current)) return FacilityError(Error, TEXT("Facility physical history is cyclic or has invalid chronology."));
        Seen.Add(Current);
        if (At <= Tick)
        {
            if (!Physical->TryGetBoolField(TEXT("operational"), bOperational)) return false;
            bHasPhysicalState = true; Receipt = Current; return true;
        }
        FString Previous;
        if (!Physical->TryGetStringField(TEXT("previous_receipt_id"), Previous)) return false;
        if (Previous.IsEmpty()) return true;
        FOGEntityId PreviousId;
        if (!FGuid::Parse(Previous, PreviousId.Value) || !ReadPhysicalReceipt(Store, PreviousId, Facility, Physical, Error)) return false;
        int64 PreviousTick = -1;
        if (!FacilityTick(*Physical, TEXT("world_tick_exact"), PreviousTick) || PreviousTick > At)
            return FacilityError(Error, TEXT("Facility physical history moved backward."));
    }
    return true;
}

bool FOGProjectService::VerifyFacilityRestorationReceipt(IOGWorldStore& Store,
    const FOGEntityId& Facility, const FOGEntityId& PhaseReceipt, FString& Error)
{
    FOGEntityId Receipt;
    if (!FindFacilityConsequence(Store, PhaseReceipt, Facility, INDEX_NONE, Receipt, Error)) return false;
    TSharedPtr<FJsonObject> Physical, Previous; FOGEntityId Prior; FString Operation;
    bool WasOperational = true;
    return Receipt.IsValid() && ReadPhysicalReceipt(Store, Receipt, Facility, Physical, Error) &&
        Physical->TryGetStringField(TEXT("operation"), Operation) && Operation == TEXT("restore") &&
        FacilityId(*Physical, TEXT("previous_receipt_id"), Prior) &&
        ReadPhysicalReceipt(Store, Prior, Facility, Previous, Error) &&
        Previous->TryGetBoolField(TEXT("operational"), WasOperational) && !WasOperational;
}

bool FOGProjectService::ApplyFacilityOutcome(const FOGEntityId& CauseEventId, int32 OutcomeOrdinal,
    int64 Tick, FOGEntityId& ReceiptId, FString& Error)
{
    ReceiptId = FOGEntityId();
    if (!CauseEventId.IsValid() || OutcomeOrdinal < 0 || Tick < 0 || !Store.BeginTransaction(Error)) return false;
    bool Committed = false;
    ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    bool Found = false; FOGWorldEvent Cause; TSharedPtr<FJsonObject> Payload;
    const TArray<TSharedPtr<FJsonValue>>* Outcomes = nullptr;
    if (!Store.TryReadWorldEvent(CauseEventId, Found, Cause, Error)) return false;
    if (!Found || Cause.WorldTick != Tick ||
        (Cause.EventType != TEXT("world.strategic_resolved") && Cause.EventType != TEXT("war.engagement_resolved") &&
         Cause.EventType != TEXT("dispatch.authored_resolved") && Cause.EventType != TEXT("project.completed") &&
         Cause.EventType != TEXT("combat.resolved") && Cause.EventType != TEXT("noworld.narrative.command_applied") &&
         Cause.EventType != TEXT("individual.generated") && Cause.EventType != TEXT("individual.promoted") &&
         Cause.EventType != TEXT("individual.state_changed") && Cause.EventType != TEXT("individual.died") &&
         Cause.EventType != TEXT("individual.revived") && Cause.EventType != TEXT("individual.recruited") &&
         Cause.EventType != TEXT("individual.existentially_destroyed") && Cause.EventType != TEXT("individual.regressed") &&
         Cause.EventType != TEXT("individual.reincarnated") && Cause.EventType != TEXT("individual.terminated") &&
         Cause.EventType != TEXT("individual.released") && Cause.EventType != TEXT("individual.heroified") &&
         Cause.EventType != TEXT("relationship.resolved") && Cause.EventType != TEXT("individual.action_resolved") &&
         Cause.EventType != TEXT("world.exploration_resolved") && Cause.EventType != TEXT("object_action_applied")) || !FacilityObject(Cause.PayloadJson, Payload) ||
        !Payload->TryGetArrayField(TEXT("facility_outcomes"), Outcomes) || !Outcomes || !Outcomes->IsValidIndex(OutcomeOrdinal))
        return FacilityError(Error, TEXT("Facility mutation requires an actual producer's exact canonical consequence."));
    const auto Outcome = (*Outcomes)[OutcomeOrdinal]->AsObject();
    FOGEntityId Facility; FString Operation;
    if (!Outcome || !FacilityId(*Outcome, TEXT("facility_id"), Facility) || !Outcome->TryGetStringField(TEXT("operation"), Operation))
        return FacilityError(Error, TEXT("Facility consequence is incomplete."));
    if (!FindFacilityConsequence(Store, CauseEventId, Facility, OutcomeOrdinal, ReceiptId, Error)) return false;
    if (ReceiptId.IsValid())
    { if (!Store.CommitTransaction(Error)) return false; Committed = true; return true; }
    TSharedPtr<FJsonObject> Entity, Prior;
    if (!FacilityState(Store, Facility, Entity, Error) || !PhysicalLatest(Store, Facility, Entity, Prior, Error)) return false;
    const auto* Definition = FacilityDefinition(*Entity);
    if (!Definition || !Prior || !Definition->ValidateDefinition(Error))
        return FacilityError(Error, TEXT("Facility physical mechanics have not been authored and commissioned."));
    int64 Last = 0; FOGLargeNumber Durability, Amount; FOGEntityId Controller, Location; FString Condition;
    if (!FacilityTick(*Prior, TEXT("world_tick_exact"), Last) || Last > Tick ||
        !FacilityAmount(*Prior, TEXT("durability_exact"), Durability) ||
        !FacilityId(*Prior, TEXT("controller_ruler_id"), Controller) ||
        !FacilityId(*Prior, TEXT("location_id"), Location) || !Prior->TryGetStringField(TEXT("condition"), Condition))
        return FacilityError(Error, TEXT("Facility physical consequence cannot replace newer or invalid state."));
    if (Operation == TEXT("damage"))
    {
        if (!FacilityAmount(*Outcome, TEXT("amount_exact"), Amount) || Amount.GetSign() <= 0)
            return FacilityError(Error, TEXT("Facility damage must retain its actual resolved positive magnitude."));
        if (FOGLargeNumber::Compare(Amount, Durability) >= 0) Durability = FOGLargeNumber();
        else if (!FOGLargeNumber::TrySubtract(Durability, Amount, Durability)) return false;
        Condition = Durability.IsZero() ? TEXT("destroyed") : TEXT("damaged");
    }
    else if (Operation == TEXT("destroy"))
    { Durability = FOGLargeNumber(); Condition = TEXT("destroyed"); }
    else if (Operation == TEXT("capture"))
    {
        FOGEntityId NewController; bool Secured = false;
        if (!FacilityId(*Outcome, TEXT("controller_ruler_id"), NewController) ||
            !FOGTerritoryControlService(Store).HasSecuredControlAtLocation(Location, NewController, FOGEntityId(), Tick, Secured, Error)) return false;
        if (!Secured) return FacilityError(Error, TEXT("Facility capture requires genuine control of its physical site."));
        Controller = NewController;
    }
    else if (Operation == TEXT("suppress")) Condition = TEXT("suppressed");
    else if (Operation == TEXT("release_suppression"))
    {
        if (Condition != TEXT("suppressed")) return FacilityError(Error, TEXT("Facility is not suppressed."));
        Condition = Durability.IsZero() ? TEXT("destroyed") : TEXT("damaged");
    }
    else return FacilityError(Error, TEXT("Facility restoration is performed by its real reconstruction Project."));
    if (!PublishPhysical(Store, Facility, Entity.ToSharedRef(), Prior, *Definition, CauseEventId, OutcomeOrdinal,
        Tick, Operation, Durability, Controller, Condition, ReceiptId, Error) || !Store.CommitTransaction(Error)) return false;
    Committed = true; return true;
}

bool FOGProjectService::AdvanceOperationalFacility(const FOGEntityId& Facility, int64 Tick,
    int64& OutNextDue, FString& Error)
{
    OutNextDue = MAX_int64;
    if (Tick < 0 || !Store.BeginTransaction(Error)) return false;
    bool Committed = false;
    ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    TSharedPtr<FJsonObject> Entity, Physical;
    if (!FacilityState(Store, Facility, Entity, Error) || !PhysicalLatest(Store, Facility, Entity, Physical, Error)) return false;
    const auto* Definition = FacilityDefinition(*Entity);
    if (!Definition || !Physical || Definition->OperationIntervalWorldTicks == 0)
    { if (!Store.CommitTransaction(Error)) return false; Committed = true; return true; }
    if (!Definition->ValidateDefinition(Error)) return false;
    const TSharedPtr<FJsonObject>* OperatingPtr = nullptr;
    if (!Entity->TryGetObjectField(TEXT("operating_state"), OperatingPtr) || !OperatingPtr ||
        !FacilityTick(**OperatingPtr, TEXT("next_due_world_tick_exact"), OutNextDue))
        return FacilityError(Error, TEXT("The facility has no canonical production boundary."));
    if (Tick < OutNextDue)
    { if (!Store.CommitTransaction(Error)) return false; Committed = true; return true; }
    if (Tick != OutNextDue || Definition->OperationIntervalWorldTicks > MAX_int64 - Tick)
        return FacilityError(Error, TEXT("Facility production must settle at its exact pending canonical boundary."));
    FOGEntityId Location, Controller, Evidence;
    if (!FacilityId(*Physical, TEXT("location_id"), Location) ||
        !FacilityId(*Physical, TEXT("controller_ruler_id"), Controller)) return false;
    bool Operational = false;
    if (!ReadOperationalFacilityAt(Store, Facility, Location, Tick, Operational, Evidence, Error)) return false;
    FOGStrategicRuleContext Context;
    Context.ActorId = Controller; Context.SubjectId = Facility; Context.TargetId = Location;
    Context.LocationId = Location; Context.WorldTick = Tick; Context.Facts = Entity;
    OGSettlementIndustry::FStaffing Staffing;
    if (const auto* Local=Cast<UOGSettlementFacilityDefinition>(Definition))
    {
        int64 Start=0; FOGEntityId PhysicalEvidence;
        if (!FacilityTick(**OperatingPtr,TEXT("last_world_tick_exact"),Start) || Start>Tick ||
            Tick-Start!=Definition->OperationIntervalWorldTicks ||
            !FacilityId(*Physical,TEXT("receipt_event_id"),PhysicalEvidence))
            return FacilityError(Error,TEXT("A staffed operation requires its exact working interval and physical state."));
        // Never store the settlement or its private knowledge on the facility.
        Context.Facts=MakeShared<FJsonObject>(); Context.Facts->Values=Entity->Values;
        if (!OGSettlementIndustry::ReadStaffing(Store,*Local,PhysicalEvidence,Start,Context,Staffing,Error)) return false;
        Operational&=Staffing.Blocked.IsEmpty() && Evidence==PhysicalEvidence;
        Evidence=PhysicalEvidence;
    }
    else if (!FOGTerritoryControlService(Store).FindUniqueEffectiveTerritoryAtLocation(
        Location, Controller, Tick, Context.TerritoryId, Error)) return false;
    bool Conditions = false;
    if (Operational && !FOGStrategicRuleExecution::Evaluate(Store, Definition->OperationAllowedWhen, Context, Conditions, Error)) return false;
    Operational &= Conditions;
    if (Operational && Definition->bRequiresSecuredControl)
        if (!FOGTerritoryControlService(Store).HasSecuredControlAtLocation(Location, Controller,
            Staffing.Territory, Tick, Operational, Error)) return false;
    const FOGEntityId ResourceOwner = Definition->ResourceOwner == TEXT("facility") ? Facility :
        Definition->ResourceOwner == TEXT("location") ? Location :
        Definition->ResourceOwner == TEXT("territory") ? Staffing.Territory : Controller;
    TMap<FOGContentId, int64> Balances;
    auto Read = [&](const FOGContentId& Id)
    {
        if (Balances.Contains(Id)) return true;
        bool Found = false; int64 Amount = 0;
        if (!Store.TryReadResourceBalance(ResourceOwner, Id, Found, Amount, Error, Tick)) return false;
        if (Amount < 0) return FacilityError(Error, TEXT("Facility resource state is invalid."));
        Balances.Add(Id, Found ? Amount : 0); return true;
    };
    FString Reason = Operational ? TEXT("operational") : TEXT("physical_or_dependency_requirement");
    if (!Staffing.Blocked.IsEmpty()) Reason=Staffing.Blocked;
    if (Operational)
        for (const auto& Cost : Definition->Consumes)
        {
            if (!Read(Cost.ResourceId)) return false;
            auto& Amount = Balances.FindChecked(Cost.ResourceId);
            if (Amount < Cost.Amount) { Operational = false; Reason = TEXT("insufficient_inputs"); break; }
            Amount -= Cost.Amount;
        }
    if (Operational)
    {
        for (const auto& Output : Definition->Produces)
        {
            if (!Read(Output.ResourceId)) return false;
            auto& Amount = Balances.FindChecked(Output.ResourceId);
            if (Output.Amount > MAX_int64 - Amount) return FacilityError(Error, TEXT("Facility production exceeds resource representation."));
            Amount += Output.Amount;
        }
        for (const auto& Balance : Balances)
            if (!Store.SetResourceBalance(ResourceOwner, Balance.Key, Balance.Value, Error, Tick)) return false;
    }
    FOGWorldEvent Event;
    Event.EventId = FOGEntityId::NewId(); Event.EventType = TEXT("facility.operation_resolved");
    Event.WorldTick = Tick; Event.PrimaryEntity = Facility;
    Event.RelatedEntities = {Controller, Location}; Event.bChronicleEligible = false;
    if (Evidence.IsValid()) Event.RelatedEntities.AddUnique(Evidence);
    auto Payload = MakeShared<FJsonObject>();
    if (Staffing.Charter.IsValid())
    {
        Event.RelatedEntities.AddUnique(Staffing.Charter);
        Event.RelatedEntities.AddUnique(Staffing.Civilization);
        Event.RelatedEntities.AddUnique(Staffing.Territory);
        Payload->SetStringField(TEXT("location_id"),Location.ToString());
        Payload->SetStringField(TEXT("settlement_charter_id"),Staffing.Charter.ToString());
        Payload->SetStringField(TEXT("physical_receipt_id"),Evidence.ToString());
        Payload->SetStringField(TEXT("interval_start_exact"),LexToString(Tick-Definition->OperationIntervalWorldTicks));
        if (Staffing.Receipt.IsValid())
        {
            Event.RelatedEntities.AddUnique(Staffing.Receipt);
            Payload->SetStringField(TEXT("workforce_receipt_id"),Staffing.Receipt.ToString());
        }
    }
    Payload->SetStringField(TEXT("definition_id"), Definition->DefinitionId.ToString());
    Payload->SetStringField(TEXT("resource_owner_id"), ResourceOwner.ToString());
    Payload->SetStringField(TEXT("reason"), Reason); Payload->SetBoolField(TEXT("produced"), Operational);
    auto Results = MakeShared<FJsonObject>();
    if (Operational)
        for (const auto& Balance : Balances) Results->SetStringField(Balance.Key.ToString(), LexToString(Balance.Value));
    Payload->SetObjectField(TEXT("result_balances"), Results);
    Event.PayloadJson = FacilityJson(Payload);
    OutNextDue = Tick + Definition->OperationIntervalWorldTicks;
    auto Operating = *OperatingPtr;
    Operating->SetStringField(TEXT("last_world_tick_exact"), LexToString(Tick));
    Operating->SetStringField(TEXT("next_due_world_tick_exact"), LexToString(OutNextDue));
    Operating->SetStringField(TEXT("receipt_event_id"), Event.EventId.ToString());
    Operating->SetStringField(TEXT("state"), Reason);
    if (!Store.AppendWorldEvent(Event, Error) ||
        !Store.UpsertEntity(Facility, TEXT("production_facility"), Tick, FacilityJson(Entity.ToSharedRef()), Error) ||
        !Store.CommitTransaction(Error)) return false;
    Committed = true; return true;
}

bool FOGProjectService::AdvanceOperationalFacilities(int64 Tick, FString& Error)
{
    TArray<FOGEntityId> Facilities;
    if (!Store.ListEntityIdsByKind(TEXT("production_facility"), Facilities, Error)) return false;
    for (const auto& Facility : Facilities)
    { int64 NextDue = 0; if (!AdvanceOperationalFacility(Facility, Tick, NextDue, Error)) return false; }
    return true;
}

bool FOGProjectService::InterruptProject(const FOGEntityId& ProjectId, const FOGEntityId& CauseEventId,
    int64 Tick, bool bCancel, const FString& Reason, FString& Error)
{
    if (!ProjectId.IsValid() || !CauseEventId.IsValid() || Tick < 0 || Reason.IsEmpty() || !Store.BeginTransaction(Error)) return false;
    bool Committed = false;
    ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    bool Found = false; FOGProjectRecord Project; FOGWorldEvent Cause;
    if (!Store.TryReadProject(ProjectId, Found, Project, Error) || !Found ||
        !Store.TryReadWorldEvent(CauseEventId, Found, Cause, Error) || !Found) return false;
    if (Cause.WorldTick != Tick || Tick < Project.StartWorldTick ||
        (Cause.PrimaryEntity != ProjectId && !Cause.RelatedEntities.Contains(ProjectId) &&
         Cause.PrimaryEntity != Project.LocationId && !Cause.RelatedEntities.Contains(Project.LocationId)))
        return FacilityError(Error, TEXT("Project interruption requires a causal event affecting the actual Project or worksite."));
    if (Project.Status != EOGProjectStatus::Active && Project.Status != EOGProjectStatus::Planned)
    { if (!Store.CommitTransaction(Error)) return false; Committed = true; return true; }
    TSharedPtr<FJsonObject> Payload;
    if (!FacilityObject(Project.PayloadJson, Payload)) return false;
    if (Payload->HasTypedField<EJson::Object>(TEXT("object_action_execution")))
    {
        if (!FOGObjectActionService(Store).InterruptWork(ProjectId,CauseEventId,Tick,bCancel,Reason,Error) ||
            !Store.CommitTransaction(Error)) return false;
        Committed=true; return true;
    }
    Payload->SetStringField(TEXT("interruption_event_id"), CauseEventId.ToString());
    Payload->SetStringField(TEXT("interruption_world_tick_exact"), LexToString(Tick));
    Payload->SetStringField(TEXT("interruption_reason"), Reason);
    Project.PayloadJson = FacilityJson(Payload.ToSharedRef());
    Project.Status = bCancel ? EOGProjectStatus::Cancelled : EOGProjectStatus::Failed;
    const FOGProjectWriteAuthority Authority;
    if (!Store.UpsertProject(Project, Project.StartWorldTick, Error, &Authority)) return false;
    TArray<FOGProjectPhaseRecord> Phases;
    if (!Store.ListProjectPhases(ProjectId, Phases, Error)) return false;
    for (auto& Phase : Phases)
        if (Phase.Status == TEXT("planned") || Phase.Status == TEXT("active"))
        {
            Phase.Status = bCancel ? TEXT("cancelled") : TEXT("failed");
            if (!Store.UpsertProjectPhase(Phase, Error, &Authority)) return false;
        }
    FOGWorldEvent Event;
    Event.EventId = FOGEntityId::NewId(); Event.EventType = bCancel ? TEXT("project.cancelled") : TEXT("project.interrupted");
    Event.WorldTick = Tick; Event.PrimaryEntity = Project.OwnerEntityId;
    Event.RelatedEntities = {ProjectId, Project.LocationId, CauseEventId}; Event.bChronicleEligible = true;
    Event.PayloadJson = Project.PayloadJson;
    if (!Store.AppendWorldEvent(Event, Error) || !Store.CommitTransaction(Error)) return false;
    Committed = true; return true;
}
