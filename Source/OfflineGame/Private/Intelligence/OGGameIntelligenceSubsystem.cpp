#include "Intelligence/OGGameIntelligenceSubsystem.h"
#include "Intelligence/OGIntelligenceService.h"
#include "Intelligence/OGIntelligenceContentAdmissionService.h"
#include "Intelligence/OGCanonicalIdentityLink.h"
#include "Intelligence/OGCombatCandidateEvaluation.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "Content/OGDefinitionLibrary.h"
#include "Async/Async.h"
#include "Containers/Queue.h"
#include "Combat/OGTurnBattle.h"
#include "World/OGCharacterWorldStateService.h"
#include "HAL/PlatformMemory.h"
#include "Misc/CoreDelegates.h"

// Disposable admission index rebuilt by one paged Store pass per World. A
// committed request can arrive behind the cursor, so the feed also inserts it
// directly. Hints contain no gameplay facts or permission to settle a job.
struct FOGIntelligenceWorkSchedule
{
    enum ELane : uint8 { Foreground, Feedback, Ordinary, Changed, Restored, LaneCount };
    struct FWaiter { FOGEntityId Id; uint64 Epoch=0; };
    TMap<FOGEntityId,FOGIntelligenceJobHint> Active;
    TQueue<FOGEntityId> Ready[Ordinary+1];
    TQueue<FWaiter> Waiting,MissingSources;
    uint8 NextLane=Foreground;
    FOGEntityId ObservedTurn,AttemptedTurn;
    uint64 TurnSourceEpoch=0;

    void Discover(const FOGEntityId& Id,const FOGIntelligenceJobHint& Hint,const UOGGameCoreSubsystem& Core)
    {
        if (!Id.IsValid() || Active.Contains(Id)) return;
        Active.Add(Id,Hint);
        const auto* Battle=Core.GetOwnedNativeEncounter();
        const bool Involved=Battle && (Hint.Perspective==Core.GetOwnedBattleRulerId() ||
            Battle->GetState().Units.ContainsByPredicate([&](const auto& Unit){return Unit.UnitEntityId==Hint.Perspective;}));
        Ready[Involved?Foreground:Ordinary].Enqueue(Id);
    }

    void Defer(const FOGEntityId& Id,EOGIntelligenceWait Reason,uint64 Epoch)
    {
        if (!Active.Contains(Id)) return;
        if (Reason==EOGIntelligenceWait::Terminal) { Active.Remove(Id); return; }
        auto& Queue=Reason==EOGIntelligenceWait::Source?MissingSources:Waiting;
        Queue.Enqueue(FWaiter{Id,Epoch});
    }

    bool Pop(uint64 ContextEpoch,uint64 SourceEpoch,FOGEntityId& Id)
    {
        // Epochs enter each wait list monotonically. A sleeping head means
        // the entire lane can be skipped. Advance even on a one-worker host.
        for (int32 I=0;I<LaneCount;++I)
        {
            const uint8 Lane=NextLane;
            NextLane=(NextLane+1)%LaneCount;
            if (Lane<=Ordinary)
            {
                if (Ready[Lane].Dequeue(Id)) return true;
                continue;
            }
            auto& Queue=Lane==Changed?Waiting:MissingSources;
            FWaiter Head;
            if (Queue.Peek(Head) && Head.Epoch!=(Lane==Changed?ContextEpoch:SourceEpoch))
            { Queue.Pop(); Id=Head.Id; return true; }
        }
        return false;
    }
};

struct FOGRunningIntelligenceJob
{
    uint64 PreparedEpoch=0;
    TArray<FOGEntityId> ThreadFollowers;
    FOGIntelligencePreparedJob Prepared;
    TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe> Cancellation=MakeShared<FOGAsterionCancellation,ESPMode::ThreadSafe>();
    TFuture<FOGAsterionInvocationResult> Future;
    uint64 Generation=0;
};
struct FOGRunningCanonicalIdentityLink
{
    FOGPreparedCanonicalIdentityLink Prepared;
    TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe> Cancellation=MakeShared<FOGAsterionCancellation,ESPMode::ThreadSafe>();
    TFuture<FOGAsterionInvocationResult> Future;
    uint64 Generation=0;
};

void UOGGameIntelligenceSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    Core=Collection.InitializeDependency<UOGGameCoreSubsystem>();
    if (auto* C=Core.Get())
    {
        C->OnCanonicalWorldEventsCommitted.AddUObject(this,&ThisClass::Observe);
        C->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::ReleaseWorld);
    }
    if (auto* Library=UOGDefinitionLibrary::Get())
        DefinitionsHandle=Library->OnDefinitionsChanged.AddUObject(this,&ThisClass::DefinitionsChanged);
    BackgroundHandle=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(this,&ThisClass::Background);
    ForegroundHandle=FCoreDelegates::ApplicationHasEnteredForegroundDelegate.AddUObject(this,&ThisClass::Foreground);
    // The native ABI permits exactly one trusted process grant. Keep the first
    // actual host/device observation across GameInstance replacement.
    static int64 ProcessGrant=0;
    if (ProcessGrant==0)
    {
        const auto Memory=FPlatformMemory::GetStats();
        const uint64 Requested=static_cast<uint64>(FMath::Max<int64>(0,MaximumProcessMemoryBytes));
        ProcessGrant=static_cast<int64>(FMath::Min(Requested,Memory.AvailablePhysical/4));
    }
    ProcessMemoryBytes=ProcessGrant;
    bInitialized=true;
}

void UOGGameIntelligenceSubsystem::Deinitialize()
{
    bInitialized=false; ReleaseWorld();
    if (auto* C=Core.Get())
    { C->OnCanonicalWorldEventsCommitted.RemoveAll(this); C->OnCanonicalRuntimeReleasing.RemoveAll(this); }
    if (auto* Library=UOGDefinitionLibrary::Get()) Library->OnDefinitionsChanged.Remove(DefinitionsHandle);
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(BackgroundHandle);
    FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Remove(ForegroundHandle);
    // Shutdown joins cancellable workers before their package leases can outlive
    // the canonical package host. No game-thread callback is required to finish.
    for (const auto& Job:Running) if (Job->Future.IsValid()) Job->Future.Wait();
    for (const auto& Job:RunningIdentities) if (Job->Future.IsValid()) Job->Future.Wait();
    Running.Reset(); RunningIdentities.Reset(); Core.Reset();
    Super::Deinitialize();
}

bool UOGGameIntelligenceSubsystem::IsTickable() const
{ return bInitialized && !HasAnyFlags(RF_ClassDefaultObject); }
TStatId UOGGameIntelligenceSubsystem::GetStatId() const
{ RETURN_QUICK_DECLARE_CYCLE_STAT(UOGGameIntelligenceSubsystem,STATGROUP_Tickables); }

