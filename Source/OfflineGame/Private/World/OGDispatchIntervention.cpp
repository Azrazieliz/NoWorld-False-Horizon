#include "World/OGGatheringDispatch.h"
#include "OGDispatchJourney.h"

#include "Dom/JsonObject.h"
#include "Events/OGWorldEvent.h"
#include "Misc/LexFromString.h"
#include "Misc/ScopeExit.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGDispatchAuthored.h"
#include "World/OGDispatchService.h"
#include "World/OGSovereigntyService.h"

namespace
{
const FName RecallType(TEXT("dispatch.return_ordered"));

bool ReturnError(FString& Error, const TCHAR* Text)
{
    Error = Text;
    return false;
}

bool ReturnObject(const FString& Text, TSharedPtr<FJsonObject>& Object)
{
    return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Object) && Object.IsValid();
}

bool ReturnNumber(const FJsonObject& Object, const TCHAR* Key, int64& Number)
{
    FString Text;
    return Object.TryGetStringField(Key, Text) && LexTryParseString(Number, *Text) &&
        Number >= 0 && Text == LexToString(Number);
}

bool ReturnIdMatches(const FJsonObject& Object, const TCHAR* Key, const FOGEntityId& Id)
{
    FString Text;
    return Object.TryGetStringField(Key, Text) && Text.Equals(Id.ToString(), ESearchCase::CaseSensitive);
}

bool RetainedMission(IOGWorldStore& Store, const FOGDispatchRecord& Order, int64 Through,
    TSharedPtr<FJsonObject>& Entity, TSharedPtr<FJsonObject>& Mission, int64& Revision, FString& Error)
{
    bool Found = false; FName Kind; FString Json;
    if (!Store.TryReadEntity(Order.DispatchId, Found, Kind, Json, Revision, Error)) return false;
    if (!Found || Kind != TEXT("dispatch") || !ReturnObject(Json, Entity))
        return ReturnError(Error, TEXT("The selected order no longer has a matching party record."));
    const TSharedPtr<FJsonObject>* Child = nullptr;
    if (Entity->TryGetObjectField(TEXT("mission_execution"), Child) && Child) Mission = *Child;
    TSharedPtr<FJsonObject> Envelope, Plan;
    FString PlanText;
    if (!ReturnObject(Order.AbortPolicyJson, Envelope)) return false;
    if (!Envelope->HasField(TEXT("authored_plan"))) return !Mission && Order.Type == EOGDispatchType::Gathering;
    if (!Envelope->TryGetStringField(TEXT("authored_plan"), PlanText) || !ReturnObject(PlanText, Plan))
        return ReturnError(Error, TEXT("The order's issued terms are no longer available."));
    // A delayed Director may still owe a boundary. A review may describe the
    // pending work, but cannot allow a new instruction to jump ahead of it.
    int64 Due = MAX_int64;
    if (Mission && !ReturnNumber(*Mission, TEXT("next_due_world_tick_exact"), Due)) return false;
    return OGDispatchAuthored::BindMissionEvidence(Store, Order, *Plan, Mission, FMath::Min(Through, Due), Error);
}

