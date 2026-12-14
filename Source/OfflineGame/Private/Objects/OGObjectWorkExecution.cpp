#include "OGObjectWorkInternal.h"

#include "Objects/OGObjectOfferDefinition.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "Runtime/OGReportService.h"
#include "World/OGProjectService.h"
#include "World/OGPhysicalItemStack.h"
#include "World/OGSovereigntyService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGGatheringDispatch.h"
#include "World/OGWorldTimeService.h"
#include "../World/OGMilitaryLogisticsInternal.h"
#include "Misc/ScopeExit.h"

namespace
{
using namespace OGObjectWork;
const FName StartedType(TEXT("object_work.started"));

const UOGObjectActionDefinition* Definition(const FOGContentId& Id,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* D=Library?Cast<UOGObjectActionDefinition>(Library->Resolve(TEXT("object_action"),Id)):nullptr;
    if (!D || !D->ValidateDefinition(Error)) { if (Error.IsEmpty()) Error=TEXT("The actual object operation definition is unavailable."); return nullptr; }
    return D;
}
bool ResolveWork(IOGWorldStore& Store,const FOGEntityId& ProjectId,int64 Tick,
    FOGProjectRecord& Project,TSharedPtr<FJsonObject>& Root,TSharedPtr<FJsonObject>& Work,
    const UOGObjectActionDefinition*& D,FOGObjectActionContext& C,FString& Error)
{
    if (!Read(Store,ProjectId,Tick,Project,Root,Work,Error)) return false;
    D=Definition(FOGContentId(Work->GetStringField(TEXT("action_id"))),Error);
    if (!D || D->Work.DurationTicks<=0 || D->Fingerprint()!=Work->GetStringField(TEXT("definition_fingerprint")))
    { if (Error.IsEmpty()) Error=TEXT("Issued object work requires its exact retained authored recipe; a content change requires an explicit migration."); return false; }
    const TSharedPtr<FJsonObject>* Saved=nullptr;
    if (!Work->TryGetObjectField(TEXT("context"),Saved) || !Saved || !Saved->IsValid()) return false;
    C=Context(*Saved); C.ExecutionProjectId=ProjectId;
    return C.RulerId==Project.OwnerEntityId;
}
bool Save(IOGWorldStore& Store,FOGProjectRecord& P,const TSharedPtr<FJsonObject>& Root,
    const TSharedPtr<FJsonObject>& Work,int64 Tick,int64 Due,FString& Error)
{
    int64 Attempt=0;
    if (!Exact(Work,TEXT("attempt_ordinal_exact"),Attempt,Error) || Attempt==MAX_int64) return false;
    PutExact(Work,TEXT("attempt_ordinal_exact"),Attempt+1);
    PutExact(Work,TEXT("next_due_world_tick_exact"),Terminal(P)?MAX_int64:Due);
    PutExact(Work,TEXT("updated_world_tick_exact"),Tick);
    Root->SetObjectField(TEXT("object_action_execution"),Work); P.PayloadJson=Json(Root);
    return Store.UpsertProject(P,P.StartWorldTick,Error);
}
bool Elapsed(IOGWorldStore& Store,const FOGEntityId& Location,int64 Start,int64 End,bool Local,int64& Out,FString& Error)
{
    if (End<Start) { Error=TEXT("Object work cannot reverse its canonical elapsed time."); return false; }
    if (!Local) { Out=End-Start; return true; }
    FOGEntityId Reality,Domain;
    if (!FOGRealityGraphService(Store).ResolveLocationRealityTime(Location,Start,Reality,Domain,Error)) return false;
    FOGLocalTimeProjection Before,After; FOGWorldTimeService Time(Store);
    if (!Time.ProjectCanonicalTick(Domain,Start,Before,Error) || !Time.ProjectCanonicalTick(Domain,End,After,Error)) return false;
    if (After.LocalTick<Before.LocalTick) { Error=TEXT("The work site's local chronology reversed."); return false; }
    Out=After.LocalTick-Before.LocalTick; return true;
}
bool Progress(IOGWorldStore& Store,const UOGObjectActionDefinition& D,const FOGProjectRecord& P,
    const TSharedPtr<FJsonObject>& W,int64 Tick,int64& Remaining,FString& Error)
{
    int64 Last=0;
    if (!Exact(W,TEXT("remaining_ticks_exact"),Remaining,Error) || !Exact(W,TEXT("last_progress_tick_exact"),Last,Error)) return false;
    if (W->GetStringField(TEXT("phase_state"))==TEXT("working"))
    { int64 Delta=0; if (!Elapsed(Store,P.LocationId,Last,Tick,D.Work.bLocalDuration,Delta,Error)) return false; Remaining-=FMath::Min(Remaining,Delta); }
    return true;
}
bool Next(IOGWorldStore& Store,const UOGObjectActionDefinition& D,const FOGProjectRecord& P,
    const TSharedPtr<FJsonObject>& W,int64 Tick,int64 Remaining,bool Working,int64& Due,FString& Error)
{
    Due=MAX_int64;
    if (Working && !OGMilitaryLogistics::Deadline(Store,P.LocationId,Tick,Remaining,D.Work.bLocalDuration,Due,Error)) return false;
    const int64 Review=Working?D.Work.ReviewIntervalTicks:D.Work.RetryTicks;
    if (Review>0)
    { int64 Retry=0; if (!OGMilitaryLogistics::Deadline(Store,P.LocationId,Tick,Review,D.Work.bLocalDuration,Retry,Error)) return false; Due=FMath::Min(Due,Retry); }
    if (D.Work.DeadlineTicks>0)
    {
        int64 Deadline=0;
        if (!OGMilitaryLogistics::Deadline(Store,P.LocationId,P.StartWorldTick,D.Work.DeadlineTicks,D.Work.bLocalDuration,Deadline,Error)) return false;
        if (Deadline>Tick) Due=FMath::Min(Due,Deadline);
    }
    return true;
}
FOGObjectActionContext ForAction(const FOGObjectActionContext& C,const UOGObjectActionDefinition& D)
{
    auto R=C;
    if (!D.UsesCounterparty()) R.CounterpartyId={};
    if (D.RestoreHealthBps==0) R.HealthRecipientId={};
    if (D.Practice.Gain==0) R.PracticingManifestationId={};
    if (!D.RequiredCrafterSkillId.IsValid() && D.Work.DurationTicks==0 && !R.ExecutionProjectId.IsValid()) R.CraftingManifestationId={};
    return R;
}
bool ReleaseAssignments(IOGWorldStore& Store,const FOGEntityId& Project,int64 Tick,FString& Error)
{
    TArray<FOGProjectAssignmentRecord> Rows;
    if (!Store.ListProjectAssignments(Project,Rows,Error)) return false;
    for (auto& Row:Rows)
    {
        TSharedPtr<FJsonObject> State;
        if (!Parse(Row.StateJson,State,Error)) return false;
        State->SetBoolField(TEXT("assigned"),false); PutExact(State,TEXT("released_world_tick_exact"),Tick);
        Row.StateJson=Json(State); if (!Store.UpsertProjectAssignment(Row,Error)) return false;
    }
    return true;
}
bool PropertyRecipientPresent(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGEntityId& Location,
    int64 Tick,bool& Present,FString& Error)
{
    Present=false; bool Found=false; FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Owner,Found,Presence,Error)) return false;
    if (Found && Presence.UpdatedWorldTick<=Tick && Presence.LocationId==Location) { Present=true; return true; }
    FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Owner,Found,Kind,State,Revision,Error)) return false;
    if (!Found || Kind!=TEXT("ruler")) return true;
    TArray<FOGWorldIndividualView> Representatives;
    if (!FOGCharacterWorldStateService(Store).ListContractIndividuals(Owner,Tick,Representatives,Error)) return false;
    for (const auto& Body:Representatives) if (Body.bAvailable && Body.LocationId==Location) { Present=true; break; }
    return true;
}
bool SettleEscrow(IOGWorldStore& Store,const FOGProjectRecord& Project,const TSharedPtr<FJsonObject>& W,
    EOGObjectEscrowDisposition Disposition,const FOGEntityId& Receipt,int64 Tick,bool& Irreversible,FString& Error,
    const TSharedPtr<FJsonObject>& Proof={})
{
    Irreversible=false;
    if (Disposition==EOGObjectEscrowDisposition::Retain) return true;
    TArray<TSharedPtr<FJsonValue>> Released,Held,WalletChanges;
    const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
    if (!W->TryGetArrayField(TEXT("escrow_items"),Items)) return false;
    for (const auto& Value:*Items)
    {
        const auto Row=Value->AsObject(); if (!Row) return false;
        bool Found=false; FOGItemInstanceRecord Item;
        if (!Store.TryReadItemInstance(Id(Row,TEXT("item_id")),Found,Item,Error) || !Found) return false;
        if (Item.OwnerEntityId!=Id(Row,TEXT("escrow_id"))) continue; // An actual completion already consumed or transferred this unit.
        const FOGEntityId Recipient=Disposition==EOGObjectEscrowDisposition::Return?Id(Row,TEXT("owner_id")):FOGEntityId();
        if (Recipient.IsValid())
        {
            bool Present=false;
            if (!PropertyRecipientPresent(Store,Recipient,Project.LocationId,Tick,Present,Error)) return false;
            if (!Present) { Held.Add(MakeShared<FJsonValueString>(Item.ItemId.ToString())); continue; }
        }
        TArray<FOGEntityId> Received;
        if (!FOGPhysicalItemStack::Take(Store,Item,Recipient,1,Receipt,Tick,Received,Error,TEXT("last_work_escrow_release"),Project.ProjectId)) return false;
        Irreversible|=!Recipient.IsValid();
        Released.Add(MakeShared<FJsonValueString>(Item.ItemId.ToString()));
    }
    const TArray<TSharedPtr<FJsonValue>>* Wallets=nullptr;
    if (!W->TryGetArrayField(TEXT("escrow_wallets"),Wallets)) return false;
    for (const auto& Value:*Wallets)
    {
        const auto Row=Value->AsObject(); if (!Row) return false;
        const FOGContentId Resource(Row->GetStringField(TEXT("resource_id")));
        const auto EscrowId=Id(Row,TEXT("escrow_id")); bool Found=false; int64 Amount=0;
        if (!Store.TryReadResourceBalance(EscrowId,Resource,Found,Amount,Error,Tick)) return false;
        if (Amount==0) continue;
        if (Disposition==EOGObjectEscrowDisposition::Return)
        {
            int64 Balance=0; const auto Owner=Id(Row,TEXT("owner_id"));
            if (!Store.TryReadResourceBalance(Owner,Resource,Found,Balance,Error,Tick)) return false;
            if (Amount>MAX_int64-Balance || !Store.SetResourceBalance(Owner,Resource,Balance+Amount,Error,Tick)) return false;
        }
        else Irreversible=true;
        if (!Store.SetResourceBalance(EscrowId,Resource,0,Error,Tick)) return false;
        auto Change=MakeShared<FJsonObject>(); Put(Change,TEXT("owner_id"),Id(Row,TEXT("owner_id")));
        Change->SetStringField(TEXT("resource_id"),Resource.ToString()); PutExact(Change,TEXT("amount_exact"),Amount);
        Change->SetStringField(TEXT("disposition"),Disposition==EOGObjectEscrowDisposition::Return?TEXT("returned"):TEXT("forfeited"));
        WalletChanges.Add(MakeShared<FJsonValueObject>(Change));
    }
    if (Proof)
    {
        Proof->SetArrayField(TEXT("released_item_ids"),Released); Proof->SetArrayField(TEXT("awaiting_collection_item_ids"),Held);
        Proof->SetArrayField(TEXT("escrow_wallet_dispositions"),WalletChanges);
    }
    return true;
}
bool Emit(IOGWorldStore& Store,FName Type,const FOGProjectRecord& Project,const FOGEntityId& Receipt,
    int64 Tick,const TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    FOGWorldEvent Event; Event.EventId=Receipt; Event.EventType=Type; Event.WorldTick=Tick;
    Event.PrimaryEntity=Project.OwnerEntityId; Event.RelatedEntities={Project.ProjectId,Project.LocationId};
    const auto Actor=Id(Payload,TEXT("assignee_id")); if (Actor.IsValid()) Event.RelatedEntities.AddUnique(Actor);
    const auto Source=Id(Payload,TEXT("source_event_id")); if (Source.IsValid()) Event.RelatedEntities.AddUnique(Source);
    for (const auto* Field:{TEXT("created_item_ids"),TEXT("released_item_ids"),TEXT("awaiting_collection_item_ids"),TEXT("collected_item_ids")})
    {
        const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
        if (!Payload->TryGetArrayField(Field,Items)) continue;
        for (const auto& Value:*Items)
        { FGuid Guid; if (FGuid::Parse(Value->AsString(),Guid) && Guid.IsValid()) Event.RelatedEntities.AddUnique(FOGEntityId(Guid)); }
    }
    Event.bChronicleEligible=true; Event.PayloadJson=Json(Payload);
    return Store.AppendWorldEvent(Event,Error);
}
struct FWorkChoice
{
    const UOGObjectActionDefinition* Action=nullptr;
    FOGObjectActionPreview Preview;
    FOGObjectActionContext Context;
    FName Status=TEXT("completed");
    FName OutcomeId;
    EOGObjectEscrowDisposition Disposition=EOGObjectEscrowDisposition::Retain;
    bool Ready=false;
    bool Available=false;
    bool Deadline=false;
    int64 Remaining=0;
    FString Reason;
};
bool Choose(IOGWorldStore& Store,const UOGObjectActionDefinition& D,const FOGProjectRecord& P,
    const TSharedPtr<FJsonObject>& W,const FOGObjectActionContext& C,int64 Tick,FWorkChoice& Out,FString& Error)
{
    if (!Progress(Store,D,P,W,Tick,Out.Remaining,Error)) return false;
    Out.Context=C;
    FOGObjectActionPreview Recipe;
    if (!FOGObjectActionService(Store).Preview(D,C,Tick,Recipe,Error)) return false;
    auto Conditions=Rules(C,P.LocationId,Tick,W);
    Conditions.Facts->SetStringField(TEXT("remaining_work_ticks_exact"),LexToString(Out.Remaining));
    Conditions.Facts->SetBoolField(TEXT("recipe_available"),Recipe.bCanApply);
    bool Continue=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,D.Work.ContinuationRequirementsJson,Conditions,Continue,Error)) return false;
    Out.Available=Continue && Recipe.bCanApply;
    if (!Out.Available) Out.Reason=Continue?FString::Join(Recipe.MissingRequirements,TEXT("\n")):TEXT("The authored continuation requirements are no longer satisfied.");
    if (D.Work.DeadlineTicks>0)
    {
        int64 Due=0;
        if (!OGMilitaryLogistics::Deadline(Store,P.LocationId,P.StartWorldTick,D.Work.DeadlineTicks,D.Work.bLocalDuration,Due,Error)) return false;
        Out.Deadline=Tick>=Due;
    }
    Conditions.Facts->SetBoolField(TEXT("deadline_elapsed"),Out.Deadline);
    Conditions.Facts->SetBoolField(TEXT("continuation_available"),Continue);
    if (Out.Deadline)
    {
        Out.Ready=true; Out.Status=TEXT("failed"); Out.OutcomeId=TEXT("deadline"); Out.Disposition=D.Work.CancelledEscrow;
        if (D.Work.DeadlineActionId.IsValid()) Out.Action=Definition(D.Work.DeadlineActionId,Error);
        if (D.Work.DeadlineActionId.IsValid() && !Out.Action) return false;
        Out.Reason=TEXT("The actual production deadline elapsed.");
    }
    else if (Out.Remaining==0)
    {
        if (D.Work.Outcomes.IsEmpty())
        {
            if (Out.Available) { Out.Ready=true; Out.Action=&D; Out.OutcomeId=TEXT("completed"); }
        }
        else for (const auto& Outcome:D.Work.Outcomes)
        {
            bool Eligible=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,Outcome.RequirementsJson,Conditions,Eligible,Error)) return false;
            if (!Eligible) continue;
            Out.Ready=true; Out.Status=Outcome.Status; Out.OutcomeId=Outcome.OutcomeId; Out.Disposition=Outcome.UnusedEscrow;
            if (Outcome.bExecuteAction) Out.Action=Outcome.ResolutionActionId.IsValid()?Definition(Outcome.ResolutionActionId,Error):&D;
            if (Outcome.bExecuteAction && !Out.Action) return false;
            break;
        }
    }
    if (!Out.Ready && !Out.Available && !D.Work.bWaitWhenUnavailable)
    { Out.Ready=true; Out.Status=TEXT("failed"); Out.OutcomeId=TEXT("interrupted"); Out.Disposition=D.Work.CancelledEscrow; }
    if (Out.Ready && Out.Action)
    {
        if (Out.Action!=&D && Out.Action->Work.DurationTicks>0)
        { Error=TEXT("The selected outcome cannot bypass another recipe's actual production duration."); return false; }
        Out.Context=ForAction(C,*Out.Action);
        if (!FOGObjectActionService(Store).Preview(*Out.Action,Out.Context,Tick,Out.Preview,Error)) return false;
        if (!Out.Preview.bCanApply)
        {
            Out.Reason=FString::Join(Out.Preview.MissingRequirements,TEXT("\n"));
            if (!Out.Deadline && D.Work.bWaitWhenUnavailable) Out.Ready=false;
            else { Out.Action=nullptr; Out.Status=TEXT("failed"); Out.Disposition=D.Work.CancelledEscrow; }
            Out.Available=false;
        }
    }
    return true;
}
TSharedPtr<FJsonObject> SourceProjection(const UOGObjectActionDefinition& D,const FOGObjectActionContext& C,
    const FOGEntityId& Location,int64 Tick)
{
    auto P=ContextJson(C); auto Rule=Rules(C,Location,Tick);
    P->SetStringField(TEXT("action_id"),D.DefinitionId.ToString()); P->SetStringField(TEXT("definition_fingerprint"),D.Fingerprint());
    Put(P,TEXT("project_id"),C.ExecutionProjectId); Put(P,TEXT("actor_id"),Rule.ActorId); Put(P,TEXT("subject_id"),Rule.SubjectId);
    Put(P,TEXT("target_id"),Rule.TargetId); Put(P,TEXT("location_id"),Location); return P;
}
}