void UOGGameIntelligenceSubsystem::Observe(const TArray<FOGWorldEvent>& Events)
{
    bNeedsIngestion=true;
    bool Changed=false;
    for (const auto& Event:Events)
    {
        if (Event.EventType==TEXT("intelligence.work_requested") && Event.RelatedEntities.Num()>=2)
        {
            if (Schedule && Core.IsValid()) Schedule->Discover(Event.RelatedEntities[0],
                FOGIntelligenceJobHint{Event.PrimaryEntity,Event.RelatedEntities[1]},*Core.Get());
        }
        else if ((Event.EventType==TEXT("intelligence.plan_settled") || Event.EventType==TEXT("intelligence.work_cancelled")) &&
            !Event.RelatedEntities.IsEmpty())
        {
            if (Schedule) Schedule->Active.Remove(Event.RelatedEntities[0]);
            Changed=true; // Thread memory may now resolve a prior job.
        }
        else if (!Event.EventType.ToString().StartsWith(TEXT("intelligence.")) &&
            Event.EventType!=TEXT("world_strategic.timer_issued") && Event.EventType!=TEXT("living_world.observation_completed"))
            Changed=true;
    }
    if (Changed) ++ContextEpoch;
}
void UOGGameIntelligenceSubsystem::DefinitionsChanged(int64)
{ ++SourceEpoch; ++ContextEpoch; bIdentityCatalogueDirty=true; bNeedsIngestion=true; bNeedsContentReconciliation=true; SemanticAdmissionCursor=0; }
void UOGGameIntelligenceSubsystem::ReleaseWorld()
{
    ++Generation; BoundStore=nullptr; Schedule.Reset(); bNeedsIngestion=true;
    IdentityCandidates.Reset(); DeferredIdentities.Reset(); IdentityCursor=0;
    bIdentityCatalogueDirty=true; bYieldToGameplay=false;
    bNeedsContentReconciliation=true; SemanticAdmissionCursor=0;
    PendingScanAfter={}; bPendingScanComplete=false;
    for (const auto& Job:Running) Job->Cancellation->Cancel();
    for (const auto& Job:RunningIdentities) Job->Cancellation->Cancel();
    // The existing package host refuses teardown until these real consumers
    // finish, so a save replacement cannot race a mounted source read.
    DrainCompleted();
}
void UOGGameIntelligenceSubsystem::Background()
{
    bBackground=true;
    for (const auto& Job:Running) Job->Cancellation->Cancel();
    for (const auto& Job:RunningIdentities) Job->Cancellation->Cancel();
}
void UOGGameIntelligenceSubsystem::Foreground()
{ bBackground=false; ++SourceEpoch; bIdentityCatalogueDirty=true; ++ContextEpoch; bNeedsIngestion=true; }
void UOGGameIntelligenceSubsystem::SetWorkPaused(bool bPaused)
{
    bWorkPaused=bPaused;
    if (bPaused) for (const auto& Job:Running) Job->Cancellation->Cancel();
    if (bPaused) for (const auto& Job:RunningIdentities) Job->Cancellation->Cancel();
    else { bIdentityCatalogueDirty=true; ++SourceEpoch; ++ContextEpoch; }
}