bool ReadReturnReview(IOGWorldStore& Store, const FOGEntityId& Owner, const FOGEntityId& DispatchId, int64 Tick,
    FOGDispatchReview& Out, FOGDispatchRecord& Order, FOGWorldDirectorScheduleRecord& Schedule,
    TSharedPtr<FJsonObject>& Entity, TSharedPtr<FJsonObject>& Mission, int64& RecallRevision, FString& Error)
{
    Out = {}; Error.Reset();
    bool Found = false;
    if (!Owner.IsValid() || !DispatchId.IsValid() || Tick < 0 ||
        !Store.TryReadDispatch(DispatchId, Found, Order, Error)) return false;
    if (!Found || Order.OwnerEntityId != Owner || Order.DispatchId != DispatchId || Order.StartWorldTick > Tick ||
        !FOGGatheringDispatch::ReadSummary(Order, Out.Name, Out.Outcome))
        return ReturnError(Error, TEXT("This is not one of your issued orders."));
    FOGWorldEvent Recall;
    if (!OGDispatchAuthored::ReadIssuance(Store, Order, Schedule, Error) ||
        !OGDispatchAuthored::ReadRecall(Store, Order, Schedule.ScheduleId, Tick, Recall, RecallRevision, Error) ||
        !RetainedMission(Store, Order, Recall.EventId.IsValid() ? Recall.WorldTick : Tick,
            Entity, Mission, Out.Revision, Error)) return false;
    Out.OwnerId = Owner;
    Out.DispatchId = DispatchId;
    Out.ParticipantIds = Order.ParticipantEntityIds;
    Out.Deadline = Order.ResolveWorldTick;
    Out.RecallEventId = Recall.EventId;
    const bool Active = Order.Status == EOGDispatchStatus::Active;
    Out.bReturning = Active && Recall.EventId.IsValid();
    int64 Due = MAX_int64;
    if (Mission)
    {
        bool Recovering = false, Aborted = false;
        const TSharedPtr<FJsonObject>* Outcomes = nullptr;
        if (!ReturnNumber(*Mission, TEXT("next_due_world_tick_exact"), Due) ||
            !ReturnNumber(*Mission, TEXT("recovery_world_ticks_exact"), Out.RecoveryDuration) ||
            !Mission->TryGetBoolField(TEXT("recovering"), Recovering) ||
            !Mission->TryGetBoolField(TEXT("aborted"), Aborted) ||
            !Mission->TryGetObjectField(TEXT("stage_outcomes"), Outcomes) || !Outcomes || !Outcomes->IsValid())
            return ReturnError(Error, TEXT("The party's progress record is incomplete."));
        Out.bReturning |= Active && Aborted;
        if (Active && !Out.bReturning && Due != MAX_int64) Out.NextMilestone = Due;
        if (Recovering)
        {
            bool Reserved = false;
            if (!FOGDispatchService::ReadMissionAvailability(Store, DispatchId, Reserved, Error)) return false;
            if (!Reserved || Active) return ReturnError(Error, TEXT("This recovery does not match the settled order."));
            Out.RecoveryUntil = Due;
        }
        TArray<TPair<int64, FString>> Reports;
        for (const auto& Result : (*Outcomes)->Values)
        {
            const auto Payload = Result.Value->AsObject();
            int64 At = 0; FString Summary;
            if (!Payload || !ReturnNumber(*Payload, TEXT("world_tick_exact"), At) ||
                !Payload->TryGetStringField(TEXT("summary"), Summary)) return false;
            Reports.Emplace(At, MoveTemp(Summary));
        }
        Reports.StableSort([](const auto& A, const auto& B) { return A.Key < B.Key; });
        for (auto& Report : Reports) Out.Milestones.Add(MoveTemp(Report.Value));
    }
    if (Out.bReturning)
        Out.Outcome = TEXT("Returning. Expected at world tick ") + FText::AsNumber(Out.Deadline).ToString() + TEXT(".");
    if (!FOGDispatchJourney::Review(Store,Order,Tick,Out,Error)) return false;
    if (!Active || Out.bReturning || Tick >= Out.Deadline || Tick >= Due || Schedule.Status != TEXT("scheduled"))
        return true;
    // Ending the owner's own order is not authority to redirect a former
    // subordinate. An unavailable party follows its original abort policy.
    for (const auto& Member : Order.ParticipantEntityIds)
    {
        bool Allowed = false;
        if (!FOGSovereigntyService(Store).CanCommandManifestation(Owner, Member, Tick, NAME_None, Allowed, Error))
            return false;
        if (!Allowed) return true;
    }
    Out.bCanRecall = true;
    return true;
}
}