struct FOGWorkReservationReader final
{
    static bool Candidates(const IOGWorldStore& Store,const FOGEntityId& Item,TArray<FOGEntityId>& Out,FString& Error)
    { return Store.ListWorkReservationCandidates(Item,Out,Error); }
};

bool FOGObjectActionService::ReadWorkReservation(const IOGWorldStore& Store,const FOGEntityId& Item,
    const FOGEntityId& ExcludedProject,bool& Reserved,FString& Error)
{
    Reserved=false; if (!Item.IsValid()) return true;
    TArray<FOGEntityId> Projects;
    if (!FOGWorkReservationReader::Candidates(Store,Item,Projects,Error)) return false;
    for (const auto& Id:Projects)
    {
        if (Id==ExcludedProject) continue;
        bool Found=false; FOGProjectRecord P;
        if (!Store.TryReadProject(Id,Found,P,Error)) return false;
        if (!Found || P.Status!=EOGProjectStatus::Active) continue;
        TSharedPtr<FJsonObject> Root; if (!Parse(P.PayloadJson,Root,Error)) return false;
        const TSharedPtr<FJsonObject>* Work=nullptr;
        if (!Root->TryGetObjectField(TEXT("object_action_execution"),Work)) continue;
        const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
        if (!(*Work)->TryGetArrayField(TEXT("retained_item_ids"),Items)) return false;
        for (const auto& Value:*Items) if (Value->AsString()==Item.ToString()) { Reserved=true; return true; }
    }
    return true;
}

