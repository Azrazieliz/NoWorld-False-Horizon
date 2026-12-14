#include "OGMilitaryWait.h"
#include "OGMilitaryAdmission.h"
#include "OGMilitaryIntervention.h"
#include "OGMilitaryLogisticsInternal.h"
#include "OGMilitaryObjectives.h"
#include "World/OGFactionWarService.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "JsonObjectConverter.h"

namespace OGMilitaryWait
{
using namespace OGMilitaryLogistics;
using FRecord=TSharedPtr<FJsonObject>;
constexpr const TCHAR* ParkedKey=TEXT("parked_receipt_id");
constexpr const TCHAR* RequestKey=TEXT("owner_reconsideration_receipt_id");
constexpr const TCHAR* WitnessKey=TEXT("military_wait_witness");
constexpr const TCHAR* OwnerTimer=TEXT("owner_reconsideration");

FOGEntityId Reserve(const FRecord& State,const FRecord& Payload,int64 Due)
{
    State->RemoveField(ParkedKey);
    const auto Status=State->GetStringField(TEXT("status"));
    if (Status==TEXT("active")) return Id(State,TEXT("phase_admission_receipt_id"));
    if (Status!=TEXT("awaiting_command") && Status!=TEXT("awaiting_phase") && Status!=TEXT("awaiting_outcome")) return {};
    Payload->SetBoolField(TEXT("manual_reconsideration"),Due==INDEX_NONE);
    if (Due!=INDEX_NONE) return {};
    const auto Receipt=FOGEntityId::NewId();
    Put(State,ParkedKey,Receipt); Put(Payload,ParkedKey,Receipt);
    return Receipt;
}

namespace
{
bool WaitProof(IOGWorldStore& Store,const FOGEntityId& Operation,const FOGWarOrderRecord& Order,
    const FRecord& State,const FRecord& Outcome,int64 Start,FOGEntityId& Receipt,FString& Error)
{
    const auto Status=State->GetStringField(TEXT("status"));
    const auto Matches=[&](const FOGWorldEvent& Event)
    {
        return Event.PrimaryEntity==Operation && Event.WorldTick==Start && Event.EventId.IsValid() &&
            Event.RelatedEntities.Contains(Order.WarId) &&
            (Status==TEXT("awaiting_outcome") ? Event.EventType==TEXT("war.operation_unresolved") :
                (Event.EventType==TEXT("war.command_decided") || Event.EventType==TEXT("war.operation_reconsidered")) &&
                Event.RelatedEntities.Contains(Order.OrderId)) &&
            Event.PayloadJson.Equals(Order.OutcomeJson,ESearchCase::CaseSensitive);
    };
    Receipt=Id(State,ParkedKey);
    if (State->HasField(ParkedKey) || Outcome->HasField(ParkedKey))
    {
        bool Found=false,Manual=false; FOGWorldEvent Event;
        if (!Receipt.IsValid() || Id(Outcome,ParkedKey)!=Receipt ||
            !Outcome->TryGetBoolField(TEXT("manual_reconsideration"),Manual) || !Manual ||
            !Store.TryReadWorldEvent(Receipt,Found,Event,Error) || !Found || Event.EventId!=Receipt || !Matches(Event))
        { if (Error.IsEmpty()) Error=TEXT("The original waiting decision is no longer available."); return false; }
        return true;
    }
    // Older orders did not retain the wait receipt ID. Only the exact
    // operation and original response at that wait boundary can recover it.
    // UUID sort order is not authority for two same-tick responses.
    FOGWorldEventCursor Before;
    for (;;)
    {
        FOGWorldEventCursor Next; TArray<FOGWorldEvent> Page;
        if (!Store.ListWorldEventsPage(Operation,NAME_None,false,16,Before,Page,Next,Error)) return false;
        bool EarlierTick=false;
        for (const auto& Event:Page)
        {
            if (Event.WorldTick<Start) { EarlierTick=true; break; }
            if (!Matches(Event)) continue;
            if (!Receipt.IsValid()) Receipt=Event.EventId;
            else
            {
                bool Comparable=false,Later=false;
                if (!Store.WasEventAppendedBefore(Receipt,Event.EventId,Comparable,Later,Error) || !Comparable)
                { if (Error.IsEmpty()) Error=TEXT("The waiting decisions cannot be ordered."); return false; }
                if (Later) Receipt=Event.EventId;
            }
        }
        if (EarlierTick || !Next.EventId.IsValid()) break;
        if (Next.EventId==Before.EventId || Page.IsEmpty())
        { Error=TEXT("Waiting decision history did not advance."); return false; }
        Before=Next;
    }
    if (!Receipt.IsValid()) { Error=TEXT("No original waiting decision matches this exact order."); return false; }
    return true;
}

bool Review(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGEntityId& Owner,const FOGEntityId& WarId,
    const FOGEntityId& Holding,const FOGEntityId& OrderId,int64 At,uint64 Epoch,FOGMilitaryWaitReview& Out,
    FRecord& State,int64& Created,int64& Sequence,FOGEntityId& Wait,FString& Error)
{
    Out={}; State.Reset(); Wait={}; Created=Sequence=0;
    bool Found=false; FOGWarOrderRecord Order;
    if (!Owner.IsValid() || !WarId.IsValid() || !Holding.IsValid() || !OrderId.IsValid() || At<0 ||
        !Store.TryReadWarOrder(OrderId,Found,Order,Error) || !Found || Order.OrderId!=OrderId ||
        Order.WarId!=WarId || Order.IssuerEntityId!=Owner || Order.IssuedWorldTick<0 || Order.IssuedWorldTick>At ||
        Order.OutcomeState!=TEXT("delayed"))
    { if (Error.IsEmpty()) Error=TEXT("The original command is no longer waiting for this Ruler."); return false; }
    FRecord Result;
    if (!Parse(Order.OutcomeJson,Result,Error)) return false;
    const auto Operation=Id(Result,TEXT("operation_id"));
    FName Kind; FString Saved; int64 Revision=0,Updated=0,Due=0,Start=0,Delay=0;
    if (!Operation.IsValid() || !Store.TryReadEntity(Operation,Found,Kind,Saved,Revision,Error) ||
        !Found || Kind!=TEXT("military_operation") || !Parse(Saved,State,Error) ||
        Id(State,TEXT("owner_id"))!=Owner || Id(State,TEXT("war_id"))!=WarId || Id(State,TEXT("order_id"))!=OrderId ||
        Id(State,TEXT("territory_id"))!=Holding || Id(State,TEXT("front_id"))!=Order.FrontId ||
        !Tick(State,TEXT("created_tick"),Created,Error) || Created<Order.IssuedWorldTick ||
        !Tick(State,TEXT("updated_tick"),Updated,Error) || Updated<Created || Updated>At ||
        !Tick(State,TEXT("sequence"),Sequence,Error) || Sequence<0 || Sequence>=MAX_int64-1 ||
        !Tick(State,TEXT("next_due_tick"),Due,Error))
    { if (Error.IsEmpty()) Error=TEXT("The selected operation does not match this order and holding."); return false; }
    if (Due!=INDEX_NONE || State->HasField(RequestKey) || State->HasField(TEXT("physical_resolution_pending"))) return true;
    const auto Status=State->GetStringField(TEXT("status"));
    if (Status!=TEXT("awaiting_command") && Status!=TEXT("awaiting_phase") && Status!=TEXT("awaiting_outcome")) return true;
    if (State->GetStringField(TEXT("timer_kind"))!=TEXT("wait") ||
        !Tick(State,TEXT("wait_start_tick"),Start,Error) || Start<Created || Start>Updated ||
        !Tick(State,TEXT("wait_duration_ticks"),Delay,Error) || Delay!=0 ||
        !WaitProof(Store,Operation,Order,State,Result,Start,Wait,Error))
    { if (Error.IsEmpty()) Error=TEXT("This order is not parked at its original decision."); return false; }

    FOGMilitaryOperationPlan Plan; FString Terms;
    double IndexValue=0;
    if (!State->TryGetStringField(TEXT("plan_json"),Terms) ||
        !FJsonObjectConverter::JsonObjectStringToUStruct(Terms,&Plan,0,0) ||
        !State->TryGetNumberField(TEXT("phase_index"),IndexValue) || !FMath::IsFinite(IndexValue) ||
        IndexValue<0 || IndexValue>=Plan.Phases.Num() || IndexValue!=static_cast<int32>(IndexValue))
    { Error=TEXT("The operation's original stage cannot be recovered."); return false; }
    const auto& Phase=Plan.Phases[static_cast<int32>(IndexValue)];
    Out.bAlreadyPaid=Status==TEXT("awaiting_outcome"); Out.bAwaitingCommand=Status==TEXT("awaiting_command");
    if (Out.bAwaitingCommand)
    {
        const auto Decision=FName(*State->GetStringField(TEXT("command_decision")));
        if (IndexValue!=0 || !Plan.CommandDecisions.ContainsByPredicate([&](const auto& D)
            { return D.DecisionId==Decision && D.Response==TEXT("delay") && D.ReconsiderationTicks==0; }))
        { Error=TEXT("The command has no explicit open-ended decision."); return false; }
    }
    else if (Phase.ReevaluationDelayTicks!=0 || Phase.PhaseId.ToString()!=State->GetStringField(TEXT("phase_id")))
    { Error=TEXT("This phase has no open-ended waiting decision."); return false; }

    FOGWarRecord War; TArray<FOGEntityId> OpponentIds; TArray<FOGArmyRecord> Own,Opposing;
    if (!Store.TryReadWar(WarId,Found,War,Error) || !Found || War.WarId!=WarId || War.StartWorldTick>At ||
        War.Status!=EOGWarStatus::Active || !Ids(State,TEXT("army_ids"),Out.Assigned,Error) ||
        !Ids(State,TEXT("opposing_army_ids"),OpponentIds,Error) || !ReadArmies(Store,Out.Assigned,Own,Error) ||
        !ReadArmies(Store,OpponentIds,Opposing,Error) || !ForcesOnWarSides(War,Own,Opposing))
    { if (Error.IsEmpty()) Error=TEXT("The original campaign or its actual participating forces changed."); return false; }
    FString Denied;
    if (!OGMilitaryAdmission::Continue(Store,Operation,State,Own,At,Denied,Error)) return false;
    if (!Denied.IsEmpty()) { Error=Denied; return false; }
    if (!OGMilitaryIntervention::Verify(Store,Operation,State,At,Error)) return false;

    Out.OrderId=OrderId; Out.OperationId=Operation; Out.WarId=WarId; Out.FrontId=Order.FrontId;
    Out.HoldingId=Holding; Out.LocationId=Id(State,TEXT("location_id")); Out.DefinitionId=Order.IntentId;
    Out.ObjectiveId=FOGContentId(State->GetStringField(TEXT("objective_id")));
    Out.StageNumber=static_cast<int32>(IndexValue)+1; Out.DurationTicks=Phase.DurationTicks; Out.bLocalDuration=Phase.bLocalDuration;
    const FRecord* Choice=nullptr;
    if (State->TryGetObjectField(TEXT("objective_choice_v1"),Choice) && Choice && *Choice)
        (*Choice)->TryGetBoolField(TEXT("declaring"),Out.bDeclaringObjective);
    auto Proof=MakeShared<FJsonObject>(); Put(Proof,TEXT("wait"),Wait); Put(Proof,TEXT("operation"),Operation);
    Proof->SetStringField(TEXT("epoch"),LexToString(Epoch)); PutTick(Proof,TEXT("revision"),Revision);
    Proof->SetStringField(TEXT("saved"),OGMilitaryObjectives::Fingerprint(Saved));
    Proof->SetStringField(TEXT("terms"),OGMilitaryObjectives::Fingerprint(Order.ConstraintsJson));
    FString Current;
    if (!FJsonObjectConverter::UStructToJsonObjectString(War,Current)) return false;
    Proof->SetStringField(TEXT("war"),Current);
    if (Order.FrontId.IsValid())
    {
        FOGWarFrontRecord Front;
        if (!Store.TryReadWarFront(Order.FrontId,Found,Front,Error) || !Found ||
            !FJsonObjectConverter::UStructToJsonObjectString(Front,Current)) return false;
        Proof->SetStringField(TEXT("front"),Current);
    }
    for (const auto& Force:Own)
    {
        if (!FJsonObjectConverter::UStructToJsonObjectString(Force,Current)) return false;
        Proof->SetStringField(Force.ArmyId.ToString(),Current);
        Proof->SetStringField(TEXT("count:")+Force.ArmyId.ToString(),LexToString(Force.Headcount));
    }
    // A paid phase can only retry its outcome. An unpaid phase must still
    // have the actual definition, terms and source publication it enrolled.
    if (!Out.bAlreadyPaid)
    {
        auto* Library=UOGDefinitionLibrary::Get();
        auto* Definition=Library?Cast<UOGMilitaryOperationDefinition>(Library->Resolve(TEXT("world.military_operation"),Order.IntentId)):nullptr;
        const FRecord* Original=nullptr; FRecord Source; FString OriginalTerms;
        if (!Definition || !Definition->ValidateDefinition(Error) ||
            !State->TryGetObjectField(TEXT("definition_provenance"),Original) || !Original || !*Original ||
            !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,Host,Source,Error) ||
            !Json(Source).Equals(Json(*Original),ESearchCase::CaseSensitive) ||
            !FJsonObjectConverter::UStructToJsonObjectString(Plan,OriginalTerms) ||
            !FJsonObjectConverter::UStructToJsonObjectString(Definition->Plan,Current) ||
            !Current.Equals(OriginalTerms,ESearchCase::CaseSensitive))
        { if (Error.IsEmpty()) Error=TEXT("The original operation terms are not currently available."); return false; }
        TMap<FOGContentId,int64> Costs;
        for (const auto& Cost:Phase.Costs)
        {
            int64& Total=Costs.FindOrAdd(Cost.ResourceId);
            if (!Cost.ResourceId.IsValid() || Cost.Amount<0 || Total>MAX_int64-Cost.Amount)
            { Error=TEXT("The retained stage cost is not representable."); return false; }
            Total+=Cost.Amount;
        }
        TArray<FOGContentId> Keys; Costs.GetKeys(Keys);
        Keys.Sort([](const auto& L,const auto& R){return L.ToString()<R.ToString();});
        for (const auto& Key:Keys)
        {
            FOGProjectResourceCost Row; Row.ResourceId=Key; Row.Amount=Costs.FindChecked(Key);
            int64 Balance=0;
            if (!Store.TryReadResourceBalance(Owner,Key,Found,Balance,Error,At)) return false;
            Out.Costs.Add(Row); Out.Balances.Add(Key,Balance);
            Proof->SetStringField(TEXT("balance:")+Key.ToString(),LexToString(Balance));
        }
    }
    Out.Witness=OGMilitaryObjectives::Fingerprint(Json(Proof)); Out.bCanAsk=true; return true;
}
}

