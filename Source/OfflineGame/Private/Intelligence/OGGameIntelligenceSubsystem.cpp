#include "Intelligence/OGGameIntelligenceSubsystem.h"
#include "Intelligence/OGIntelligenceService.h"
#include "Intelligence/OGIntelligenceContentAdmissionService.h"
#include "Intelligence/OGCanonicalIdentityLink.h"
#include "Intelligence/OGCombatCandidateEvaluation.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "Content/OGDefinitionLibrary.h"
#include "Async/Async.h"
#include "HAL/PlatformMemory.h"
#include "Misc/CoreDelegates.h"

struct FOGRunningIntelligenceJob
{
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
    for (const auto& Event:Events)
        if (!Event.EventType.ToString().StartsWith(TEXT("intelligence.")) &&
            Event.EventType!=TEXT("world_strategic.timer_issued") && Event.EventType!=TEXT("living_world.observation_completed"))
        { ++ContextEpoch; break; }
}
void UOGGameIntelligenceSubsystem::DefinitionsChanged(int64)
{ ++ContextEpoch; bIdentityCatalogueDirty=true; bNeedsIngestion=true; bNeedsContentReconciliation=true; SemanticAdmissionCursor=0; }
void UOGGameIntelligenceSubsystem::ReleaseWorld()
{
    ++Generation; BoundStore=nullptr; AttemptEpoch.Reset(); IdentityCandidates.Reset(); DeferredIdentities.Reset(); IdentityCursor=0; bIdentityCatalogueDirty=true; bYieldToGameplay=false; bNeedsIngestion=true;
    bNeedsContentReconciliation=true; SemanticAdmissionCursor=0;
    PendingScanAfter={}; PendingPage.Reset(); ReadyRetryJobs.Reset(); PendingPageIndex=0;
    PendingScanEpoch=0; bPendingScanComplete=false;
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
{ bBackground=false; bIdentityCatalogueDirty=true; ++ContextEpoch; bNeedsIngestion=true; }
void UOGGameIntelligenceSubsystem::SetWorkPaused(bool bPaused)
{
    bWorkPaused=bPaused;
    if (bPaused) for (const auto& Job:Running) Job->Cancellation->Cancel();
    if (bPaused) for (const auto& Job:RunningIdentities) Job->Cancellation->Cancel();
    else { bIdentityCatalogueDirty=true; ++ContextEpoch; }
}

void UOGGameIntelligenceSubsystem::DrainCompleted()
{
    for (int32 I=RunningIdentities.Num()-1;I>=0;--I)
    {
        const auto Job=RunningIdentities[I];
        if (!Job->Future.IsValid() || !Job->Future.IsReady()) continue;
        const auto Result=Job->Future.Get(); auto* C=Core.Get(); auto* Store=C?C->GetWorldStore():nullptr;
        if (C && C->IsCoreReady() && Store==BoundStore && Job->Generation==Generation && !bBackground && !bWorkPaused && !Result.bCancelled)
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
        auto* C=Core.Get(); auto* Store=C?C->GetWorldStore():nullptr;
        if (C && C->IsCoreReady() && Store==BoundStore && Job->Generation==Generation && !bBackground && !bWorkPaused)
        {
            auto* Runtime=C->GetWorldStrategicRuntime(); FString Error;
            FOGIntelligenceService Service(*Store,C->GetOptionalPackageHost());
            if (Runtime && !Result.bCancelled)
            {
                bool Inquiry=false,InquiryRetry=false;
                const bool Applied=Runtime->ExecuteGameplayAction([&](int64 Tick,const auto& Effects,FString& E)
                {
                    if (!Service.EvaluateCombatInquiry(Job->Prepared,Result,C->GetOwnedNativeEncounter(),Tick,Inquiry,InquiryRetry,E)) return false;
                    if (!Inquiry && !Service.EvaluateDispatchInquiry(Job->Prepared,Result,Tick,Inquiry,InquiryRetry,E)) return false;
                    if (!Inquiry && !Service.EvaluateDevelopmentInquiry(Job->Prepared,Result,Tick,Inquiry,InquiryRetry,E)) return false;
                    if (!Inquiry && !Service.EvaluateDomainInquiry(Job->Prepared,Result,Tick,Inquiry,InquiryRetry,E)) return false;
                    return Inquiry || Service.Settle(Job->Prepared,Result,Tick,Effects,E);
                },Error);
                if (!Applied)
                {
                    const FString Reason=Error.IsEmpty()?TEXT("Intelligence work is waiting for its actual execution prerequisites."):Error;
                    FString DeferredError; bool Retry=false;
                    if (Runtime->ExecuteGameplayAction([&](int64 Tick,const auto&,FString& E)
                        { return Service.Defer(Job->Prepared,Result,Tick,Reason,Retry,E); },DeferredError) && Retry)
                    { AttemptEpoch.Remove(Job->Prepared.JobId); ReadyRetryJobs.AddUnique(Job->Prepared.JobId); }
                    LastTechnicalStatus=Reason;
                }
                else
                {
                    AttemptEpoch.Remove(Job->Prepared.JobId);
                    if (Inquiry && InquiryRetry) ReadyRetryJobs.AddUnique(Job->Prepared.JobId);
                    LastTechnicalStatus.Reset();
                }
            }
        }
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
    { BoundStore=Store; ++Generation; ++ContextEpoch; AttemptEpoch.Reset(); IdentityCandidates.Reset(); DeferredIdentities.Reset(); IdentityCursor=0; bIdentityCatalogueDirty=true; bYieldToGameplay=false; bNeedsIngestion=true;
        bNeedsContentReconciliation=true; SemanticAdmissionCursor=0;
        PendingScanAfter={}; PendingPage.Reset(); ReadyRetryJobs.Reset(); PendingPageIndex=0;
        PendingScanEpoch=0; bPendingScanComplete=false; }
    FOGIntelligenceService Service(*Store,C->GetOptionalPackageHost());
    auto* Runtime=C->GetWorldStrategicRuntime(); FString Error;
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
    // Continue an exact keyset pass even when unrelated events arrive. Resetting
    // at every event would starve later jobs. A completed pass sleeps until a
    // new canonical epoch; inquiry feedback receives a direct bounded retry.
    if (PendingPageIndex>=PendingPage.Num() && ReadyRetryJobs.IsEmpty())
    {
        if (bPendingScanComplete && PendingScanEpoch==ContextEpoch) return;
        if (bPendingScanComplete || PendingScanEpoch==0)
        {
            PendingScanAfter={}; bPendingScanComplete=false; PendingScanEpoch=ContextEpoch;
            AttemptEpoch.Reset();
        }
        if (MaximumPendingJobsExaminedPerPump<=0) return;
        FOGEntityId Next;
        if (!Service.ListPendingPage(PendingScanAfter,MaximumPendingJobsExaminedPerPump,PendingPage,Next,Error))
        { LastTechnicalStatus=Error; return; }
        PendingPageIndex=0; PendingScanAfter=Next; bPendingScanComplete=!Next.IsValid();
    }
    int32 Admitted=0;
    while ((!ReadyRetryJobs.IsEmpty() || PendingPageIndex<PendingPage.Num()) && Admitted<MaximumPendingJobsExaminedPerPump)
    {
        if (Running.Num()+RunningIdentities.Num()>=MaximumConcurrentJobs) break;
        FOGEntityId Id;
        if (!ReadyRetryJobs.IsEmpty()) { Id=ReadyRetryJobs[0]; ReadyRetryJobs.RemoveAt(0); }
        else Id=PendingPage[PendingPageIndex++];
        ++Admitted;
        if (Running.ContainsByPredicate([&](const auto& J){return J->Prepared.JobId==Id;}) || AttemptEpoch.FindRef(Id)==ContextEpoch) continue;
        AttemptEpoch.Add(Id,ContextEpoch);
        auto Job=MakeShared<FOGRunningIntelligenceJob>();
        if (!Service.Prepare(Id,C->GetCanonicalWorldTick(),ProcessMemoryBytes,Job->Prepared,Error))
        { LastTechnicalStatus=Error; continue; }
        if (!Runtime->ExecuteGameplayAction([&](int64 Tick,const auto&,FString& E)
            { return Service.RecordPrepared(Job->Prepared,Tick,E); },Error))
        { LastTechnicalStatus=Error; continue; }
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