bool OGDispatchAuthored::ReadRecall(IOGWorldStore& Store, const FOGDispatchRecord& Order,
    const FOGEntityId& ScheduleId, int64 Tick, FOGWorldEvent& Recall, int64& ReviewedRevision, FString& Error)
{
    Recall = {}; ReviewedRevision = -1;
    TArray<FOGWorldEvent> Rows; FOGWorldEventCursor Next;
    if (!Store.ListWorldEventsPage(Order.DispatchId, RecallType, false, 2, {}, Rows, Next, Error)) return false;
    bool Found = false; FName Kind; FString State; int64 Revision = -1;
    TSharedPtr<FJsonObject> Entity;
    if (!Store.TryReadEntity(Order.DispatchId, Found, Kind, State, Revision, Error)) return false;
    if (!Found || Kind != TEXT("dispatch") || !ReturnObject(State, Entity))
        return ReturnError(Error, TEXT("The party has lost its issued order."));
    if (Rows.IsEmpty())
        return !Entity->HasField(TEXT("dispatch_recall_id")) ||
            ReturnError(Error, TEXT("The party's return is missing its original instruction."));
    if (Rows.Num() != 1 || Next.EventId.IsValid())
        return ReturnError(Error, TEXT("There is more than one return instruction for this order."));
    const auto& Event = Rows[0];
    TSharedPtr<FJsonObject> Payload; int64 Expected = -1;
    if (!Event.EventId.IsValid() || Event.EventType != RecallType || Event.PrimaryEntity != Order.OwnerEntityId ||
        !Event.RelatedEntities.Contains(Order.DispatchId) || Event.WorldTick < Order.StartWorldTick ||
        Event.WorldTick >= Order.ResolveWorldTick || Event.WorldTick > Tick || !ReturnObject(Event.PayloadJson, Payload) ||
        !ReturnIdMatches(*Payload, TEXT("dispatch_id"), Order.DispatchId) ||
        !ReturnIdMatches(*Payload, TEXT("deadline_schedule_id"), ScheduleId) ||
        !ReturnIdMatches(*Entity, TEXT("dispatch_recall_id"), Event.EventId) ||
        !ReturnNumber(*Payload, TEXT("expected_return_world_tick_exact"), Expected) || Expected != Order.ResolveWorldTick ||
        !ReturnNumber(*Payload, TEXT("reviewed_revision_exact"), ReviewedRevision) || ReviewedRevision >= Revision)
        return ReturnError(Error, TEXT("The return instruction does not match this order and deadline."));
    for (const auto& Member : Order.ParticipantEntityIds)
        if (!Event.RelatedEntities.Contains(Member))
            return ReturnError(Error, TEXT("The return instruction does not match this party."));
    Recall = Event;
    return true;
}

bool FOGGatheringDispatch::ReviewOrder(const FOGEntityId& Ruler, const FOGEntityId& DispatchId, int64 Tick,
    FOGDispatchReview& Out, FString& Error) const
{
    FOGDispatchRecord Order; FOGWorldDirectorScheduleRecord Schedule;
    TSharedPtr<FJsonObject> Entity, Mission; int64 RecallRevision = -1;
    return ReadReturnReview(Store, Ruler, DispatchId, Tick, Out, Order, Schedule, Entity, Mission, RecallRevision, Error);
}