bool ConsumeOwnerWake(IOGWorldStore& Store,const FOGEntityId& Operation,const FRecord& State,int64 Due,FString& Error)
{
    FString Timer;
    State->TryGetStringField(TEXT("timer_kind"),Timer);
    if (Timer!=OwnerTimer && !State->HasField(RequestKey)) return true;
    const auto Receipt=Id(State,RequestKey); bool Found=false,Ordered=false,Comparable=false;
    FOGWorldEvent Event; FRecord Result,Payload; const FRecord* Intent=nullptr; double Action=0;
    FString Text,Proof,Requested;
    if (Timer!=OwnerTimer || !Receipt.IsValid() ||
        (State->HasField(ParkedKey) && Id(State,ParkedKey)!=Id(State,TEXT("owner_wait_source_id"))) ||
        !Store.TryReadWorldEvent(Receipt,Found,Event,Error) || !Found || Event.EventId!=Receipt ||
        Event.EventType!=TEXT("world.strategic_command_applied") || Event.WorldTick!=Due ||
        Event.PrimaryEntity!=Id(State,TEXT("owner_id")) || !Event.RelatedEntities.Contains(Operation) ||
        !Store.WasEventAppendedBefore(Id(State,TEXT("owner_wait_source_id")),Receipt,Comparable,Ordered,Error) ||
        !Comparable || !Ordered || !Parse(Event.PayloadJson,Result,Error) || Id(Result,TEXT("result_entity_id"))!=Operation ||
        !Result->TryGetObjectField(TEXT("intent"),Intent) || !Intent || !*Intent ||
        !Id(*Intent,TEXT("request_id")).IsValid() || !Event.RelatedEntities.Contains(Id(*Intent,TEXT("request_id"))) ||
        !(*Intent)->TryGetNumberField(TEXT("action"),Action) || Action!=static_cast<uint8>(EOGWorldStrategicAction::ReconsiderMilitaryOrder) ||
        Id(*Intent,TEXT("ruler_id"))!=Event.PrimaryEntity || Id(*Intent,TEXT("subject_id"))!=Id(State,TEXT("order_id")) ||
        Id(*Intent,TEXT("target_id"))!=Operation || Id(*Intent,TEXT("territory_id"))!=Id(State,TEXT("territory_id")) ||
        !(*Intent)->TryGetStringField(TEXT("payload_json"),Text) || !Parse(Text,Payload,Error) ||
        Id(Payload,TEXT("war_id"))!=Id(State,TEXT("war_id")) || !Payload->TryGetStringField(WitnessKey,Proof) ||
        !State->TryGetStringField(WitnessKey,Requested) || Proof.IsEmpty() || Proof!=Requested)
    { if (Error.IsEmpty()) Error=TEXT("Reconsideration lost its original reviewed order or command receipt."); return false; }
    State->RemoveField(RequestKey); State->RemoveField(TEXT("owner_wait_source_id")); State->RemoveField(WitnessKey);
    State->RemoveField(ParkedKey); State->SetStringField(TEXT("timer_kind"),TEXT("wait"));
    return true;
}