bool FOGObjectActionService::Execute(const UOGObjectActionDefinition& D,const FOGObjectActionPreview& Reviewed,
    const FOGEntityId& Request,int64 Tick,const FOGWorldStrategicEffectExecutor& Effects,FOGCanonicalClockRuntime* Clock,
    bool& Already,TArray<FOGEntityId>& Created,FOGEntityId& OutProject,FString& Error)
{
    Already=false; Created.Reset(); OutProject={};
    if (Reviewed.Context.ExecutionProjectId.IsValid()) { Error=TEXT("An ordinary object command cannot select an execution escrow."); return false; }
    if (D.Work.DurationTicks>0)
    {
        bool Found=false; FOGWorldEvent Existing;
        if (!Store.TryReadWorldEvent(Request,Found,Existing,Error)) return false;
        if (!BeginWork(D,Reviewed,Request,Tick,Effects,Clock,OutProject,Error)) return false;
        Already=Found; return true;
    }
    return ApplyImpl(D,Reviewed,Request,Tick,Already,Created,Error,Store.IsWriteTransactionActive(),Effects,Clock);
}

bool FOGObjectActionService::BeginWork(const UOGObjectActionDefinition& D,const FOGObjectActionPreview& Reviewed,
    const FOGEntityId& Request,int64 Tick,const FOGWorldStrategicEffectExecutor& Effects,FOGCanonicalClockRuntime* Clock,
    FOGEntityId& OutProject,FString& Error)
{
    OutProject={}; Error.Reset();
    if (!Clock || !Clock->IsResolvingGameplayAction() || Clock->GetGameplayObservationTick()!=Tick ||
        !Store.IsWriteTransactionActive() || D.Work.DurationTicks<=0 || !Request.IsValid() ||
        Reviewed.Context.ExecutionProjectId.IsValid() || !D.ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("Commissioning requires the actual recipe, reviewed inputs and canonical gameplay transaction."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    bool Found=false; FOGWorldEvent Previous;
    if (!Store.TryReadWorldEvent(Request,Found,Previous,Error)) return false;
    if (Found)
    {
        TSharedPtr<FJsonObject> P;
        if (Previous.EventType!=StartedType || Previous.PrimaryEntity!=Reviewed.Context.RulerId || Previous.WorldTick>Tick ||
            !Parse(Previous.PayloadJson,P,Error) || P->GetStringField(TEXT("action_id"))!=D.DefinitionId.ToString() ||
            P->GetStringField(TEXT("confirmation_token"))!=Reviewed.ConfirmationToken)
        { Error=TEXT("Commission request identity belongs to a different actual operation."); return false; }
        OutProject=Id(P,TEXT("project_id"));
        if (!Store.CommitTransaction(Error)) return false; Committed=true; return true;
    }
    FOGObjectActionPreview Fresh;
    if (!Preview(D,Reviewed.Context,Tick,Fresh,Error) || !Fresh.bCanApply || Fresh.ConfirmationToken!=Reviewed.ConfirmationToken)
    { if (Error.IsEmpty()) Error=TEXT("The actual commission, inventory or local terms changed after review."); return false; }
    auto C=Reviewed.Context; const auto Worker=C.CraftingManifestationId.IsValid()?C.CraftingManifestationId:C.RulerId;
    FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Worker,Found,Presence,Error) || !Found || Presence.UpdatedWorldTick>Tick) return false;
    const auto Location=D.RequiredCraftFacilityLocationId.IsValid()?D.RequiredCraftFacilityLocationId:Presence.LocationId;
    if (Presence.LocationId!=Location) { Error=TEXT("The actual craftsperson is not at the production site."); return false; }
    TSet<FOGEntityId> Busy; bool OtherProject=false;
    if (!FOGGatheringDispatch::ReadAssignedParticipants(Store,Busy,Error) ||
        !FOGProjectService::IsAssigneeCommitted(Store,Worker,Tick,MAX_int64,{},OtherProject,Error)) return false;
    if (Busy.Contains(Worker) || OtherProject) { Error=TEXT("This craftsperson is already committed to another actual assignment."); return false; }
    if (D.Work.StartActionId.IsValid())
    {
        const auto* Start=Definition(D.Work.StartActionId,Error); if (!Start) return false;
        if (Start->Work.DurationTicks>0) { Error=TEXT("The upfront work operation must be authored as instantaneous."); return false; }
        FOGObjectActionPreview Quote; bool Applied=false; TArray<FOGEntityId> Items;
        if (!Preview(*Start,ForAction(C,*Start),Tick,Quote,Error) || !Quote.bCanApply ||
            !ApplyImpl(*Start,Quote,Stable(Request.ToString()+TEXT(":upfront")),Tick,Applied,Items,Error,true,Effects,Clock)) return false;
        if (!Preview(D,C,Tick,Fresh,Error) || !Fresh.bCanApply) return false;
    }
    int64 Due=0;
    if (!OGMilitaryLogistics::Deadline(Store,Location,Tick,D.Work.DurationTicks,D.Work.bLocalDuration,Due,Error) || Due<=Tick) return false;
    auto Work=MakeShared<FJsonObject>(); auto Root=MakeShared<FJsonObject>();
    Put(Work,TEXT("owner_id"),C.RulerId); Put(Work,TEXT("assignee_id"),Worker); Put(Work,TEXT("start_receipt_id"),Request);
    Work->SetStringField(TEXT("action_id"),D.DefinitionId.ToString()); Work->SetStringField(TEXT("definition_fingerprint"),D.Fingerprint());
    Work->SetObjectField(TEXT("context"),ContextJson(C)); Work->SetStringField(TEXT("phase_state"),TEXT("working"));
    Work->SetBoolField(TEXT("counterparty_performs_work"),D.bCounterpartyPerformsWork);
    PutExact(Work,TEXT("attempt_ordinal_exact"),0); PutExact(Work,TEXT("remaining_ticks_exact"),D.Work.DurationTicks);
    PutExact(Work,TEXT("last_progress_tick_exact"),Tick); PutExact(Work,TEXT("next_due_world_tick_exact"),Due);
    PutExact(Work,TEXT("updated_world_tick_exact"),Tick); Root->SetObjectField(TEXT("object_action_execution"),Work);
    Work->SetArrayField(TEXT("retained_item_ids"),{}); Work->SetArrayField(TEXT("escrow_items"),{}); Work->SetArrayField(TEXT("escrow_wallets"),{});
    FOGEntityId ProjectId;
    if (!FOGProjectService(Store).StartProject(C.RulerId,Location,D.DefinitionId,{},Tick,Due,Json(Root),ProjectId,Error)) return false;
    FOGProjectRecord Project;
    if (!Store.TryReadProject(ProjectId,Found,Project,Error) || !Found) return false;
    for (const auto Party:{EOGObjectActionParty::Ruler,EOGObjectActionParty::Counterparty})
    {
        const auto EscrowId=Stable(ProjectId.ToString()+(Party==EOGObjectActionParty::Ruler?TEXT(":ruler_escrow"):TEXT(":counterparty_escrow")));
        auto EscrowState=MakeShared<FJsonObject>(); Put(EscrowState,TEXT("project_id"),ProjectId); Put(EscrowState,TEXT("owner_id"),C.RulerId);
        Put(EscrowState,TEXT("legal_owner_id"),Party==EOGObjectActionParty::Ruler?C.RulerId:C.CounterpartyId);
        if (!Store.UpsertEntity(EscrowId,TEXT("object_work_escrow"),Tick,Json(EscrowState),Error)) return false;
        Put(Work,Party==EOGObjectActionParty::Ruler?TEXT("ruler_escrow_id"):TEXT("counterparty_escrow_id"),EscrowId);
    }
    TArray<TSharedPtr<FJsonValue>> EscrowItems,EscrowWallets,Retained;
    TSet<FOGEntityId> RetainedIds;
    for (const auto& Input:Fresh.Inputs)
    {
        if (Input.Disposition==EOGObjectInputDisposition::Retain) { RetainedIds.Add(Input.Item.ItemId); continue; }
        const auto Party=Input.Item.OwnerEntityId==C.CounterpartyId?EOGObjectActionParty::Counterparty:EOGObjectActionParty::Ruler;
        const auto EscrowId=Escrow(Work,Party); TArray<FOGEntityId> Received;
        if (!FOGPhysicalItemStack::Take(Store,Input.Item,EscrowId,Input.UnitCount,Request,Tick,Received,Error,TEXT("last_work_escrow_reservation"))) return false;
        if (D.Kind==EOGObjectActionKind::Use && Input.Item.ItemId==C.SelectedItemId && !Received.IsEmpty()) C.SelectedItemId=Received[0];
        for (const auto& Item:Received)
        { auto Row=MakeShared<FJsonObject>(); Put(Row,TEXT("item_id"),Item); Put(Row,TEXT("escrow_id"),EscrowId); Put(Row,TEXT("owner_id"),Input.Item.OwnerEntityId); EscrowItems.Add(MakeShared<FJsonValueObject>(Row)); }
    }
    if (Fresh.bRepairsSubject || Fresh.bEnhancesSubject) RetainedIds.Add(Fresh.SubjectBefore.ItemId);
    for (const auto& Item:RetainedIds) Retained.Add(MakeShared<FJsonValueString>(Item.ToString()));
    for (const auto& Change:D.Resources)
    {
        if (Change.Amount>=0) continue;
        const auto Owner=Change.Account==EOGObjectActionParty::Ruler?C.RulerId:C.CounterpartyId;
        const auto EscrowId=Escrow(Work,Change.Account); int64 Balance=0;
        if (!Store.TryReadResourceBalance(Owner,Change.ResourceId,Found,Balance,Error,Tick) || Balance < -Change.Amount ||
            !Store.SetResourceBalance(Owner,Change.ResourceId,Balance+Change.Amount,Error,Tick) ||
            !Store.SetResourceBalance(EscrowId,Change.ResourceId,-Change.Amount,Error,Tick)) return false;
        auto Row=MakeShared<FJsonObject>(); Put(Row,TEXT("owner_id"),Owner); Put(Row,TEXT("escrow_id"),EscrowId);
        Row->SetStringField(TEXT("resource_id"),Change.ResourceId.ToString()); PutExact(Row,TEXT("amount_exact"),-Change.Amount);
        EscrowWallets.Add(MakeShared<FJsonValueObject>(Row));
    }
    Work->SetArrayField(TEXT("escrow_items"),EscrowItems); Work->SetArrayField(TEXT("escrow_wallets"),EscrowWallets);
    Work->SetObjectField(TEXT("context"),ContextJson(C));
    Work->SetArrayField(TEXT("retained_item_ids"),Retained); Put(Work,TEXT("offer_id"),Fresh.OfferId);
    FOGProjectAssignmentRecord Assignment; Assignment.ProjectId=ProjectId; Assignment.AssigneeEntityId=Worker;
    Assignment.RoleId=FOGContentId(TEXT("object:craftsperson")); Assignment.StateJson=TEXT("{\"assigned\":true}");
    if (!Store.UpsertProjectAssignment(Assignment,Error)) return false;
    auto Receipt=ContextJson(C); Put(Receipt,TEXT("project_id"),ProjectId); Put(Receipt,TEXT("assignee_id"),Worker);
    Receipt->SetStringField(TEXT("action_id"),D.DefinitionId.ToString()); Receipt->SetStringField(TEXT("definition_fingerprint"),D.Fingerprint());
    Receipt->SetStringField(TEXT("confirmation_token"),Reviewed.ConfirmationToken);
    Receipt->SetArrayField(TEXT("escrow_items"),EscrowItems); Receipt->SetArrayField(TEXT("escrow_wallets"),EscrowWallets);
    Receipt->SetArrayField(TEXT("retained_item_ids"),Retained);
    if (Fresh.OfferId.IsValid())
    {
        TSharedPtr<FJsonObject> Offer;
        if (!Parse(Fresh.OfferStateJson,Offer,Error)) return false;
        FString Publication; Offer->TryGetStringField(TEXT("publication_event_id"),Publication);
        Put(Receipt,TEXT("offer_id"),Fresh.OfferId); Receipt->SetStringField(TEXT("offer_publication_event_id"),Publication);
        PutExact(Receipt,TEXT("offer_uses_before_exact"),Fresh.OfferRemaining);
        PutExact(Receipt,TEXT("offer_uses_after_exact"),Fresh.OfferRemaining<0?-1:Fresh.OfferRemaining-1);
        Offer->SetStringField(TEXT("remaining_uses_exact"),LexToString(Fresh.OfferRemaining<0?-1:Fresh.OfferRemaining-1));
        Offer->SetStringField(TEXT("availability_tick_exact"),LexToString(Tick));
        Offer->SetStringField(TEXT("availability_receipt_version"),TEXT("v1")); Put(Offer,TEXT("availability_event_id"),Request);
        if (!Store.UpsertEntity(Fresh.OfferId,TEXT("object_action_offer"),Tick,Json(Offer),Error)) return false;
    }
    FOGWorldEvent Event; Event.EventId=Request; Event.EventType=StartedType; Event.WorldTick=Tick;
    Event.PrimaryEntity=C.RulerId; Event.RelatedEntities={ProjectId,Worker,Location}; Event.bChronicleEligible=true;
    if (Fresh.OfferId.IsValid()) Event.RelatedEntities.AddUnique(Fresh.OfferId);
    for (const auto& Input:Fresh.Inputs) Event.RelatedEntities.AddUnique(Input.Item.ItemId);
    for (const auto& Row:EscrowItems) Event.RelatedEntities.AddUnique(Id(Row->AsObject(),TEXT("item_id")));
    if (C.SourceEventId.IsValid()) Event.RelatedEntities.AddUnique(C.SourceEventId);
    Event.PayloadJson=Json(Receipt);
    if (!PutOrigin(Store,C,Tick,Receipt,Error)) return false;
    Event.PayloadJson=Json(Receipt);
    if (!Store.AppendWorldEvent(Event,Error) || !Next(Store,D,Project,Work,Tick,D.Work.DurationTicks,true,Due,Error) ||
        !Save(Store,Project,Root,Work,Tick,Due,Error) || !Store.CommitTransaction(Error)) return false;
    Committed=true; OutProject=ProjectId; return true;
}