void UOGGameIntelligenceSubsystem::DrainCompleted()
{
    for (int32 I=RunningIdentities.Num()-1;I>=0;--I)
    {
        const auto Job=RunningIdentities[I];
        if (!Job->Future.IsValid() || !Job->Future.IsReady()) continue;
        const auto Result=Job->Future.Get(); auto* C=Core.Get(); auto* Store=C?C->GetWorldStore():nullptr;
        if (C && C->IsCoreReady() && Store==BoundStore && Job->Generation==Generation && !bBackground && !bWorkPaused && !Result.bCancelled && !Job->Cancellation->IsCancelled())
        {
            bool Admitted=false;
            if (Result.bSucceeded)
            {
                FOGCanonicalIdentityLinkService Identity(*Store,C->GetOptionalPackageHost()); FString Error;
                auto* Runtime=C->GetWorldStrategicRuntime();
                if (!Runtime || !Runtime->ExecuteGameplayAction([&](int64 Tick,const auto&,FString& E)
                    { return Identity.Admit(Job->Prepared,Result,Tick,E); },Error)) LastTechnicalStatus=Error;
                else
                {
                    Admitted=true; LastTechnicalStatus.Reset();
                }
            }
            else LastTechnicalStatus=Result.Error;
            if (!Admitted && Job->Prepared.Definition.IsValid())
                DeferredIdentities.AddUnique(Job->Prepared.Definition->DefinitionId);
        }
        RunningIdentities.RemoveAt(I);
    }
    for (int32 I=Running.Num()-1;I>=0;--I)
    {
        const auto Job=Running[I];
        if (!Job->Future.IsValid() || !Job->Future.IsReady()) continue;
        const auto Result=Job->Future.Get();
        const auto Id=Job->Prepared.JobId;
        bool Resume=true,Terminal=false;
        auto* C=Core.Get(); auto* Store=C?C->GetWorldStore():nullptr;
        if (C && C->IsCoreReady() && Store==BoundStore && Job->Generation==Generation && !bBackground && !bWorkPaused)
        {
            auto* Runtime=C->GetWorldStrategicRuntime(); FString Error;
            FOGIntelligenceService Service(*Store,C->GetOptionalPackageHost());
            if (Runtime && !Result.bCancelled && !Job->Cancellation->IsCancelled())
            {
                bool Inquiry=false,InquiryRetry=false; FString DeclinedFormalCandidate;
                const bool Applied=Runtime->ExecuteGameplayAction([&](int64 Tick,const auto& Effects,FString& E)
                {
                    if (!Service.EvaluateCombatInquiry(Job->Prepared,Result,C->GetOwnedNativeEncounter(),Tick,Inquiry,InquiryRetry,E)) return false;
                    if (!Inquiry && !Service.EvaluateDispatchInquiry(Job->Prepared,Result,Tick,Inquiry,InquiryRetry,E)) return false;
                    if (!Inquiry && !Service.EvaluateDevelopmentInquiry(Job->Prepared,Result,Tick,Inquiry,InquiryRetry,E)) return false;
                    if (!Inquiry && !Service.EvaluateDomainInquiry(Job->Prepared,Result,Tick,Inquiry,InquiryRetry,E)) return false;
                    return Inquiry || Service.Settle(Job->Prepared,Result,Tick,Effects,E,&DeclinedFormalCandidate);
                },Error);
                if (!Applied)
                {
                    const FString Reason=Error.IsEmpty()?TEXT("Intelligence work is waiting for its actual execution prerequisites."):Error;
                    FString DeferredError; bool Retry=false;
                    const bool Deferred=Runtime->ExecuteGameplayAction([&](int64 Tick,const auto&,FString& E)
                        { return Service.Defer(Job->Prepared,Result,Tick,Reason,Retry,E,DeclinedFormalCandidate); },DeferredError);
                    Resume=(Deferred && Retry) || Job->PreparedEpoch!=ContextEpoch;
                    LastTechnicalStatus=Deferred?Reason:DeferredError;
                }
                else
                {
                    Terminal=!Inquiry;
                    Resume=Inquiry && InquiryRetry;
                    LastTechnicalStatus.Reset();
                }
            }
        }
        if (Schedule && Job->Generation==Generation && Store==BoundStore && Schedule->Active.Contains(Id))
        {
            if (Terminal) Schedule->Active.Remove(Id);
            else if (Resume) Schedule->Ready[FOGIntelligenceWorkSchedule::Feedback].Enqueue(Id);
            else Schedule->Defer(Id,EOGIntelligenceWait::Context,ContextEpoch);
        }
        if (Schedule && Job->Generation==Generation && Store==BoundStore)
            for (const auto& Follower:Job->ThreadFollowers)
                if (Schedule->Active.Contains(Follower)) Schedule->Ready[FOGIntelligenceWorkSchedule::Ordinary].Enqueue(Follower);
        Running.RemoveAt(I);
    }
}