bool CommandSummary(const FOGEntityId& Owner,const FOGEntityId& Operation,FString& StateJson,FString& Error)
{
    FRecord State; int64 Due=0;
    if (!Parse(StateJson,State,Error) || Id(State,TEXT("owner_id"))!=Owner ||
        !Id(State,TEXT("order_id")).IsValid() || !Tick(State,TEXT("next_due_tick"),Due,Error)) return false;
    auto Summary=MakeShared<FJsonObject>(); Put(Summary,TEXT("operation_id"),Operation); Put(Summary,TEXT("order_id"),Id(State,TEXT("order_id")));
    Put(Summary,TEXT("war_id"),Id(State,TEXT("war_id"))); PutTick(Summary,TEXT("next_due_tick"),Due);
    Summary->SetStringField(TEXT("status"),State->GetStringField(TEXT("status")));
    if (Id(State,RequestKey).IsValid()) Put(Summary,RequestKey,Id(State,RequestKey));
    StateJson=Json(Summary); return true;
}
}

bool FOGFactionWarService::ReviewMilitaryWait(const FOGEntityId& Owner,const FOGEntityId& War,const FOGEntityId& Holding,
    const FOGEntityId& Order,int64 At,FOGOptionalPackageHost* Host,FOGMilitaryWaitReview& Out,FString& Error)
{
    Out={}; Error.Reset(); FOGCanonicalReadStamp Before,After;
    if (!IsInGameThread() || Store.IsWriteTransactionActive() || !Store.TryGetCanonicalReadStamp(Before))
    { Error=TEXT("This order needs a current campaign review."); return false; }
    FOGStrategicDefinitionScope Scope(Store,Host);
    FOGMilitaryWaitReview Current; TSharedPtr<FJsonObject> State; int64 Created=0,Sequence=0; FOGEntityId Wait;
    if (!OGMilitaryWait::Review(Store,Host,Owner,War,Holding,Order,At,Before.DatabaseEpoch,Current,State,Created,Sequence,Wait,Error) ||
        !Store.TryGetCanonicalReadStamp(After) || Before!=After)
    { if (Error.IsEmpty()) Error=TEXT("The campaign changed during review."); return false; }
    Out=MoveTemp(Current); return true;
}