bool FOGObjectActionService::DescribeWorkConsequences(const FOGEntityId& ProjectId,int64 Tick,
    TSharedPtr<FJsonObject>& Out,FString& Error) const
{
    Out=MakeShared<FJsonObject>(); Out->SetArrayField(TEXT("consequence_scopes"),{});
    FOGProjectRecord P; TSharedPtr<FJsonObject> Root,W; const UOGObjectActionDefinition* D=nullptr; FOGObjectActionContext C;
    if (!ResolveWork(Store,ProjectId,Tick,P,Root,W,D,C,Error)) return false;
    if (Terminal(P)) return true;
    FWorkChoice Choice;
    if (!Choose(Store,*D,P,W,C,Tick,Choice,Error)) return false;
    if (!Choice.Ready) return true;
    const auto* Actual=Choice.Action?Choice.Action:D;
    const bool Consumption=Choice.Action && (Actual->Inputs.ContainsByPredicate([](const auto& Row){return Row.Disposition==EOGObjectInputDisposition::Consume;}) ||
        Actual->Resources.ContainsByPredicate([](const auto& Row){return Row.Amount<0;}));
    const bool Forfeit=Choice.Disposition==EOGObjectEscrowDisposition::Forfeit;
    TArray<TSharedPtr<FJsonValue>> Scopes;
    if (Consumption || Forfeit)
    {
        if (D->RequestedIrreversibleLossBps<=0)
        { Error=TEXT("Autonomous material consumption requires the issued recipe's authored sovereign consequence envelope."); return false; }
        TSet<FOGEntityId> Owners={P.OwnerEntityId};
        if (C.CounterpartyId.IsValid()) Owners.Add(C.CounterpartyId);
        for (const auto& Owner:Owners)
        {
            auto Row=MakeShared<FJsonObject>(); Put(Row,TEXT("scope_id"),Owner);
            Row->SetNumberField(TEXT("requested_loss_bps"),D->RequestedIrreversibleLossBps);
            Row->SetNumberField(TEXT("maximum_loss_bps"),D->MaximumOfflineLossBps);
            Row->SetBoolField(TEXT("protected_collapse"),D->bProtectedCatastrophicOutcome); Row->SetBoolField(TEXT("causally_locked"),false);
            Scopes.Add(MakeShared<FJsonValueObject>(Row));
        }
    }
    if (Choice.Action)
    {
        auto Rule=Rules(Choice.Context,P.LocationId,Tick,W); auto Source=SourceProjection(*Actual,Choice.Context,P.LocationId,Tick);
        if (!PutOrigin(Store,Choice.Context,Tick,Source,Error) || !ResolveReceiptArrays(Actual->GameplayEffects,Rule,Source,Error) ||
            !FOGStrategicOutcomeScope::CollectEffectConsequences(Store,Actual->GameplayEffects,Rule,P.OwnerEntityId,Source,
                D->RequestedIrreversibleLossBps,D->MaximumOfflineLossBps,D->bProtectedCatastrophicOutcome,Scopes,Error)) return false;
    }
    else
    {
        auto Rule=Rules(C,P.LocationId,Tick,W);
        if (!FOGStrategicOutcomeScope::CollectEffectConsequences(Store,{},Rule,P.OwnerEntityId,SourceProjection(*D,C,P.LocationId,Tick),
            D->RequestedIrreversibleLossBps,D->MaximumOfflineLossBps,D->bProtectedCatastrophicOutcome,Scopes,Error)) return false;
    }
    Out->SetArrayField(TEXT("consequence_scopes"),Scopes); Out->SetStringField(TEXT("outcome_id"),Choice.OutcomeId.ToString());
    return true;
}

