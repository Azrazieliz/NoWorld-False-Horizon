#include "World/OGDispatchService.h"
#include "OGDispatchJourney.h"

#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Misc/ScopeExit.h"
#include "Runtime/OGReportService.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGGatheringDispatch.h"
#include "World/OGProjectService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGStrategicOutcomeScope.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGDispatchAuthored.h"

namespace
{
bool MissionError(FString& Error, const TCHAR* Message) { Error = Message; return false; }
bool MissionObject(const FString& Text, TSharedPtr<FJsonObject>& Object)
{ return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Object) && Object.IsValid(); }
FString MissionJson(const TSharedRef<FJsonObject>& Object)
{ FString Text; FJsonSerializer::Serialize(Object, TJsonWriterFactory<>::Create(&Text)); return Text; }
bool MissionExact(const FJsonObject& Json, const TCHAR* Field, int64& Value)
{
    FString Text;
    return Json.TryGetStringField(Field, Text) && LexTryParseString(Value, *Text) && Value >= 0 && Text == LexToString(Value);
}
bool MissionId(const FJsonObject& Json, const TCHAR* Field, FOGEntityId& Id)
{
    FString Text;
    return Json.TryGetStringField(Field, Text) && FGuid::Parse(Text, Id.Value) && Id.IsValid();
}
bool ReadMissionState(IOGWorldStore& Store, const FOGEntityId& Dispatch,
    TSharedPtr<FJsonObject>& Entity, TSharedPtr<FJsonObject>& Mission, FString& Error)
{
    bool Found = false; FName Kind; FString Json; int64 Revision = 0;
    if (!Store.TryReadEntity(Dispatch, Found, Kind, Json, Revision, Error)) return false;
    if (!Found || Kind != TEXT("dispatch") || !MissionObject(Json, Entity))
        return MissionError(Error, TEXT("Dispatch execution requires its original canonical entity."));
    const TSharedPtr<FJsonObject>* Object = nullptr;
    Mission = Entity->TryGetObjectField(TEXT("mission_execution"), Object) && Object ? *Object : nullptr;
    return true;
}
bool MissionContext(IOGWorldStore& Store, const FOGDispatchRecord& Dispatch, int64 Tick,
    FOGStrategicRuleContext& Context, TSharedPtr<FJsonObject>& Authored, FString& Error)
{
    TSharedPtr<FJsonObject> Envelope; FString Text; FOGEntityId Origin, Territory, IssuedOrigin, Target;
    if (!MissionObject(Dispatch.AbortPolicyJson, Envelope) ||
        !Envelope->TryGetStringField(TEXT("authored_plan"), Text) || !MissionObject(Text, Authored) ||
        !MissionId(*Authored, TEXT("origin"), Origin) || !MissionId(*Envelope, TEXT("territory_id"), Territory) ||
        (Dispatch.Type == EOGDispatchType::Gathering ? Origin != Dispatch.TargetEntityId :
            (!MissionId(*Envelope, TEXT("origin_location_id"), IssuedOrigin) || Origin != IssuedOrigin ||
             !MissionId(*Authored, TEXT("target"), Target) || Target != Dispatch.TargetEntityId)))
        return MissionError(Error, TEXT("The autonomous mission no longer matches its issued policy."));
    if (!OGDispatchAuthored::BuildContext(Store, Dispatch.OwnerEntityId, Territory, Origin,
        Dispatch.TargetEntityId, Dispatch.ParticipantEntityIds, Tick, Context, Error)) return false;
    Context.SubjectId = Dispatch.DispatchId;
    return true;
}
bool ReadBoundConsequences(const FString& Json, const FOGStrategicRuleContext& Context,
    TArray<TSharedPtr<FJsonValue>>& Out, FString& Error)
{
    return FOGStrategicOutcomeScope::ResolveArray(Json, Context, Out, Error);
}