bool FOGGatheringDispatch::Recall(const FOGEntityId& Ruler, const FOGEntityId& DispatchId, int64 ReviewedRevision,
    const FOGEntityId& Request, FOGCanonicalClockRuntime& Clock, FString& Error)
{
    Error.Reset();
    const int64 Tick = Clock.GetCanonicalWorldTick();
    if (!IsInGameThread() || Tick < 0 || !Clock.IsBoundToStore(Store) || Clock.IsResolvingGameplayAction() ||
        Store.IsWriteTransactionActive() || !Request.IsValid() || ReviewedRevision < 0)
        return ReturnError(Error, TEXT("Review the party from the current World before ordering its return."));
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed = false;
    ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    FOGDispatchReview Review; FOGDispatchRecord Order; FOGWorldDirectorScheduleRecord Schedule;
    TSharedPtr<FJsonObject> Entity, Mission; int64 RecallRevision = -1;
    if (!ReadReturnReview(Store, Ruler, DispatchId, Tick, Review, Order, Schedule,
        Entity, Mission, RecallRevision, Error)) return false;
    if (Review.RecallEventId == Request && RecallRevision == ReviewedRevision)
    {
        // A retry can arrive even after the party has returned and recovered.
        Committed = Store.CommitTransaction(Error);
        return Committed;
    }
    if (!Review.bCanRecall || Review.Revision != ReviewedRevision)
        return ReturnError(Error, TEXT("The party's orders or circumstances changed. Review them again."));
    bool Used = false; FOGWorldEvent Previous;
    if (!Store.TryReadWorldEvent(Request, Used, Previous, Error)) return false;
    if (Used) return ReturnError(Error, TEXT("That instruction belongs to a different order."));

    FOGWorldEvent Event;
    Event.EventId = Request; Event.EventType = RecallType; Event.WorldTick = Tick;
    Event.PrimaryEntity = Ruler; Event.RelatedEntities = Order.ParticipantEntityIds;
    Event.RelatedEntities.AddUnique(DispatchId); Event.bChronicleEligible = true;
    auto Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("dispatch_id"), DispatchId.ToString());
    Payload->SetStringField(TEXT("deadline_schedule_id"), Schedule.ScheduleId.ToString());
    Payload->SetStringField(TEXT("reviewed_revision_exact"), LexToString(ReviewedRevision));
    Payload->SetStringField(TEXT("expected_return_world_tick_exact"), LexToString(Order.ResolveWorldTick));
    Payload->SetStringField(TEXT("summary"), Review.Name + TEXT(": the party was called back."));
    if (!FJsonSerializer::Serialize(Payload, TJsonWriterFactory<>::Create(&Event.PayloadJson))) return false;
    // Keep the immutable deadline and occupancy. Existing strategic timers
    // become no-ops; only the original settlement may start recovery.
    if (Mission)
    {
        Mission->SetStringField(TEXT("next_due_world_tick_exact"), LexToString(MAX_int64));
        Mission->SetStringField(TEXT("updated_world_tick_exact"), LexToString(Tick));
        Mission->SetArrayField(TEXT("consequence_scopes"), {});
        Mission->SetNumberField(TEXT("requested_loss_bps"), 0);
        Mission->SetNumberField(TEXT("maximum_loss_bps"), 0);
        Mission->SetBoolField(TEXT("protected_collapse"), false);
    }
    Entity->SetStringField(TEXT("dispatch_recall_id"), Request.ToString());
    FString State;
    if (!FJsonSerializer::Serialize(Entity.ToSharedRef(), TJsonWriterFactory<>::Create(&State)) ||
        !Store.AppendWorldEvent(Event, Error) ||
        !Store.UpsertEntity(DispatchId, TEXT("dispatch"), Order.StartWorldTick, State, Error) ||
        !FOGDispatchJourney::Withdraw(Store,Order,Request,Tick,Error) ||
        !Store.CommitTransaction(Error)) return false;
    Committed = true;
    return true;
}