bool FOGObjectActionService::AdvanceWork(const FOGEntityId& ProjectId,int64 Tick,bool bOffline,
    const FOGWorldStrategicEffectExecutor& Effects,FOGCanonicalClockRuntime* Clock,
    int64& OutNextDue,FString& OutOutcomeJson,FString& Error)
{
    OutNextDue=MAX_int64; OutOutcomeJson=TEXT("{\"effects_applied\":false}"); Error.Reset();
    if (!Clock || !Clock->IsResolvingGameplayAction() || Clock->GetGameplayObservationTick()!=Tick || !Store.IsWriteTransactionActive())
    { Error=TEXT("Production progression belongs to the existing canonical gameplay clock."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    FOGProjectRecord P; TSharedPtr<FJsonObject> Root,W; const UOGObjectActionDefinition* D=nullptr; FOGObjectActionContext C;
    if (!ResolveWork(Store,ProjectId,Tick,P,Root,W,D,C,Error)) return false;
    if (Terminal(P)) { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    int64 Updated=0,Attempt=0;
    if (!Exact(W,TEXT("updated_world_tick_exact"),Updated,Error) || !Exact(W,TEXT("attempt_ordinal_exact"),Attempt,Error) || Tick<Updated) return false;
    FWorkChoice Choice;
    if (!Choose(Store,*D,P,W,C,Tick,Choice,Error)) return false;
    PutExact(W,TEXT("remaining_ticks_exact"),Choice.Remaining); PutExact(W,TEXT("last_progress_tick_exact"),Tick);
    P.ProgressBps=FOGProjectService::ObservedPendingProgress(0,D->Work.DurationTicks,D->Work.DurationTicks-Choice.Remaining,P.ProgressBps);
    const auto ReceiptId=Stable(ProjectId.ToString()+TEXT(":work:")+LexToString(Attempt)+TEXT(":")+LexToString(Tick));
    auto Receipt=MakeShared<FJsonObject>(); Put(Receipt,TEXT("project_id"),ProjectId); Put(Receipt,TEXT("assignee_id"),Id(W,TEXT("assignee_id")));
    Receipt->SetStringField(TEXT("action_id"),D->DefinitionId.ToString()); Receipt->SetBoolField(TEXT("offline"),bOffline);
    PutExact(Receipt,TEXT("remaining_work_ticks_exact"),Choice.Remaining); Receipt->SetStringField(TEXT("reason"),Choice.Reason);
    bool Applied=false; TArray<FOGEntityId> Created;
    if (Choice.Ready && Choice.Action)
    {
        const auto ActionReceipt=Stable(ReceiptId.ToString()+TEXT(":action")); bool Already=false; FString Unavailable;
        if (!ApplyImpl(*Choice.Action,Choice.Preview,ActionReceipt,Tick,Already,Created,Unavailable,true,Effects,Clock,true))
        {
            Choice.Reason=Unavailable; Choice.Available=false; Receipt->SetStringField(TEXT("reason"),Unavailable);
            if (!Choice.Deadline && D->Work.bWaitWhenUnavailable) Choice.Ready=false;
            else { Choice.Action=nullptr; Choice.Status=TEXT("failed"); Choice.Disposition=D->Work.CancelledEscrow; }
        }
        else { Applied=true; Put(Receipt,TEXT("object_action_receipt_id"),ActionReceipt); }
    }
    FName Type=TEXT("object_work.progressed");
    if (Choice.Ready)
    {
        bool Forfeited=false;
        if (!SettleEscrow(Store,P,W,Choice.Disposition,ReceiptId,Tick,Forfeited,Error,Receipt) || !ReleaseAssignments(Store,ProjectId,Tick,Error)) return false;
        Applied|=Forfeited; P.Status=Choice.Status==TEXT("failed")?EOGProjectStatus::Failed:EOGProjectStatus::Completed;
        if (P.Status==EOGProjectStatus::Completed) P.ProgressBps=10000;
        P.ResolveWorldTick=Tick; W->SetStringField(TEXT("phase_state"),Choice.Status.ToString());
        W->SetStringField(TEXT("outcome_id"),Choice.OutcomeId.ToString()); Type=TEXT("object_work.resolved");
        Receipt->SetStringField(TEXT("outcome_id"),Choice.OutcomeId.ToString()); Receipt->SetStringField(TEXT("status"),Choice.Status.ToString());
    }
    else
    {
        const bool Working=Choice.Available && Choice.Remaining>0;
        W->SetStringField(TEXT("phase_state"),Working?TEXT("working"):TEXT("interrupted"));
        W->SetStringField(TEXT("waiting_reason"),Choice.Reason);
        if (!Next(Store,*D,P,W,Tick,Choice.Remaining,Working,OutNextDue,Error)) return false;
        P.ResolveWorldTick=OutNextDue;
        if (!Working) Type=TEXT("object_work.interrupted");
        Receipt->SetStringField(TEXT("status"),Working?TEXT("working"):TEXT("interrupted"));
    }
    Receipt->SetBoolField(TEXT("effects_applied"),Applied); TArray<TSharedPtr<FJsonValue>> Items;
    for (const auto& Item:Created) Items.Add(MakeShared<FJsonValueString>(Item.ToString()));
    Receipt->SetArrayField(TEXT("created_item_ids"),Items); Put(W,TEXT("last_receipt_id"),ReceiptId);
    if (!Emit(Store,Type,P,ReceiptId,Tick,Receipt,Error) || !Save(Store,P,Root,W,Tick,OutNextDue,Error)) return false;
    if (Choice.Ready || Type==TEXT("object_work.interrupted"))
    {
        FOGEntityId Report;
        if (!FOGReportService(Store).CreateReport(P.OwnerEntityId,ReceiptId,TEXT("production"),Choice.Ready?1:0,Tick,Json(Receipt),Report,Error)) return false;
    }
    OutOutcomeJson=Json(Receipt);
    if (!Store.CommitTransaction(Error)) return false; Committed=true; return true;
}

bool FOGObjectActionService::RefreshWorkDeadline(const FOGEntityId& ProjectId,int64 Tick,FString& Error)
{
    FOGProjectRecord P; TSharedPtr<FJsonObject> Root,W; const UOGObjectActionDefinition* D=nullptr; FOGObjectActionContext C;
    if (!ResolveWork(Store,ProjectId,Tick,P,Root,W,D,C,Error)) return false;
    if (Terminal(P) || !D->Work.bLocalDuration) return true;
    int64 Last=0,Remaining=0,OldDue=0,Due=0;
    if (!Exact(W,TEXT("last_progress_tick_exact"),Last,Error) || !Exact(W,TEXT("remaining_ticks_exact"),Remaining,Error) ||
        !Exact(W,TEXT("next_due_world_tick_exact"),OldDue,Error)) return false;
    if (OldDue<=Tick) return true; // A meaningful receipt already scheduled immediate re-evaluation.
    if (!Next(Store,*D,P,W,Last,Remaining,W->GetStringField(TEXT("phase_state"))==TEXT("working"),Due,Error)) return false;
    if (Due==OldDue) return true;
    P.ResolveWorldTick=Due; PutExact(W,TEXT("next_due_world_tick_exact"),Due);
    Root->SetObjectField(TEXT("object_action_execution"),W); P.PayloadJson=Json(Root);
    return Store.UpsertProject(P,P.StartWorldTick,Error);
}

bool FOGObjectActionService::ReadOwnedWork(const FOGEntityId& ProjectId,const FOGEntityId& Ruler,
    int64 Tick,FOGOwnedObjectWorkView& Out,FString& Error)
{
    Out={}; FOGCanonicalReadStamp Before,After;
    if (!Ruler.IsValid() || !Store.TryGetCanonicalReadStamp(Before)) return false;
    FOGProjectRecord P; TSharedPtr<FJsonObject> Root,W;
    if (!Read(Store,ProjectId,Tick,P,Root,W,Error) || P.OwnerEntityId!=Ruler) return false;
    int64 Updated=0;
    if (!Exact(W,TEXT("updated_world_tick_exact"),Updated,Error) || Updated>Tick) return false;
    FOGOwnedObjectWorkView V;
    V.ProjectId=ProjectId; V.IssuanceId=Id(W,TEXT("start_receipt_id")); V.LocationId=P.LocationId;
    V.AssigneeId=Id(W,TEXT("assignee_id")); V.Status=P.Status;
    V.Phase=FName(*W->GetStringField(TEXT("phase_state")));
    V.ProgressBps=FMath::Clamp(P.ProgressBps,0,10000);
    FString DefinitionError;
    const auto* D=Definition(FOGContentId(W->GetStringField(TEXT("action_id"))),DefinitionError);
    V.bDefinitionAvailable=D && D->Work.DurationTicks>0 && D->Fingerprint()==W->GetStringField(TEXT("definition_fingerprint"));
    V.DisplayName=V.bDefinitionAvailable?D->DisplayName.ToString():TEXT("Production order");
    if (V.DisplayName.IsEmpty()) V.DisplayName=TEXT("Production order");
    if (V.bDefinitionAvailable)
    {
        V.bCommission=D->bCounterpartyPerformsWork; V.Cancellation=D->Work.CancelledEscrow;
        if (!Terminal(P))
        {
            int64 Remaining=0;
            if (Progress(Store,*D,P,W,Tick,Remaining,DefinitionError))
                V.ProgressBps=FOGProjectService::ObservedPendingProgress(0,D->Work.DurationTicks,
                    D->Work.DurationTicks-FMath::Clamp(Remaining,int64(0),D->Work.DurationTicks),V.ProgressBps);
        }
    }
    const auto OwnedEscrow=Escrow(W,EOGObjectActionParty::Ruler);
    const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Wallets=nullptr;
    if (!W->TryGetArrayField(TEXT("escrow_items"),Items) || !Items ||
        !W->TryGetArrayField(TEXT("escrow_wallets"),Wallets) || !Wallets) return false;
    FString Custody; TSet<FOGEntityId> SeenItems; TSet<FOGContentId> SeenResources;
    for (const auto& Value:*Items)
    {
        const auto Row=Value->AsObject(); if (!Row) return false;
        if (Id(Row,TEXT("owner_id"))!=Ruler) continue;
        const auto ItemId=Id(Row,TEXT("item_id"));
        if (!OwnedEscrow.IsValid() || Id(Row,TEXT("escrow_id"))!=OwnedEscrow || !ItemId.IsValid()) return false;
        if (SeenItems.Contains(ItemId)) continue;
        SeenItems.Add(ItemId); bool Found=false; FOGItemInstanceRecord Item;
        if (!Store.TryReadItemInstance(ItemId,Found,Item,Error)) return false;
        // A consumed/forfeited stack no longer held in escrow must not hide
        // the issued work order or imply that consumed inputs are collectible.
        if (Found&&Item.OwnerEntityId==OwnedEscrow) { ++V.HeldItemStacks; Custody+=ItemId.ToString()+TEXT(";"); }
    }
    for (const auto& Value:*Wallets)
    {
        const auto Row=Value->AsObject(); if (!Row) return false;
        if (Id(Row,TEXT("owner_id"))!=Ruler) continue;
        const FOGContentId Resource(Row->GetStringField(TEXT("resource_id")));
        if (!OwnedEscrow.IsValid() || Id(Row,TEXT("escrow_id"))!=OwnedEscrow || !Resource.IsValid()) return false;
        if (SeenResources.Contains(Resource)) continue;
        SeenResources.Add(Resource); bool Found=false; int64 Amount=0;
        if (!Store.TryReadResourceBalance(OwnedEscrow,Resource,Found,Amount,Error,Tick) || Amount<0) return false;
        if (Amount>0) V.HeldResources.Add(Resource,Amount);
        Custody+=Resource.ToString()+TEXT("=")+LexToString(Amount)+TEXT(";");
    }
    TArray<FOGItemInstanceRecord> Finished;
    if (!Store.ListItemInstancesByOwner(ProjectId,Finished,Error) ||
        !PropertyRecipientPresent(Store,Ruler,P.LocationId,Tick,V.bPresent,Error)) return false;
    TArray<FString> FinishedIds;
    for (const auto& Item:Finished)
        if (Item.OwnerEntityId==ProjectId) { ++V.FinishedItemStacks; FinishedIds.Add(Item.ItemId.ToString()); }
    FinishedIds.Sort(); Custody+=FString::Join(FinishedIds,TEXT(";"));
    V.bMayCancel=V.bDefinitionAvailable && !Terminal(P);
    V.bMayCollect=V.bDefinitionAvailable && Terminal(P) &&
        (V.bPresent || V.FinishedItemStacks==0) &&
        (!V.HeldResources.IsEmpty() || (V.bPresent && (V.FinishedItemStacks>0 || V.HeldItemStacks>0)));
    if (!Store.TryGetCanonicalReadStamp(After) || Before!=After)
    { Error=TEXT("Production changed during review."); return false; }
    // A view witness fences the actual order, custody, presence and store epoch, not elapsed animation.
    V.Witness=FMD5::HashAnsiString(*(LexToString(Before.DatabaseEpoch)+TEXT("|")+LexToString(int32(P.Status))+
        TEXT("|")+P.PayloadJson+TEXT("|")+Custody+TEXT("|")+(V.bPresent?TEXT("present"):TEXT("absent"))));
    Out=MoveTemp(V); return true;
}

bool FOGObjectActionService::ListOwnedWorkPage(const FOGEntityId& Ruler,int64 Tick,const FOGWorldEventCursor& Before,
    TArray<FOGOwnedObjectWorkView>& Out,FOGWorldEventCursor& Next,int32& Unavailable,FString& Error)
{
    Out.Reset(); Next={}; Unavailable=0; FOGCanonicalReadStamp Stamp,After;
    if (!Store.TryGetCanonicalReadStamp(Stamp)) return false;
    TArray<FOGWorldEvent> Events;
    if (!Store.ListWorldEventsPage(Ruler,StartedType,true,20,Before,Events,Next,Error)) return false;
    TSet<FOGEntityId> Seen;
    for (const auto& Event:Events)
    {
        if (Event.PrimaryEntity!=Ruler || Event.WorldTick>Tick || Event.WorldTick<0) continue;
        TSharedPtr<FJsonObject> Receipt; FString Detail;
        if (!Parse(Event.PayloadJson,Receipt,Detail)) { ++Unavailable; continue; }
        const auto Project=Id(Receipt,TEXT("project_id"));
        if (Seen.Contains(Project)) continue;
        FOGOwnedObjectWorkView V;
        if (!ReadOwnedWork(Project,Ruler,Tick,V,Detail) || V.IssuanceId!=Event.EventId) { ++Unavailable; continue; }
        Seen.Add(Project); Out.Add(MoveTemp(V));
    }
    if (!Store.TryGetCanonicalReadStamp(After) || Stamp!=After)
    { Out.Reset(); Next={}; Error=TEXT("Production history changed during review."); return false; }
    return true;
}

bool FOGObjectActionService::CancelWork(const FOGEntityId& ProjectId,const FOGEntityId& Ruler,
    const FOGEntityId& Request,int64 Tick,FString& Error)
{
    if (!Request.IsValid() || !Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    FOGProjectRecord P; TSharedPtr<FJsonObject> Root,W; const UOGObjectActionDefinition* D=nullptr; FOGObjectActionContext C;
    if (!ResolveWork(Store,ProjectId,Tick,P,Root,W,D,C,Error) || P.OwnerEntityId!=Ruler) return false;
    bool Found=false; FOGWorldEvent Previous;
    if (!Store.TryReadWorldEvent(Request,Found,Previous,Error)) return false;
    if (Found)
    {
        TSharedPtr<FJsonObject> Prior;
        if (Previous.EventType!=TEXT("object_work.cancelled") || Previous.PrimaryEntity!=Ruler || !Parse(Previous.PayloadJson,Prior,Error) || Id(Prior,TEXT("project_id"))!=ProjectId)
        { Error=TEXT("Cancellation request belongs to a different actual operation."); return false; }
        if (!Store.CommitTransaction(Error)) return false; Committed=true; return true;
    }
    if (Terminal(P)) { Error=TEXT("Terminal work cannot be cancelled again under a new request."); return false; }
    bool Lost=false; auto Receipt=MakeShared<FJsonObject>();
    if (!SettleEscrow(Store,P,W,D->Work.CancelledEscrow,Request,Tick,Lost,Error,Receipt) || !ReleaseAssignments(Store,ProjectId,Tick,Error)) return false;
    P.Status=EOGProjectStatus::Cancelled; P.ResolveWorldTick=Tick; W->SetStringField(TEXT("phase_state"),TEXT("cancelled"));
    Put(Receipt,TEXT("project_id"),ProjectId); Put(Receipt,TEXT("assignee_id"),Id(W,TEXT("assignee_id")));
    Receipt->SetStringField(TEXT("action_id"),D->DefinitionId.ToString()); Receipt->SetBoolField(TEXT("effects_applied"),Lost);
    if (Id(W,TEXT("interruption_event_id")).IsValid()) Put(Receipt,TEXT("source_event_id"),Id(W,TEXT("interruption_event_id")));
    if (!Emit(Store,TEXT("object_work.cancelled"),P,Request,Tick,Receipt,Error) || !Save(Store,P,Root,W,Tick,MAX_int64,Error) ||
        !Store.CommitTransaction(Error)) return false;
    Committed=true; return true;
}

bool FOGObjectActionService::InterruptWork(const FOGEntityId& ProjectId,const FOGEntityId& Cause,int64 Tick,
    bool bCancel,const FString& Reason,FString& Error)
{
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    FOGProjectRecord P; TSharedPtr<FJsonObject> Root,W; const UOGObjectActionDefinition* D=nullptr; FOGObjectActionContext C;
    if (!ResolveWork(Store,ProjectId,Tick,P,Root,W,D,C,Error)) return false;
    bool Found=false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(Cause,Found,Event,Error) || !Found || Event.WorldTick!=Tick ||
        (Event.PrimaryEntity!=ProjectId && Event.PrimaryEntity!=P.LocationId && !Event.RelatedEntities.Contains(ProjectId) && !Event.RelatedEntities.Contains(P.LocationId)))
    { Error=TEXT("Object work interruption requires the actual event affecting its worksite or Project."); return false; }
    if (Terminal(P)) { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    const auto ReceiptId=Stable(Cause.ToString()+TEXT(":object_work:")+ProjectId.ToString()+(bCancel?TEXT(":cancel"):TEXT(":interrupt")));
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Event,Error)) return false;
    if (Found) { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    Put(W,TEXT("interruption_event_id"),Cause); W->SetStringField(TEXT("waiting_reason"),Reason);
    int64 Remaining=0;
    if (!Progress(Store,*D,P,W,Tick,Remaining,Error)) return false;
    PutExact(W,TEXT("remaining_ticks_exact"),Remaining); PutExact(W,TEXT("last_progress_tick_exact"),Tick);
    W->SetStringField(TEXT("phase_state"),TEXT("interrupted"));
    Root->SetObjectField(TEXT("object_action_execution"),W); P.PayloadJson=Json(Root);
    if (!Store.UpsertProject(P,P.StartWorldTick,Error)) return false;
    if (bCancel)
    { if (!CancelWork(ProjectId,P.OwnerEntityId,ReceiptId,Tick,Error)) return false; }
    else
    {
        int64 Due=MAX_int64;
        if (!Next(Store,*D,P,W,Tick,Remaining,false,Due,Error)) return false;
        P.ResolveWorldTick=Due;
        auto Receipt=MakeShared<FJsonObject>(); Put(Receipt,TEXT("project_id"),ProjectId); Put(Receipt,TEXT("source_event_id"),Cause);
        Put(Receipt,TEXT("assignee_id"),Id(W,TEXT("assignee_id"))); Receipt->SetStringField(TEXT("reason"),Reason);
        Receipt->SetBoolField(TEXT("effects_applied"),false);
        if (!Emit(Store,TEXT("object_work.interrupted"),P,ReceiptId,Tick,Receipt,Error) || !Save(Store,P,Root,W,Tick,Due,Error)) return false;
    }
    if (!Store.CommitTransaction(Error)) return false; Committed=true; return true;
}

bool FOGObjectActionService::CollectWorkEscrow(const FOGEntityId& ProjectId,const FOGEntityId& Ruler,
    const FOGEntityId& Request,int64 Tick,FString& Error)
{
    if (!Request.IsValid() || !Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    FOGProjectRecord P; TSharedPtr<FJsonObject> Root,W; const UOGObjectActionDefinition* D=nullptr; FOGObjectActionContext C;
    if (!ResolveWork(Store,ProjectId,Tick,P,Root,W,D,C,Error) || P.OwnerEntityId!=Ruler || !Terminal(P))
    { if (Error.IsEmpty()) Error=TEXT("Only its actual owner can collect unconsumed property from terminal work."); return false; }
    bool Found=false; FOGWorldEvent Prior;
    if (!Store.TryReadWorldEvent(Request,Found,Prior,Error)) return false;
    if (Found)
    {
        if (Prior.EventType!=TEXT("object_work.escrow_collected") || Prior.PrimaryEntity!=Ruler || !Prior.RelatedEntities.Contains(ProjectId))
        { Error=TEXT("Collection request belongs to another operation."); return false; }
    }
    else
    {
        bool Ignored=false; auto Receipt=MakeShared<FJsonObject>();
        if (!SettleEscrow(Store,P,W,EOGObjectEscrowDisposition::Return,Request,Tick,Ignored,Error,Receipt)) return false;
        TArray<FOGItemInstanceRecord> Finished;
        if (!Store.ListItemInstancesByOwner(ProjectId,Finished,Error)) return false;
        bool Present=false;
        if (!PropertyRecipientPresent(Store,Ruler,P.LocationId,Tick,Present,Error)) return false;
        if (!Finished.IsEmpty() && !Present)
        { Error=TEXT("Finished physical goods must be collected at the actual worksite or moved through a real shipment."); return false; }
        TArray<TSharedPtr<FJsonValue>> Collected;
        for (const auto& Item:Finished)
        {
            TArray<FOGEntityId> Received;
            if (!FOGPhysicalItemStack::Take(Store,Item,Ruler,1,Request,Tick,Received,Error,TEXT("last_work_output_collection"),ProjectId)) return false;
            for (const auto& Id:Received) Collected.Add(MakeShared<FJsonValueString>(Id.ToString()));
        }
        Put(Receipt,TEXT("project_id"),ProjectId);
        Receipt->SetArrayField(TEXT("collected_item_ids"),Collected);
        Receipt->SetBoolField(TEXT("effects_applied"),false);
        if (!Emit(Store,TEXT("object_work.escrow_collected"),P,Request,Tick,Receipt,Error)) return false;
    }
    if (!Store.CommitTransaction(Error)) return false; Committed=true; return true;
}

bool FOGObjectActionService::WatchesEventType(FName Type)
{
    const auto Name=Type.ToString();
    if (Name.StartsWith(TEXT("object_work.")) || Name.StartsWith(TEXT("world.clock")) || Name==TEXT("world.strategic_effect_resolved")) return false;
    return Name.StartsWith(TEXT("individual.")) || Name.StartsWith(TEXT("knowledge.")) || Name.StartsWith(TEXT("facility.")) ||
        Name.StartsWith(TEXT("project.")) || Name.StartsWith(TEXT("territory.")) || Name.StartsWith(TEXT("geography.")) ||
        Name.StartsWith(TEXT("logistics.")) || Name.StartsWith(TEXT("world.location")) || Name.StartsWith(TEXT("world.presence")) ||
        Name.StartsWith(TEXT("combat.")) || Name.StartsWith(TEXT("combat_")) || Name.StartsWith(TEXT("character.")) ||
        Name.StartsWith(TEXT("factor.")) || Name.StartsWith(TEXT("class.")) || Name.StartsWith(TEXT("skill.")) ||
        Name.StartsWith(TEXT("equipment.")) || Name.StartsWith(TEXT("proficiency.")) ||
        Name==TEXT("object_action_applied") || Name.StartsWith(TEXT("world.strategic_")) || Name==TEXT("noworld.narrative.command_applied");
}
bool FOGObjectActionService::ObserveReceipt(const FOGEntityId& ReceiptId,int64 Tick,FString& Error)
{
    bool Found=false; FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Receipt,Error) || !Found || Receipt.WorldTick>Tick) return false;
    if (!WatchesEventType(Receipt.EventType)) return true;
    TArray<FOGEntityId> Projects;
    if (!Store.ListEntityIdsByKind(TEXT("project"),Projects,Error)) return false;
    for (const auto& Id:Projects)
    {
        FOGProjectRecord P;
        if (!Store.TryReadProject(Id,Found,P,Error)) return false;
        if (!Found || P.Status!=EOGProjectStatus::Active || P.StartWorldTick>Tick) continue;
        TSharedPtr<FJsonObject> Root;
        if (!Parse(P.PayloadJson,Root,Error)) return false;
        const TSharedPtr<FJsonObject>* Child=nullptr;
        if (!Root->TryGetObjectField(TEXT("object_action_execution"),Child)) continue;
        auto W=*Child; if (OGObjectWork::Id(W,TEXT("last_observed_event_id"))==ReceiptId) continue;
        const auto Actor=OGObjectWork::Id(W,TEXT("assignee_id"));
        const bool Relevant=Receipt.PrimaryEntity==P.OwnerEntityId || Receipt.PrimaryEntity==Actor || Receipt.PrimaryEntity==P.LocationId ||
            Receipt.RelatedEntities.Contains(P.OwnerEntityId) || Receipt.RelatedEntities.Contains(Actor) || Receipt.RelatedEntities.Contains(P.LocationId) ||
            Receipt.EventType==TEXT("world.strategic_resolved");
        if (!Relevant) continue;
        int64 Old=0; if (!Exact(W,TEXT("next_due_world_tick_exact"),Old,Error)) return false;
        Put(W,TEXT("last_observed_event_id"),ReceiptId);
        if (!Save(Store,P,Root,W,Tick,FMath::Min(Old,Tick),Error)) return false;
    }
    return true;
}