bool MissionGovernor(IOGWorldStore& Store, const FOGDispatchRecord& Dispatch,
    const TSharedRef<FJsonObject>& Mission, int64 Tick, int64 NextDue, FString& Error)
{
    FOGStrategicRuleContext Context; TSharedPtr<FJsonObject> Authored;
    if (!MissionContext(Store, Dispatch, Tick, Context, Authored, Error)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Stages = nullptr;
    if (!Authored->TryGetArrayField(TEXT("mission_stages"), Stages) || !Stages) return false;
    TMap<FOGEntityId, TSharedPtr<FJsonObject>> Budgets;
    for (const auto& Value : *Stages)
    {
        const auto Stage = Value->AsObject(); int64 Offset = 0;
        if (!Stage || !MissionExact(*Stage, TEXT("offset_world_ticks_exact"), Offset)) return false;
        if (Dispatch.StartWorldTick + Offset != NextDue) continue;
        int32 Loss = 0, Maximum = 0; bool Protected = false;
        Stage->TryGetNumberField(TEXT("requested_loss_bps"), Loss);
        Stage->TryGetNumberField(TEXT("maximum_loss_bps"), Maximum);
        Stage->TryGetBoolField(TEXT("protected_collapse"), Protected);
        TSet<FOGEntityId> Scopes;
        for (const TCHAR* Field : {TEXT("territorial_outcomes_json"), TEXT("facility_outcomes_json")})
        {
            FString Text; TArray<TSharedPtr<FJsonValue>> Outcomes;
            if (!Stage->TryGetStringField(Field, Text) || !ReadBoundConsequences(Text, Context, Outcomes, Error) ||
                !FOGStrategicOutcomeScope::CollectSovereigns(Store, Outcomes, Tick, Scopes, Error)) return false;
        }
        if (Scopes.IsEmpty()) Scopes.Add(Loss > 0 ? Dispatch.TargetEntityId : Dispatch.OwnerEntityId);
        for (const auto& Scope : Scopes)
        {
            auto& Budget = Budgets.FindOrAdd(Scope);
            if (!Budget)
            {
                Budget = MakeShared<FJsonObject>();
                Budget->SetStringField(TEXT("scope_id"), Scope.ToString());
                Budget->SetNumberField(TEXT("requested_loss_bps"), 0);
                Budget->SetNumberField(TEXT("maximum_loss_bps"), Maximum);
                Budget->SetBoolField(TEXT("causally_locked"), false);
                Budget->SetBoolField(TEXT("protected_collapse"), false);
            }
            int32 PreviousLoss = 0, PreviousMax = 0; bool WasProtected = false;
            Budget->TryGetNumberField(TEXT("requested_loss_bps"), PreviousLoss);
            Budget->TryGetNumberField(TEXT("maximum_loss_bps"), PreviousMax);
            Budget->TryGetBoolField(TEXT("protected_collapse"), WasProtected);
            Budget->SetNumberField(TEXT("requested_loss_bps"), FMath::Min(10000, PreviousLoss + Loss));
            Budget->SetNumberField(TEXT("maximum_loss_bps"), FMath::Min(PreviousMax, Maximum));
            Budget->SetBoolField(TEXT("protected_collapse"), WasProtected || Protected);
        }
    }
    TArray<FOGEntityId> Ids; Budgets.GetKeys(Ids);
    Ids.Sort([](const auto& A, const auto& B) { return A.ToString() < B.ToString(); });
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Id : Ids) Rows.Add(MakeShared<FJsonValueObject>(Budgets.FindChecked(Id)));
    Mission->SetArrayField(TEXT("consequence_scopes"), Rows);
    Mission->SetStringField(TEXT("consequence_scope_id"), Ids.IsEmpty() ? Dispatch.OwnerEntityId.ToString() : Ids[0].ToString());
    Mission->SetNumberField(TEXT("requested_loss_bps"), 0);
    Mission->SetNumberField(TEXT("maximum_loss_bps"), 0);
    Mission->SetBoolField(TEXT("protected_collapse"), false);
    Mission->SetBoolField(TEXT("causally_locked"), false);
    if (!Ids.IsEmpty())
        for (const TCHAR* Field : {TEXT("requested_loss_bps"), TEXT("maximum_loss_bps"), TEXT("causally_locked"), TEXT("protected_collapse")})
            Mission->SetField(Field, Budgets.FindChecked(Ids[0])->Values.FindChecked(Field));
    return true;
}
bool TransferMissionResources(IOGWorldStore& Store, const FJsonObject& Stage,
    const FOGStrategicRuleContext& Context, bool& Completed,
    TArray<TSharedPtr<FJsonValue>>& Receipts, FString& Error)
{
    Completed = false;
    const TArray<TSharedPtr<FJsonValue>>* Transfers = nullptr;
    if (!Stage.TryGetArrayField(TEXT("resource_transfers"), Transfers) || !Transfers) return false;
    TMap<FString, FOGResourceBalance> Balances;
    auto Read = [&](const FOGEntityId& Owner, const FOGContentId& Resource, FString& Key)
    {
        Key = Owner.ToString() + TEXT("|") + Resource.ToString();
        if (Balances.Contains(Key)) return true;
        bool Found = false; FOGResourceBalance Balance;
        Balance.OwnerEntityId = Owner; Balance.ResourceId = Resource;
        if (!Store.TryReadResourceBalance(Owner, Resource, Found, Balance.Amount, Error, Context.WorldTick)) return false;
        if (!Found) Balance.Amount = 0;
        if (Balance.Amount < 0) return MissionError(Error, TEXT("Mission source has an invalid resource balance."));
        Balances.Add(Key, Balance); return true;
    };
    for (const auto& Value : *Transfers)
    {
        const auto Transfer = Value->AsObject(); FString SourceBinding, DestinationBinding, Resource;
        int64 Amount = 0;
        if (!Transfer || !Transfer->TryGetStringField(TEXT("source"), SourceBinding) ||
            !Transfer->TryGetStringField(TEXT("destination"), DestinationBinding) ||
            !Transfer->TryGetStringField(TEXT("resource_id"), Resource) ||
            !MissionExact(*Transfer, TEXT("amount_exact"), Amount) || Amount <= 0) return false;
        const auto Source = FOGStrategicRuleExecution::ResolveEntity(SourceBinding, Context);
        const auto Destination = FOGStrategicRuleExecution::ResolveEntity(DestinationBinding, Context);
        const FOGContentId ResourceId(Resource);
        if (!Source.IsValid() || !Destination.IsValid() || Source == Destination || !ResourceId.IsValid())
            return MissionError(Error, TEXT("Mission transport does not identify distinct actual stores."));
        FString SourceKey, DestinationKey;
        if (!Read(Source, ResourceId, SourceKey) || !Read(Destination, ResourceId, DestinationKey)) return false;
        auto& From = Balances.FindChecked(SourceKey); auto& To = Balances.FindChecked(DestinationKey);
        if (From.Amount < Amount || To.Amount > MAX_int64 - Amount) return true;
        From.Amount -= Amount; To.Amount += Amount;
        auto Receipt = MakeShared<FJsonObject>();
        Receipt->SetStringField(TEXT("source_id"), Source.ToString());
        Receipt->SetStringField(TEXT("destination_id"), Destination.ToString());
        Receipt->SetStringField(TEXT("resource_id"), Resource);
        Receipt->SetStringField(TEXT("amount_exact"), LexToString(Amount));
        Receipts.Add(MakeShared<FJsonValueObject>(Receipt));
    }
    for (const auto& Entry : Balances)
        if (!Store.SetResourceBalance(Entry.Value.OwnerEntityId, Entry.Value.ResourceId, Entry.Value.Amount, Error, Context.WorldTick)) return false;
    Completed = true; return true;
}
}