void UOGGameIntelligenceSubsystem::Tick(float)
{
    DrainCompleted();
    if (bBackground || bWorkPaused || MaximumConcurrentJobs<=0 || MaximumReceiptEventsPerPump<=0) return;
    auto* C=Core.Get();
    if (!C || !C->IsCoreReady() || !C->GetWorldStore() || !C->GetWorldStrategicRuntime()) return;
    auto* Store=C->GetWorldStore();
    if (Store->IsWriteTransactionActive()) return;
    if (BoundStore!=Store)
    {
        BoundStore=Store; ++Generation; ++ContextEpoch;
        Schedule=MakeShared<FOGIntelligenceWorkSchedule>();
        IdentityCandidates.Reset(); DeferredIdentities.Reset(); IdentityCursor=0;
        bIdentityCatalogueDirty=true; bYieldToGameplay=false; bNeedsIngestion=true;
        bNeedsContentReconciliation=true; SemanticAdmissionCursor=0;
        PendingScanAfter={}; bPendingScanComplete=false;
    }
    FOGIntelligenceService Service(*Store,C->GetOptionalPackageHost());
    auto* Runtime=C->GetWorldStrategicRuntime(); FString Error;
    // Observe at most once per published decision boundary. This separate
    // action cannot roll back a real command; a content/source change can
    // retry a technical failure, but frames do not poll a pending profile.
    const auto Boundary=C->GetLastNativeBattleReceipt();
    if (Schedule && Boundary.IsValid() && Boundary!=Schedule->ObservedTurn &&
        (Boundary!=Schedule->AttemptedTurn || Schedule->TurnSourceEpoch!=SourceEpoch) &&
        !C->IsNativeCombatHandoffPending() && C->GetOwnedNativeEncounter() &&
        C->GetOwnedNativeEncounter()->GetState().ExecutionMode==EOGCombatExecutionMode::Turn &&
        C->GetOwnedNativeEncounter()->GetState().Status==EOGTurnBattleStatus::Running)
    {
        const auto Work=Schedule;
        Work->AttemptedTurn=Boundary; Work->TurnSourceEpoch=SourceEpoch;
        FString PerceptionError;
        if (Runtime->ExecuteGameplayAction([&](int64 Tick,const auto&,FString& E)
            { return FOGCharacterWorldStateService(*Store).ObserveCurrentTurn(*C,Boundary,Tick,E); },PerceptionError))
            Work->ObservedTurn=Boundary;
        else LastTechnicalStatus=PerceptionError;
        if (Schedule!=Work || C->GetWorldStore()!=Store || C->GetWorldStrategicRuntime()!=Runtime) return;
    }
    if (bNeedsContentReconciliation && MaximumSemanticAdmissionsPerPump>0)
    {
        FOGIntelligenceContentAdmissionService Admission(*Store,C->GetOptionalPackageHost());
        bool More=false; int32 Cursor=SemanticAdmissionCursor;
        if (!Runtime->ExecuteGameplayAction([&](int64 Tick,const auto&,FString& E)
            { return Admission.Reconcile(Tick,MaximumSemanticAdmissionsPerPump,Cursor,More,E); },Error))
        { LastTechnicalStatus=Error; return; }
        SemanticAdmissionCursor=Cursor; bNeedsContentReconciliation=More;
    }
    if (bNeedsIngestion)
    {
        bool More=false; bNeedsIngestion=false;
        if (!Runtime->ExecuteGameplayAction([&](int64 Tick,const auto&,FString& E)
            { return Service.Ingest(Tick,MaximumReceiptEventsPerPump,E,&More); },Error))
        { bNeedsIngestion=true; LastTechnicalStatus=Error; return; }
        bNeedsIngestion|=More;
    }
    if (Running.Num()+RunningIdentities.Num()>=MaximumConcurrentJobs) return;
    // A long identity import cannot continuously take the only worker slot.
    // Never rehash the installed catalogue at frame frequency. Keep ids only
    // and acquire the actual source revision and lease at admission.
    const bool YieldIdentity=bYieldToGameplay;
    bYieldToGameplay=false;
    if (!YieldIdentity && FOGAsterionNativeHost::IsBundled() && MaximumIdentityCandidatesPerPump>0)
    {
        FOGCanonicalIdentityLinkService Identity(*Store,C->GetOptionalPackageHost());
        if (bIdentityCatalogueDirty)
        {
            Identity.ListCandidates(IdentityCandidates);
            IdentityCursor=0; bIdentityCatalogueDirty=false;
            DeferredIdentities.Reset(); IdentityPassEpoch=ContextEpoch;
        }
        else if (IdentityCursor>=IdentityCandidates.Num() && IdentityPassEpoch!=ContextEpoch && !DeferredIdentities.IsEmpty())
        {
            IdentityCandidates=MoveTemp(DeferredIdentities);
            IdentityCursor=0; IdentityPassEpoch=ContextEpoch;
        }
        int32 Examined=0;
        while (IdentityCursor<IdentityCandidates.Num() && Examined++<MaximumIdentityCandidatesPerPump &&
            Running.Num()+RunningIdentities.Num()<MaximumConcurrentJobs)
        {
            const auto Id=IdentityCandidates[IdentityCursor++];
            if (RunningIdentities.ContainsByPredicate([&](const auto& Active)
                { return Active->Prepared.Definition.IsValid() && Active->Prepared.Definition->DefinitionId==Id; }))
            {
                // A catalogue update may replace this revision while it runs.
                --IdentityCursor;
                break;
            }
            auto Job=MakeShared<FOGRunningCanonicalIdentityLink>(); bool Pending=false;
            Error.Reset();
            if (!Identity.Prepare(Id,ProcessMemoryBytes,Job->Prepared,Error,&Pending))
            { LastTechnicalStatus=Error; DeferredIdentities.AddUnique(Id); continue; }
            if (!Pending) continue;
            Job->Generation=Generation; auto Invocation=Job->Prepared.Invocation;
            const FString CanonicalId=Job->Prepared.Definition->CanonicalCharacterId; const auto Cancellation=Job->Cancellation;
            Job->Future=Async(EAsyncExecution::ThreadPool,[Invocation=MoveTemp(Invocation),CanonicalId,Cancellation]() mutable
            {
                FOGAsterionInvocationResult Result;
                if (Cancellation->IsCancelled()) { Result.bCancelled=true; return Result; }
                if (!FOGIntelligenceService::MaterializeSources(Invocation,Cancellation,Result.Error))
                { Result.bCancelled=Cancellation->IsCancelled(); return Result; }
                return FOGAsterionNativeHost::ReadCanonicalCharacter(Invocation,CanonicalId,Cancellation);
            });
            RunningIdentities.Add(Job);
            bYieldToGameplay=true;
        }
    }
    if (Running.Num()+RunningIdentities.Num()>=MaximumConcurrentJobs) return;
    if (!Schedule || MaximumPendingJobsExaminedPerPump<=0) return;
    if (!bPendingScanComplete)
    {
        TArray<FOGEntityId> Page;
        TMap<FOGEntityId,FOGIntelligenceJobHint> Hints;
        FOGEntityId Next;
        if (!Service.ListPendingPage(PendingScanAfter,MaximumPendingJobsExaminedPerPump,Page,Next,Error,&Hints))
        { LastTechnicalStatus=Error; return; }
        for (const auto& Id:Page) Schedule->Discover(Id,Hints.FindChecked(Id),*C);
        PendingScanAfter=Next; bPendingScanComplete=!Next.IsValid();
    }
    for (int32 Examined=0;Examined<MaximumPendingJobsExaminedPerPump;++Examined)
    {
        if (Running.Num()+RunningIdentities.Num()>=MaximumConcurrentJobs) break;
        FOGEntityId Id;
        if (!Schedule->Pop(ContextEpoch,SourceEpoch,Id)) break;
        const auto* Hint=Schedule->Active.Find(Id);
        if (!Hint) continue; // Terminal receipt retired a queued entry.
        if (const auto* Busy=Running.FindByPredicate([&](const auto& J)
            { return J->Generation==Generation && J->Prepared.ThreadId==Hint->Thread; }))
        {
            // A sibling would prepare against memory now being changed. Wait
            // for the active job to finish before projecting this thread.
            (*Busy)->ThreadFollowers.Add(Id);
            continue;
        }
        auto Job=MakeShared<FOGRunningIntelligenceJob>();
        EOGIntelligenceWait Wait=EOGIntelligenceWait::Context;
        Error.Reset();
        if (!Service.Prepare(Id,C->GetCanonicalWorldTick(),ProcessMemoryBytes,Job->Prepared,Error,&Wait))
        {
            Schedule->Defer(Id,Wait,Wait==EOGIntelligenceWait::Source?SourceEpoch:ContextEpoch);
            if (!Error.IsEmpty()) LastTechnicalStatus=Error;
            continue;
        }
        Job->PreparedEpoch=ContextEpoch;
        if (!Runtime->ExecuteGameplayAction([&](int64 Tick,const auto&,FString& E)
            { return Service.RecordPrepared(Job->Prepared,Tick,E); },Error))
        {
            Schedule->Defer(Id,EOGIntelligenceWait::Context,ContextEpoch);
            LastTechnicalStatus=Error; continue;
        }
        Job->Generation=Generation;
        FOGAsterionInvocation Invocation=Job->Prepared.Invocation;
        const auto Cancellation=Job->Cancellation;
        Job->Future=Async(EAsyncExecution::ThreadPool,[Invocation=MoveTemp(Invocation),Cancellation]() mutable
        {
            FOGAsterionInvocationResult Result;
            if (Cancellation->IsCancelled()) { Result.bCancelled=true; return Result; }
            if (Invocation.Operation.IsEmpty() || !FOGAsterionNativeHost::IsBundled())
            { Result.Error=TEXT("The local native intelligence provider is unavailable; only an explicit installed fallback may execute."); return Result; }
            if (!FOGIntelligenceService::MaterializeSources(Invocation,Cancellation,Result.Error))
            { Result.bCancelled=Cancellation->IsCancelled(); return Result; }
            return FOGAsterionNativeHost::Invoke(Invocation,Cancellation);
        });
        Running.Add(Job);
    }
}