bool FOGFactionWarService::ReconsiderMilitaryOrder(const FOGEntityId& Owner,const FOGEntityId& War,const FOGEntityId& Holding,
    const FOGEntityId& Order,const FOGEntityId& Operation,const FOGEntityId& CommandReceipt,
    const FString& Witness,int64 At,FOGOptionalPackageHost* Host,FString& Error)
{
    using namespace OGMilitaryLogistics;
    FOGCanonicalReadStamp Stamp; FOGMilitaryWaitReview Current; TSharedPtr<FJsonObject> State;
    int64 Created=0,Sequence=0; FOGEntityId Wait;
    if (!CommandReceipt.IsValid() || Witness.IsEmpty() || !Store.TryGetActiveTransactionReadStamp(Stamp) ||
        !OGMilitaryWait::Review(Store,Host,Owner,War,Holding,Order,At,Stamp.DatabaseEpoch,Current,State,Created,Sequence,Wait,Error) ||
        !Current.bCanAsk || Current.Witness!=Witness || Current.OperationId!=Operation)
    { if (Error.IsEmpty()) Error=TEXT("The waiting order changed. Review it again before asking."); return false; }
    // Re-enter only the original Director subject. The actual command,
    // cost or outcome is still evaluated by the ordinary due resolver.
    Put(State,OGMilitaryWait::RequestKey,CommandReceipt); Put(State,TEXT("owner_wait_source_id"),Wait);
    State->SetStringField(OGMilitaryWait::WitnessKey,Witness); State->SetStringField(TEXT("timer_kind"),OGMilitaryWait::OwnerTimer);
    PutTick(State,TEXT("sequence"),Sequence+1); PutTick(State,TEXT("next_due_tick"),At);
    return Write(Store,Operation,TEXT("military_operation"),State,Created,At,Error);
}