bool FOGDispatchService::InitializeMissionExecution(const FOGDispatchRecord& Dispatch,
    const FString& AuthoredPlanJson, FString& Error)
{
    if (!Store.IsWriteTransactionActive() || !IsOwnedAuthoredDispatchPolicy(Dispatch.AbortPolicyJson))
        return MissionError(Error, TEXT("Mission execution must be admitted by its owning Dispatch transaction."));
    TSharedPtr<FJsonObject> Plan, Entity, Mission;
    if (!MissionObject(AuthoredPlanJson, Plan) || !ReadMissionState(Store, Dispatch.DispatchId, Entity, Mission, Error)) return false;
    if (Mission) return MissionError(Error, TEXT("An existing mission execution cannot be reinitialized."));
    const TArray<TSharedPtr<FJsonValue>>* Stages = nullptr;
    if (!Plan->TryGetArrayField(TEXT("mission_stages"), Stages)) return true; // Older authored plans remain valid.
    int64 Recovery = 0;
    if (!Stages || !MissionExact(*Plan, TEXT("recovery_world_ticks_exact"), Recovery)) return false;
    Mission = MakeShared<FJsonObject>();
    Mission->SetArrayField(TEXT("stages"), *Stages);
    Mission->SetObjectField(TEXT("stage_outcomes"), MakeShared<FJsonObject>());
    Mission->SetBoolField(TEXT("aborted"), false);
    Mission->SetBoolField(TEXT("recovering"), false);
    Mission->SetBoolField(TEXT("recovery_complete"), false);
    Mission->SetStringField(TEXT("recovery_world_ticks_exact"), LexToString(Recovery));
    int64 Next = MAX_int64;
    for (const auto& Stage : *Stages)
    {
        const auto Object = Stage->AsObject(); int64 Offset = 0;
        if (!Object || !MissionExact(*Object, TEXT("offset_world_ticks_exact"), Offset) ||
            Offset <= 0 || Offset >= Dispatch.ResolveWorldTick - Dispatch.StartWorldTick) return false;
        Next = FMath::Min(Next, Dispatch.StartWorldTick + Offset);
    }
    Mission->SetStringField(TEXT("next_due_world_tick_exact"), LexToString(Next));
    Mission->SetStringField(TEXT("updated_world_tick_exact"), LexToString(Dispatch.StartWorldTick));
    if (!MissionGovernor(Store, Dispatch, Mission.ToSharedRef(), Dispatch.StartWorldTick, Next, Error)) return false;
    Entity->SetObjectField(TEXT("mission_execution"), Mission);
    return Store.UpsertEntity(Dispatch.DispatchId, TEXT("dispatch"), Dispatch.StartWorldTick, MissionJson(Entity.ToSharedRef()), Error);
}

bool FOGDispatchService::ReadMissionAvailability(IOGWorldStore& Store, const FOGEntityId& DispatchId,
    bool& bReservesParticipants, FString& Error)
{
    bool Found = false; FOGDispatchRecord Dispatch;
    bReservesParticipants = false;
    if (!Store.TryReadDispatch(DispatchId, Found, Dispatch, Error)) return false;
    if (!Found) return true;
    return ReadOrderReservation(Store, Dispatch, bReservesParticipants, Error);
}