bool UOGGameIntelligenceSubsystem::CancelJob(const FOGEntityId& Id,FString& Error)
{
    auto* C=Core.Get();
    if (!C || !C->IsCoreReady() || !C->GetWorldStore() || !C->GetWorldStrategicRuntime())
    { Error=TEXT("The current World is not ready to cancel this work."); return false; }
    FOGIntelligenceService Service(*C->GetWorldStore(),C->GetOptionalPackageHost());
    if (!C->GetWorldStrategicRuntime()->ExecuteGameplayAction([&](int64 Tick,const auto&,FString& E)
        { return Service.Cancel(Id,Tick,TEXT("Cancelled by the active host."),E); },Error)) return false;
    if (Schedule && BoundStore==C->GetWorldStore()) Schedule->Active.Remove(Id);
    for (const auto& Job:Running) if (Job->Prepared.JobId==Id) Job->Cancellation->Cancel();
    return true;
}

bool UOGGameIntelligenceSubsystem::EvaluateCombatCandidates(const FOGEntityId& Perspective,FName ModelFactKey,
    const TArray<FOGCombatCandidateScenario>& Scenarios,const FOGCombatCandidateGrant& Grant,
    FOGCombatCandidateEvaluationResult& Out,FString& Error) const
{
    Out={}; auto* C=Core.Get();
    if (!C || !C->IsCoreReady() || !C->GetWorldStore())
    { Error=TEXT("The current canonical World is unavailable for this read-only inquiry."); return false; }
    const auto* Battle=C->GetOwnedNativeEncounter();
    if (!Battle)
    { Out.Availability=EOGCombatCandidateAvailability::IncompleteKnowledge; Out.Detail=TEXT("No complete active encounter model is available."); return true; }
    return FOGCombatCandidateEvaluation::EvaluateKnown(*C->GetWorldStore(),*Battle,Perspective,ModelFactKey,
        C->GetCanonicalWorldTick(),Scenarios,Grant,Out,Error);
}