bool OGDispatchAuthored::SettleRecall(IOGWorldStore& Store, const FOGDispatchRecord& Order,
    const FOGDispatchResolutionContext& Policy, const FOGWorldEvent& Recall, bool bOffline,
    FOGDispatchResolutionResult& Result, FString& Error)
{
    // A returned party cannot complete pending objectives or deliver new
    // rewards. Prior milestones stay in the journal and are not refunded.
    if (Policy.MandatoryObjectives.IsEmpty() || !Policy.AbortPolicyJson.Equals(Order.AbortPolicyJson, ESearchCase::CaseSensitive))
        return ReturnError(Error, TEXT("The return no longer matches the original order."));
    TSharedPtr<FJsonObject> Entity, Mission; int64 Revision = -1;
    if (!RetainedMission(Store, Order, Recall.WorldTick, Entity, Mission, Revision, Error) ||
        !ReturnIdMatches(*Entity, TEXT("dispatch_recall_id"), Recall.EventId))
        return ReturnError(Error, TEXT("The party's return could not be joined to the original instruction."));
    if (Recall.PrimaryEntity != Order.OwnerEntityId || Recall.EventType != RecallType ||
        !Recall.RelatedEntities.Contains(Order.DispatchId) || Recall.WorldTick < Order.StartWorldTick ||
        Recall.WorldTick >= Order.ResolveWorldTick)
        return ReturnError(Error, TEXT("The issuer did not withdraw this order before its deadline."));
    Result.bSurvivalAbortPolicyEvaluated = true;
    TSharedPtr<FJsonObject> Envelope;
    FString Definition, Plan;
    if (!ReturnObject(Policy.AbortPolicyJson, Envelope) ||
        !Envelope->TryGetStringField(TEXT("definition_id"), Definition)) return false;
    if (Order.Type == EOGDispatchType::Gathering)
    {
        if (Policy.MandatoryObjectives.Num() != 1 || !Policy.SecondaryObjectives.IsEmpty() ||
            !Policy.HardConstraints.IsEmpty() || Policy.MandatoryObjectives[0].ObjectiveId != FOGContentId(Definition))
            return ReturnError(Error, TEXT("The recalled collection does not match its original assignment."));
    }
    else if (!Envelope->TryGetStringField(TEXT("authored_plan"), Plan) || Policy.HardConstraints.Num() != 1 ||
        Policy.HardConstraints[0].ConstraintId != FOGContentId(Definition) ||
        !Policy.HardConstraints[0].StateJson.Equals(Plan, ESearchCase::CaseSensitive))
        return ReturnError(Error, TEXT("The recalled mission no longer matches its issued constraints."));
    // Continued issuer authority is necessary regardless of other conditions.
    // Evaluate the terminal withdrawal, never simulate an abandoned objective.
    Result.bHardConstraintsEvaluated = true;
    TArray<TSharedPtr<FJsonValue>> Stopped;
    for (const auto& Objective : Policy.MandatoryObjectives)
    {
        if (!Objective.bMandatory || !Objective.ObjectiveId.IsValid() || Objective.TargetEntityId != Order.TargetEntityId ||
            Objective.DispatchId != Order.DispatchId)
            return ReturnError(Error, TEXT("The recalled party's objectives do not match its original order."));
        Stopped.Add(MakeShared<FJsonValueString>(Objective.ObjectiveId.ToString()));
    }
    Result.bMandatoryObjectivesEvaluated = true;
    TArray<TSharedPtr<FJsonValue>> Members, MilestoneReceipts;
    for (const auto& Member : Order.ParticipantEntityIds)
        Members.Add(MakeShared<FJsonValueString>(Member.ToString()));
    if (Mission)
    {
        const auto& Outcomes = Mission->GetObjectField(TEXT("stage_outcomes"));
        for (const auto& Row : Outcomes->Values)
        {
            FString Id;
            if (!Row.Value->AsObject()->TryGetStringField(TEXT("receipt_event_id"), Id)) return false;
            MilestoneReceipts.Add(MakeShared<FJsonValueString>(Id));
        }
    }
    auto Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("dispatch_id"), Order.DispatchId.ToString());
    Payload->SetStringField(TEXT("recall_event_id"), Recall.EventId.ToString());
    Payload->SetStringField(TEXT("outcome"), TEXT("recalled"));
    Payload->SetStringField(TEXT("delivered_exact"), TEXT("0"));
    Payload->SetStringField(TEXT("summary"), MilestoneReceipts.IsEmpty() ?
        TEXT("The party returned on your orders.") :
        TEXT("The party returned on your orders. Earlier results still stand."));
    Payload->SetArrayField(TEXT("participant_ids"), Members);
    Payload->SetArrayField(TEXT("retained_milestone_receipts"), MilestoneReceipts);
    Payload->SetArrayField(TEXT("stopped_objectives"), Stopped);
    Payload->SetBoolField(TEXT("offline"), bOffline);
    Payload->SetBoolField(TEXT("hard_constraints_met"), false);
    Payload->SetBoolField(TEXT("secondary_evaluated"), false);
    Result.bSucceeded = false; Result.OutcomeState = TEXT("recalled");
    return FJsonSerializer::Serialize(Payload, TJsonWriterFactory<>::Create(&Result.ResultJson));
}