bool FOGDispatchService::ReadOrderReservation(IOGWorldStore& Store, const FOGDispatchRecord& Dispatch,
    bool& bReservesParticipants, FString& Error)
{
    bReservesParticipants = Dispatch.Status == EOGDispatchStatus::Active;
    if (bReservesParticipants || !IsOwnedAuthoredDispatchPolicy(Dispatch.AbortPolicyJson) ||
        (Dispatch.Status != EOGDispatchStatus::Succeeded && Dispatch.Status != EOGDispatchStatus::Failed)) return true;
    TSharedPtr<FJsonObject> Entity, Mission;
    if (!ReadMissionState(Store, Dispatch.DispatchId, Entity, Mission, Error)) return false;
    bool Recovering = false;
    if (!Mission || !Mission->TryGetBoolField(TEXT("recovering"), Recovering) || !Recovering) return true;
    // A terminal flag must not indefinitely occupy a party. Rejoin it to
    // both the immutable settlement and the recovery duration actually issued.
    FOGEntityId Cause;
    int64 Due = 0, Duration = 0;
    TSharedPtr<FJsonObject> Envelope, Plan; FString PlanText;
    if (!MissionId(*Mission, TEXT("recovery_cause_event_id"), Cause) ||
        !MissionExact(*Mission, TEXT("next_due_world_tick_exact"), Due) ||
        !MissionObject(Dispatch.AbortPolicyJson, Envelope) ||
        !Envelope->TryGetStringField(TEXT("authored_plan"), PlanText) || !MissionObject(PlanText, Plan) ||
        !MissionExact(*Plan, TEXT("recovery_world_ticks_exact"), Duration) || Duration <= 0)
        return MissionError(Error, TEXT("The party's recovery interval has lost its issued duration or cause."));
    bool Found = false; FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(Cause, Found, Receipt, Error)) return false;
    const FName ExpectedType = Dispatch.Type == EOGDispatchType::Gathering ?
        FName(TEXT("dispatch.gathering_resolved")) : FName(TEXT("dispatch.authored_resolved"));
    if (!Found || Receipt.EventId != Cause || Receipt.EventType != ExpectedType ||
        Receipt.PrimaryEntity != Dispatch.OwnerEntityId || !Receipt.RelatedEntities.Contains(Dispatch.DispatchId) ||
        !Receipt.PayloadJson.Equals(Dispatch.ResultJson, ESearchCase::CaseSensitive) || Receipt.WorldTick < Dispatch.ResolveWorldTick ||
        Duration > MAX_int64 - Receipt.WorldTick || Receipt.WorldTick + Duration != Due)
        return MissionError(Error, TEXT("The party's recovery no longer matches its settlement receipt."));
    for (const auto& Member : Dispatch.ParticipantEntityIds)
        if (!Receipt.RelatedEntities.Contains(Member))
            return MissionError(Error, TEXT("A different party cannot occupy this recovery interval."));
    bReservesParticipants = true;
    return true;
}

bool FOGDispatchService::BeginParticipantRecovery(const FOGDispatchRecord& Dispatch,
    int64 Tick, const FOGEntityId& CauseEventId, FString& Error)
{
    if (!Store.IsWriteTransactionActive()) return false;
    TSharedPtr<FJsonObject> Entity, Mission;
    if (!ReadMissionState(Store, Dispatch.DispatchId, Entity, Mission, Error)) return false;
    if (!Mission) return true;
    int64 Duration = 0, IssuedDuration = 0;
    TSharedPtr<FJsonObject> Envelope, Plan; FString PlanText;
    if (!MissionObject(Dispatch.AbortPolicyJson, Envelope) ||
        !Envelope->TryGetStringField(TEXT("authored_plan"), PlanText) || !MissionObject(PlanText, Plan) ||
        !MissionExact(*Plan, TEXT("recovery_world_ticks_exact"), IssuedDuration) ||
        !MissionExact(*Mission, TEXT("recovery_world_ticks_exact"), Duration) || Duration != IssuedDuration ||
        (Duration > 0 && Duration >= MAX_int64 - Tick))
        return MissionError(Error, TEXT("Participant recovery does not match a schedulable issued duration."));
    Mission->SetBoolField(TEXT("recovering"), Duration > 0);
    Mission->SetBoolField(TEXT("recovery_complete"), Duration == 0);
    Mission->SetStringField(TEXT("recovery_cause_event_id"), CauseEventId.ToString());
    Mission->SetStringField(TEXT("updated_world_tick_exact"), LexToString(Tick));
    Mission->SetStringField(TEXT("next_due_world_tick_exact"), LexToString(Duration > 0 ? Tick + Duration : MAX_int64));
    Mission->SetArrayField(TEXT("consequence_scopes"), {});
    Mission->SetStringField(TEXT("consequence_scope_id"), Dispatch.OwnerEntityId.ToString());
    Mission->SetNumberField(TEXT("requested_loss_bps"), 0);
    Mission->SetNumberField(TEXT("maximum_loss_bps"), 0);
    Mission->SetBoolField(TEXT("protected_collapse"), false);
    return Store.UpsertEntity(Dispatch.DispatchId, TEXT("dispatch"), Dispatch.StartWorldTick, MissionJson(Entity.ToSharedRef()), Error);
}

bool FOGDispatchService::DescribeMissionConsequences(const FOGEntityId& DispatchId, int64 Tick,
    TSharedPtr<FJsonObject>& Out, FString& Error) const
{
    Out.Reset();
    bool Found = false; FOGDispatchRecord Order;
    TSharedPtr<FJsonObject> Entity, Mission;
    if (!Store.IsWriteTransactionActive() || Tick < 0 ||
        !Store.TryReadDispatch(DispatchId, Found, Order, Error) || !Found ||
        !ReadMissionState(Store, DispatchId, Entity, Mission, Error) || !Mission) return false;
    int64 Due = MAX_int64;
    if (!MissionExact(*Mission, TEXT("next_due_world_tick_exact"), Due)) return false;
    Out = MakeShared<FJsonObject>();
    Out->SetArrayField(TEXT("consequence_scopes"), {});
    // A recall supersedes pending work without changing the saved timer.
    // Recovery only releases a reservation, never a new territorial loss.
    if (Due != Tick || Order.Status != EOGDispatchStatus::Active) return true;
    if (Entity->HasField(TEXT("dispatch_recall_id")))
        return MissionError(Error, TEXT("A recalled Dispatch retained a live mission boundary."));
    FOGWorldDirectorScheduleRecord Issued;
    if (!OGDispatchAuthored::ReadIssuance(Store, Order, Issued, Error)) return false;
    // The target may have changed hands since launch. Derive affected scopes
    // under the same canonical transaction as the imminent stage execution.
    return MissionGovernor(Store, Order, Out.ToSharedRef(), Tick, Due, Error);
}

bool FOGDispatchService::AdvanceMission(const FOGEntityId& DispatchId, int64 Tick,
    int64& OutNextDue, FString& Error)
{
    OutNextDue = MAX_int64;
    if (Tick < 0 || !DispatchId.IsValid() || !Store.IsWriteTransactionActive())
        return MissionError(Error, TEXT("A mission boundary requires the active strategic transaction."));
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed = false;
    ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    bool Found = false; FOGDispatchRecord Dispatch;
    TSharedPtr<FJsonObject> Entity, Mission;
    if (!Store.TryReadDispatch(DispatchId, Found, Dispatch, Error) || !Found ||
        !ReadMissionState(Store, DispatchId, Entity, Mission, Error)) return false;
    if (!Mission)
    { if (!Store.CommitTransaction(Error)) return false; Committed = true; return true; }
    if (!MissionExact(*Mission, TEXT("next_due_world_tick_exact"), OutNextDue)) return false;
    if (Tick < OutNextDue)
    { if (!Store.CommitTransaction(Error)) return false; Committed = true; return true; }
    if (Tick != OutNextDue)
        return MissionError(Error, TEXT("Mission progression must settle its earliest canonical boundary first."));
    FOGWorldDirectorScheduleRecord Issued;
    if (!OGDispatchAuthored::ReadIssuance(Store, Dispatch, Issued, Error)) return false;
    bool Recovering = false;
    if (!Mission->TryGetBoolField(TEXT("recovering"), Recovering)) return false;
    if (Recovering)
    {
        bool Reserved = false;
        if (Dispatch.Status == EOGDispatchStatus::Active ||
            !ReadOrderReservation(Store, Dispatch, Reserved, Error) || !Reserved) return false;
        // This releases assignment/recovery occupancy; it never revives or
        // heals a participant whose own canonical mechanics say otherwise.
        FOGWorldEvent Event;
        Event.EventId = FOGEntityId::NewId(); Event.EventType = TEXT("dispatch.participants_recovered");
        Event.WorldTick = Tick; Event.PrimaryEntity = Dispatch.OwnerEntityId;
        Event.RelatedEntities = Dispatch.ParticipantEntityIds; Event.RelatedEntities.AddUnique(DispatchId);
        Event.bChronicleEligible = true;
        auto Payload = MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("dispatch_id"), DispatchId.ToString());
        Payload->SetStringField(TEXT("summary"), TEXT("The assignment's recovery interval has elapsed."));
        Event.PayloadJson = MissionJson(Payload);
        Mission->SetBoolField(TEXT("recovering"), false); Mission->SetBoolField(TEXT("recovery_complete"), true);
        Mission->SetStringField(TEXT("recovery_receipt_event_id"), Event.EventId.ToString());
        if (!Store.AppendWorldEvent(Event, Error)) return false;
        OutNextDue = MAX_int64;
    }
    else if (Dispatch.Status != EOGDispatchStatus::Active) OutNextDue = MAX_int64;
    else
    {
        if (Entity->HasField(TEXT("dispatch_recall_id")))
            return MissionError(Error, TEXT("A recalled Dispatch cannot execute another milestone."));
        FOGStrategicRuleContext Context; TSharedPtr<FJsonObject> Plan;
        if (!MissionContext(Store, Dispatch, Tick, Context, Plan, Error)) return false;
        if (!OGDispatchAuthored::BindMissionEvidence(Store, Dispatch, *Plan, Mission, Tick, Error)) return false;
        Context.Facts = Mission;
        const TArray<TSharedPtr<FJsonValue>>* StageRows = nullptr;
        const TSharedPtr<FJsonObject>* OutcomesObject = nullptr;
        if (!Mission->TryGetArrayField(TEXT("stages"), StageRows) || !StageRows ||
            !Mission->TryGetObjectField(TEXT("stage_outcomes"), OutcomesObject) || !OutcomesObject) return false;
        auto Outcomes = *OutcomesObject;
        TArray<FOGDispatchObjectiveRecord> Objectives;
        if (!Store.ListDispatchObjectives(DispatchId, Objectives, Error)) return false;
        TArray<TSharedPtr<FJsonObject>> DueStages;
        for (const auto& Row : *StageRows)
        {
            auto Stage = Row->AsObject(); FString StageId; int64 Offset = 0;
            if (!Stage || !Stage->TryGetStringField(TEXT("stage_id"), StageId) ||
                !MissionExact(*Stage, TEXT("offset_world_ticks_exact"), Offset)) return false;
            if (!Outcomes->HasField(StageId) && Dispatch.StartWorldTick + Offset == Tick) DueStages.Add(Stage);
        }
        // Preserve the installed stage order when objective and priority tie.
        // Same-boundary effects can feed the next stage's resource or fact rule.
        DueStages.StableSort([&](const auto& A, const auto& B)
        {
            FString AId, BId; A->TryGetStringField(TEXT("objective_id"), AId); B->TryGetStringField(TEXT("objective_id"), BId);
            const auto* AO = Objectives.FindByPredicate([&](const auto& O) { return O.ObjectiveId.ToString() == AId; });
            const auto* BO = Objectives.FindByPredicate([&](const auto& O) { return O.ObjectiveId.ToString() == BId; });
            if (AO && BO && AO->bMandatory != BO->bMandatory) return AO->bMandatory;
            if (AO && BO && AO->Priority != BO->Priority) return AO->Priority > BO->Priority;
            return AId < BId;
        });
        bool Aborted = false; Mission->TryGetBoolField(TEXT("aborted"), Aborted);
        FOGEntityId LastReceipt;
        for (const auto& Stage : DueStages)
        {
            FString StageId, ObjectiveId, Requirements, AbortRule, Compatible, Exception;
            bool AbortOnFailure = false; int32 Risk = -1;
            if (!Stage->TryGetStringField(TEXT("stage_id"), StageId) ||
                !Stage->TryGetStringField(TEXT("objective_id"), ObjectiveId) ||
                !Stage->TryGetStringField(TEXT("requirements_json"), Requirements) ||
                !Stage->TryGetStringField(TEXT("abort_when_json"), AbortRule) ||
                !Stage->TryGetStringField(TEXT("compatible_with_primary_json"), Compatible) ||
                !Stage->TryGetStringField(TEXT("exceptional_event_kind"), Exception) ||
                !Stage->TryGetBoolField(TEXT("abort_on_failure"), AbortOnFailure) ||
                !Stage->TryGetNumberField(TEXT("risk_bps"), Risk)) return false;
            const auto* Objective = Objectives.FindByPredicate([&](const auto& O) { return O.ObjectiveId.ToString() == ObjectiveId; });
            if (!Objective) return MissionError(Error, TEXT("Mission stage has lost its binding objective."));
            if (Aborted) break;
            // Authority is not a launch-time lease. A previous stage can have
            // moved stock or changed control, even on this exact boundary.
            bool Access = false, Qualified = false;
            TArray<FOGEntityId> Unavailable, Skilled;
            if (!OGDispatchAuthored::ReadAuthority(Store, Dispatch, Context.TerritoryId,
                    Context.Bindings.FindChecked(TEXT("origin")), Tick, Access, Unavailable, Error) ||
                !OGDispatchAuthored::ReadIssuedQualification(Store, Dispatch, *Plan, Unavailable,
                    Tick, Qualified, Skilled, Error)) return false;
            bool TargetExists = false; FOGLocationRecord Target;
            if (!Store.TryReadLocation(Dispatch.TargetEntityId, TargetExists, Target, Error)) return false;
            TargetExists = TargetExists && Target.LocationId == Dispatch.TargetEntityId && Target.CreatedWorldTick <= Tick;
            const bool Available = Unavailable.IsEmpty();
            bool AtSite=true; TArray<FOGEntityId> Arrivals;
            if (!FOGDispatchJourney::AtObjective(Store,Dispatch,Plan,Tick,AtSite,Arrivals,Error)) return false;
            bool RequirementsMet = false, HardConstraints = true, AbortNow = false;
            FString Hard, GeneralAbort;
            Plan->TryGetStringField(TEXT("hard_constraints_json"), Hard);
            Plan->TryGetStringField(TEXT("abort_when_json"), GeneralAbort);
            if (AtSite && Available && Access && TargetExists && Qualified)
            {
                if (!Hard.IsEmpty() && !FOGStrategicRuleExecution::Evaluate(Store, Hard, Context, HardConstraints, Error)) return false;
                if (!GeneralAbort.IsEmpty() && !FOGStrategicRuleExecution::Evaluate(Store, GeneralAbort, Context, AbortNow, Error)) return false;
                if (!AbortNow && !AbortRule.IsEmpty() && !FOGStrategicRuleExecution::Evaluate(Store, AbortRule, Context, AbortNow, Error)) return false;
                if (!AbortNow && HardConstraints && !FOGStrategicRuleExecution::Evaluate(Store, Requirements, Context, RequirementsMet, Error)) return false;
            }
            HardConstraints &= AtSite && Access && TargetExists && Qualified;
            TSharedPtr<FJsonObject> ObjectivePlan;
            if (!MissionObject(Objective->StateJson, ObjectivePlan)) return false;
            FString CapabilityPredicate;
            if (RequirementsMet && ObjectivePlan->TryGetStringField(TEXT("participant_requirement"), CapabilityPredicate) && !CapabilityPredicate.IsEmpty())
            {
                int32 Minimum = 0, CapableCount = 0;
                if (!ObjectivePlan->TryGetNumberField(TEXT("minimum_qualified"), Minimum) || Minimum <= 0) return false;
                for (const auto& Participant : Dispatch.ParticipantEntityIds)
                {
                    auto ParticipantContext = Context; ParticipantContext.ActorId = Participant;
                    bool Capable = false;
                    if (!FOGStrategicRuleExecution::Evaluate(Store, CapabilityPredicate, ParticipantContext, Capable, Error)) return false;
                    if (Capable) ++CapableCount;
                }
                RequirementsMet &= CapableCount >= Minimum;
            }
            if (!Objective->bMandatory && RequirementsMet)
            {
                bool CompatibleWithPrimary = false;
                if (!FOGStrategicRuleExecution::Evaluate(Store, Compatible, Context, CompatibleWithPrimary, Error)) return false;
                RequirementsMet &= CompatibleWithPrimary;
            }
            const bool WithinRisk = (Risk < 0 ? Dispatch.RiskBps : Risk) <= Dispatch.RiskToleranceBps;
            bool Completed = RequirementsMet && HardConstraints && Available && WithinRisk && !AbortNow;
            const bool AttemptedTransfer = Completed;
            TArray<TSharedPtr<FJsonValue>> Transfers;
            if (Completed && !TransferMissionResources(Store, *Stage, Context, Completed, Transfers, Error)) return false;
            Aborted |= AbortNow || !HardConstraints || !Available || !WithinRisk || (!Completed && AbortOnFailure);
            FString TerritorialText, FacilityText;
            if (!Stage->TryGetStringField(TEXT("territorial_outcomes_json"), TerritorialText) ||
                !Stage->TryGetStringField(TEXT("facility_outcomes_json"), FacilityText)) return false;
            TArray<TSharedPtr<FJsonValue>> Territorial, Facilities;
            if (Completed && (!ReadBoundConsequences(TerritorialText, Context, Territorial, Error) ||
                !ReadBoundConsequences(FacilityText, Context, Facilities, Error))) return false;
            FOGWorldEvent Event;
            Event.EventId = FOGEntityId::NewId(); Event.EventType = TEXT("world.strategic_resolved");
            Event.WorldTick = Tick; Event.PrimaryEntity = Dispatch.OwnerEntityId;
            Event.RelatedEntities = Dispatch.ParticipantEntityIds;
            Event.RelatedEntities.AddUnique(DispatchId); Event.RelatedEntities.AddUnique(Dispatch.TargetEntityId);
            Event.RelatedEntities.AddUnique(Context.TerritoryId); Event.bChronicleEligible = true;
            auto Result = MakeShared<FJsonObject>();
            Result->SetStringField(TEXT("system"), TEXT("dispatch"));
            Result->SetStringField(TEXT("dispatch_id"), DispatchId.ToString());
            if (Plan->HasField(TEXT("journey_v1")))
            {
                TArray<TSharedPtr<FJsonValue>> Proofs;
                for (const auto& Proof:Arrivals) Proofs.Add(MakeShared<FJsonValueString>(Proof.ToString()));
                Result->SetBoolField(TEXT("party_at_destination"),AtSite);
                Result->SetArrayField(TEXT("crossing_receipts"),MoveTemp(Proofs));
            }
            Result->SetBoolField(TEXT("holding_secured"), Access);
            Result->SetBoolField(TEXT("party_available"), Available);
            Result->SetBoolField(TEXT("target_available"), TargetExists);
            Result->SetBoolField(TEXT("party_qualified"), Qualified);
            Result->SetBoolField(TEXT("hard_constraints_met"), HardConstraints);
            Result->SetBoolField(TEXT("within_risk_policy"), WithinRisk);
            Result->SetStringField(TEXT("stage_id"), StageId); Result->SetStringField(TEXT("objective_id"), ObjectiveId);
            Result->SetBoolField(TEXT("completed"), Completed); Result->SetBoolField(TEXT("aborted"), Aborted);
            Result->SetStringField(TEXT("exceptional_event_kind"), Exception);
            Result->SetStringField(TEXT("world_tick_exact"), LexToString(Tick));
            Result->SetStringField(TEXT("receipt_event_id"), Event.EventId.ToString());
            Result->SetArrayField(TEXT("resource_transfers"), Completed ? Transfers : TArray<TSharedPtr<FJsonValue>>());
            Result->SetArrayField(TEXT("territorial_outcomes"), Territorial); Result->SetArrayField(TEXT("facility_outcomes"), Facilities);
            FString Label;
            ObjectivePlan->TryGetStringField(TEXT("name"), Label);
            const TCHAR* Reason = Completed ? TEXT("Milestone reached.") :
                !Access ? TEXT("The party lost access to its issuing holding.") :
                !Available ? TEXT("A party member is no longer available.") :
                !TargetExists ? TEXT("The original destination is no longer available.") :
                !Qualified ? TEXT("The party no longer has the required skills.") :
                !AtSite ? TEXT("The whole party could not reach the destination in time.") :
                !HardConstraints ? TEXT("The order's requirements no longer hold.") :
                AbortNow ? TEXT("The return condition was met.") :
                !WithinRisk ? TEXT("Conditions exceeded the permitted risk.") :
                AttemptedTransfer ? TEXT("Stock or receiving capacity changed before delivery.") :
                TEXT("The party could not meet this milestone's requirements.");
            FString Summary = Label.IsEmpty() ? FString(Reason) : Label + TEXT(": ") + Reason;
            if (Aborted) Summary += Plan->HasField(TEXT("journey_v1"))?TEXT(" Work has stopped."):TEXT(" The party is returning.");
            Result->SetStringField(TEXT("summary"), Summary);
            Event.PayloadJson = MissionJson(Result);
            if (!Store.AppendWorldEvent(Event, Error)) return false;
            for (int32 Index = 0; Index < Territorial.Num(); ++Index)
            {
                FOGTerritoryClaimRecord Claim;
                if (!FOGTerritoryControlService(Store).ApplyResolvedOutcome(Event.EventId, Index, Tick,
                    FOGStrategicRuleExecution::CalendarResolver(), Claim, Error)) return false;
            }
            for (int32 Index = 0; Index < Facilities.Num(); ++Index)
            { FOGEntityId Receipt; if (!FOGProjectService(Store).ApplyFacilityOutcome(Event.EventId, Index, Tick, Receipt, Error)) return false; }
            Outcomes->SetObjectField(StageId, Result);
            LastReceipt=Event.EventId;
            if (Aborted || (!Exception.IsEmpty() && Exception != TEXT("None")))
            {
                FOGEntityId Report;
                if (!FOGReportService(Store).CreateReport(Dispatch.OwnerEntityId, Event.EventId, TEXT("dispatch"),
                    0, Tick, Event.PayloadJson, Report, Error)) return false;
            }
        }
        Mission->SetBoolField(TEXT("aborted"), Aborted);
        OutNextDue = MAX_int64;
        if (!Aborted)
            for (const auto& Row : *StageRows)
            {
                const auto Stage = Row->AsObject(); FString StageId; int64 Offset = 0;
                if (!Stage || !Stage->TryGetStringField(TEXT("stage_id"), StageId) ||
                    !MissionExact(*Stage, TEXT("offset_world_ticks_exact"), Offset)) return false;
                if (!Outcomes->HasField(StageId)) OutNextDue = FMath::Min(OutNextDue, Dispatch.StartWorldTick + Offset);
            }
        if (OutNextDue==MAX_int64 && Plan->HasField(TEXT("journey_v1")) &&
            !FOGDispatchJourney::Withdraw(Store,Dispatch,LastReceipt,Tick,Error)) return false;
    }
    Mission->SetStringField(TEXT("next_due_world_tick_exact"), LexToString(OutNextDue));
    Mission->SetStringField(TEXT("updated_world_tick_exact"), LexToString(Tick));
    if (!MissionGovernor(Store, Dispatch, Mission.ToSharedRef(), Tick, OutNextDue, Error)) return false;
    if (!Store.UpsertEntity(DispatchId, TEXT("dispatch"), Dispatch.StartWorldTick, MissionJson(Entity.ToSharedRef()), Error) ||
        !Store.CommitTransaction(Error)) return false;
    Committed = true; return true;
}
