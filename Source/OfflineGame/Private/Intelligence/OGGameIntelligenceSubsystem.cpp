#include "Intelligence/OGGameIntelligenceSubsystem.h"
#include "Intelligence/OGIntelligenceService.h"
#include "Intelligence/OGIntelligenceContentAdmissionService.h"
#include "Intelligence/OGCanonicalIdentityLink.h"
#include "Intelligence/OGCombatCandidateEvaluation.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "Runtime/OGPhoneWorkPressure.h"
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
    TQueue<FWaiter> WaitingDevice;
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

// Reserve outstanding authored session grants, plus a separate allowance
// for immutable host copies and UTF-8/JSON replies. These are never passed
// back to the planner as smaller gameplay limits.
struct FOGIntelligenceReservation
{
    static int64 ProcessLimit(int64 Configured,uint64 Physical)
    {
        // The WP09 process accepts one ceiling, not a reservation. Derive
        // that ceiling from device size. Live free memory is checked again
        // on every dispatch; startup pressure must not lower it forever.
        static int64 Grant=0;
        if (Grant==0 && Configured>0 && Physical>0)
            Grant=static_cast<int64>(FMath::Min(static_cast<uint64>(Configured),Physical/4));
        return Grant;
    }
    uint64 Native=0,Host=0;
    void Measure(const FOGAsterionInvocation& Invocation,bool bIdentity)
    {
        const bool bNative=FOGAsterionNativeHost::IsBundled() && (bIdentity || !Invocation.Operation.IsEmpty());
        Native=bNative?static_cast<uint64>(FMath::Max<int64>(0,Invocation.Grant.MemoryBytes)):0;
        Host=2ull*(Invocation.InputsJson.GetAllocatedSize()+Invocation.TrustedKeysJson.GetAllocatedSize());
        for (const auto& Query:Invocation.KnowledgeQueries) Host+=2ull*Query.RequestJson.GetAllocatedSize();
        if (bNative) Host+=(sizeof(TCHAR)+2ull)*static_cast<uint64>(FMath::Clamp<int64>(Invocation.Grant.OutputBytes,0,MAX_int32));
    }
};

struct FOGRunningIntelligenceJob
{
    FOGIntelligenceReservation Reservation;
    uint64 PreparedSourceEpoch=0;
    uint64 PreparedEpoch=0;
    TArray<FOGEntityId> ThreadFollowers;
    FOGIntelligencePreparedJob Prepared;
    TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe> Cancellation=MakeShared<FOGAsterionCancellation,ESPMode::ThreadSafe>();
    TFuture<FOGAsterionInvocationResult> Future;
    uint64 Generation=0;
};
struct FOGRunningCanonicalIdentityLink
{
    FOGIntelligenceReservation Reservation;
    uint64 PreparedSourceEpoch=0;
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
    DeactivateHandle=FCoreDelegates::ApplicationWillDeactivateDelegate.AddUObject(this,&ThisClass::Deactivated);
    ReactivateHandle=FCoreDelegates::ApplicationHasReactivatedDelegate.AddUObject(this,&ThisClass::Reactivated);
    FOGPhoneWorkPressure::Invalidate();
    // The native ABI permits exactly one trusted process grant. Keep the first
    // actual host/device observation across GameInstance replacement.
    ProcessMemoryBytes=FOGIntelligenceReservation::ProcessLimit(MaximumProcessMemoryBytes,
        FPlatformMemory::GetConstants().TotalPhysical);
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
    FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(DeactivateHandle);
    FCoreDelegates::ApplicationHasReactivatedDelegate.Remove(ReactivateHandle);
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
{ ++SourceEpoch; ++ContextEpoch; bIdentityCatalogueDirty=true; bNeedsIngestion=true; bNeedsContentReconciliation=true; SemanticAdmissionCursor={}; }
void UOGGameIntelligenceSubsystem::ReleaseWorld()
{
    ++Generation; BoundStore=nullptr; Schedule.Reset(); bNeedsIngestion=true;
    IdentityCandidates.Reset(); DeferredIdentities.Reset(); IdentityCursor=0;
    bIdentityCatalogueDirty=true; bYieldToGameplay=false;
    bNeedsContentReconciliation=true; SemanticAdmissionCursor={};
    PendingScanAfter={}; bPendingScanComplete=false;
    for (const auto& Job:Running) Job->Cancellation->Cancel();
    for (const auto& Job:RunningIdentities) Job->Cancellation->Cancel();
    // The existing package host refuses teardown until these real consumers
    // finish, so a save replacement cannot race a mounted source read.
    DrainCompleted();
}
void UOGGameIntelligenceSubsystem::Background()
{ if (Lifecycle.Enter(EOGApplicationSuspensionReason::Background)) { bBackground=true; PauseWorkers(); } }
void UOGGameIntelligenceSubsystem::Foreground()
{ if (Lifecycle.Leave(EOGApplicationSuspensionReason::Background)) { bBackground=false; ResumeWorkers(); } }
void UOGGameIntelligenceSubsystem::Deactivated()
{ if (Lifecycle.Enter(EOGApplicationSuspensionReason::Deactivated)) { bBackground=true; PauseWorkers(); } }
void UOGGameIntelligenceSubsystem::Reactivated()
{ if (Lifecycle.Leave(EOGApplicationSuspensionReason::Deactivated)) { bBackground=false; ResumeWorkers(); } }
void UOGGameIntelligenceSubsystem::PauseWorkers()
{
    for (const auto& Job:Running) Job->Cancellation->Cancel();
    for (const auto& Job:RunningIdentities) Job->Cancellation->Cancel();
}
void UOGGameIntelligenceSubsystem::ResumeWorkers()
{
    if (bBackground || bWorkPaused) return;
    FOGPhoneWorkPressure::Invalidate();
    bDeviceHold=true; NextDispatchAt=0;
    ++SourceEpoch; bIdentityCatalogueDirty=true; ++ContextEpoch; bNeedsIngestion=true;
}
void UOGGameIntelligenceSubsystem::SetWorkPaused(bool bPaused)
{
    if (bWorkPaused==bPaused) return;
    bWorkPaused=bPaused;
    if (bPaused) PauseWorkers();
    else ResumeWorkers();
}

void UOGGameIntelligenceSubsystem::DrainCompleted()
{
    if (auto* ActiveCore=Core.Get(); ActiveCore && BoundStore &&
        ActiveCore->GetWorldStore()==BoundStore && BoundStore->IsWriteTransactionActive()) return;
    for (int32 I=RunningIdentities.Num()-1;I>=0;--I)
    {
        const auto Job=RunningIdentities[I];
        if (!Job->Future.IsValid() || !Job->Future.IsReady()) continue;
        const auto Result=Job->Future.Get(); auto* C=Core.Get(); auto* Store=C?C->GetWorldStore():nullptr;
        if (Job->Generation==Generation && Result.bSourceDeferred)
        {
            // Do not put an unavailable source back onto the ordinary
            // context-change retry queue. A new source or resume wakes it.
            LastTechnicalStatus=Result.Error;
            bIdentityCatalogueDirty|=Job->PreparedSourceEpoch!=SourceEpoch;
        }
        else if (Job->Generation==Generation && (Result.bCancelled || Job->Cancellation->IsCancelled()))
        {
            bIdentityCatalogueDirty=true;
            if (Result.bHostDeferred)
            { LastTechnicalStatus=Result.Error; NextDispatchAt=FPlatformTime::Seconds()+1.0; }
        }
        if (C && C->IsCoreReady() && Store==BoundStore && Job->Generation==Generation && !bBackground && !bWorkPaused &&
            !bDeviceHold && !Result.bSourceDeferred && !Result.bCancelled && !Job->Cancellation->IsCancelled())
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
        if (Job->Generation==Generation && Result.bHostDeferred)
        { LastTechnicalStatus=Result.Error; NextDispatchAt=FPlatformTime::Seconds()+1.0; }
        if (Job->Generation==Generation && Result.bSourceDeferred) LastTechnicalStatus=Result.Error;
        if (!Result.bSourceDeferred && C && C->IsCoreReady() && Store==BoundStore &&
            Job->Generation==Generation && !bBackground && !bWorkPaused && !bDeviceHold)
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
            else if (Result.bSourceDeferred && Job->PreparedSourceEpoch==SourceEpoch)
                Schedule->Defer(Id,EOGIntelligenceWait::Source,SourceEpoch);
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
    FOGPhoneWorkPressure Pressure;
    if (!bBackground && !bWorkPaused)
    {
        Pressure=FOGPhoneWorkPressure::Current();
        if (!bDeviceHold && Pressure.bHold) PauseWorkers();
        bDeviceHold=Pressure.bHold;
    }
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
        bNeedsContentReconciliation=true; SemanticAdmissionCursor={};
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
        bool More=false; FOGEntityId Cursor=SemanticAdmissionCursor;
        const uint64 Epoch=SourceEpoch;
        if (!Runtime->ExecuteGameplayAction([&](int64 Tick,const auto&,FString& E)
            { return Admission.Reconcile(Tick,MaximumSemanticAdmissionsPerPump,Cursor,More,E); },Error))
        { LastTechnicalStatus=Error; return; }
        // A package callback can invalidate the catalogue during publication.
        // Never overwrite its restart cursor with the old page frontier.
        if (SourceEpoch!=Epoch || BoundStore!=Store) { SemanticAdmissionCursor={}; bNeedsContentReconciliation=true; return; }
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
    const double Now=FPlatformTime::Seconds();
    if (bDeviceHold || Now<NextDispatchAt) return;
    if (!ProcessMemoryBytes && Pressure.WorkBytes)
        ProcessMemoryBytes=FOGIntelligenceReservation::ProcessLimit(MaximumProcessMemoryBytes,
            Pressure.WorkBytes*(Pressure.bConserve?4:3));
    const auto Telemetry=C->GetPerformanceTelemetry();
    const bool bConserve=Pressure.bConserve || Telemetry.Profile==EOGPerformanceProfile::Thermal30 ||
        (Telemetry.TargetFps>0 && Telemetry.LastFrameMs>1500.0/Telemetry.TargetFps);
    const int32 Slots=bConserve?1:MaximumConcurrentJobs;
    if (Running.Num()+RunningIdentities.Num()>=Slots) return;
    uint64 NativeCapacity=static_cast<uint64>(FMath::Max<int64>(0,ProcessMemoryBytes));
    if (Pressure.NativeLimit) NativeCapacity=FMath::Min(NativeCapacity,Pressure.NativeLimit);
    uint64 NativeReserved=0,HostReserved=0;
    auto Claim=[&](const FOGIntelligenceReservation& Reservation)
    {
        NativeReserved+=Reservation.Native;
        HostReserved+=Reservation.Host;
    };
    for (const auto& Job:Running) Claim(Job->Reservation);
    for (const auto& Job:RunningIdentities) Claim(Job->Reservation);
    auto Reserve=[&](FOGIntelligenceReservation& Reservation,const FOGAsterionInvocation& Invocation,bool bIdentity)
    {
        Reservation.Measure(Invocation,bIdentity);
        const uint64 NativeCommitted=FMath::Max(Pressure.NativeLive,NativeReserved);
        // Already-live native bytes are reflected in the OS free-memory
        // reading. Only the unspent part of that reservation is additional.
        const uint64 Held=NativeCommitted-Pressure.NativeLive+HostReserved;
        if (Reservation.Native>NativeCapacity || NativeCommitted>NativeCapacity-Reservation.Native ||
            Held>Pressure.WorkBytes || Reservation.Host>Pressure.WorkBytes-Held ||
            Reservation.Native>Pressure.WorkBytes-Held-Reservation.Host)
        {
            LastTechnicalStatus=Reservation.Native>NativeCapacity?
                TEXT("The requested native session exceeds the admitted process grant."):
                TEXT("Waiting for device memory; the original work request is retained.");
            return false;
        }
        return true;
    };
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
            IdentityDeviceEpoch=Pressure.Epoch; bWaitingForDeviceIdentity=false;
        }
        else if (IdentityCursor>=IdentityCandidates.Num() && !DeferredIdentities.IsEmpty() &&
            (IdentityPassEpoch!=ContextEpoch || (bWaitingForDeviceIdentity && IdentityDeviceEpoch!=Pressure.Epoch)))
        {
            IdentityCandidates=MoveTemp(DeferredIdentities);
            IdentityCursor=0; IdentityPassEpoch=ContextEpoch;
            IdentityDeviceEpoch=Pressure.Epoch; bWaitingForDeviceIdentity=false;
        }
        int32 Examined=0;
        while (IdentityCursor<IdentityCandidates.Num() && Examined++<MaximumIdentityCandidatesPerPump &&
            Running.Num()+RunningIdentities.Num()<Slots)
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
            if (!Reserve(Job->Reservation,Job->Prepared.Invocation,true))
            {
                DeferredIdentities.AddUnique(Id);
                bWaitingForDeviceIdentity|=Job->Reservation.Native<=NativeCapacity;
                continue;
            }
            Claim(Job->Reservation);
            if (bConserve) NextDispatchAt=Now+0.25;
            Job->PreparedSourceEpoch=SourceEpoch;
            Job->Generation=Generation; auto Invocation=Job->Prepared.Invocation;
            const FString CanonicalId=Job->Prepared.Definition->CanonicalCharacterId; const auto Cancellation=Job->Cancellation;
            Job->Future=Async(EAsyncExecution::ThreadPool,[Invocation=MoveTemp(Invocation),CanonicalId,Cancellation]() mutable
            {
                FOGAsterionInvocationResult Result;
                if (Cancellation->IsCancelled()) { Result.bCancelled=true; return Result; }
                if (!FOGIntelligenceService::MaterializeSources(Invocation,Cancellation,Result.Error))
                { Result.bCancelled=Cancellation->IsCancelled(); Result.bSourceDeferred=!Result.bCancelled; return Result; }
                return FOGAsterionNativeHost::ReadCanonicalCharacter(Invocation,CanonicalId,Cancellation);
            });
            RunningIdentities.Add(Job);
            bYieldToGameplay=true;
        }
    }
    if (Running.Num()+RunningIdentities.Num()>=Slots) return;
    if (!Schedule || MaximumPendingJobsExaminedPerPump<=0) return;
    for (int32 I=0;I<MaximumPendingJobsExaminedPerPump;++I)
    {
        FOGIntelligenceWorkSchedule::FWaiter Waiting;
        if (!Schedule->WaitingDevice.Peek(Waiting) || Waiting.Epoch==Pressure.Epoch) break;
        Schedule->WaitingDevice.Pop();
        if (Schedule->Active.Contains(Waiting.Id))
            Schedule->Ready[FOGIntelligenceWorkSchedule::Ordinary].Enqueue(Waiting.Id);
    }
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
        if (Running.Num()+RunningIdentities.Num()>=Slots) break;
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
        // Do not write a preparation receipt or dispatch a reduced request
        // merely because the renderer, another model or the OS needs memory.
        if (!Reserve(Job->Reservation,Job->Prepared.Invocation,false))
        {
            if (Job->Reservation.Native>NativeCapacity)
                Schedule->Defer(Id,EOGIntelligenceWait::Source,SourceEpoch);
            else Schedule->WaitingDevice.Enqueue(FOGIntelligenceWorkSchedule::FWaiter{Id,Pressure.Epoch});
            continue;
        }
        Job->PreparedEpoch=ContextEpoch;
        if (!Runtime->ExecuteGameplayAction([&](int64 Tick,const auto&,FString& E)
            { return Service.RecordPrepared(Job->Prepared,Tick,E); },Error))
        {
            Schedule->Defer(Id,EOGIntelligenceWait::Context,ContextEpoch);
            LastTechnicalStatus=Error; continue;
        }
        Claim(Job->Reservation);
        if (bConserve) NextDispatchAt=Now+0.25;
        Job->Generation=Generation;
        Job->PreparedSourceEpoch=SourceEpoch;
        FOGAsterionInvocation Invocation=Job->Prepared.Invocation;
        const auto Cancellation=Job->Cancellation;
        Job->Future=Async(EAsyncExecution::ThreadPool,[Invocation=MoveTemp(Invocation),Cancellation]() mutable
        {
            FOGAsterionInvocationResult Result;
            if (Cancellation->IsCancelled()) { Result.bCancelled=true; return Result; }
            if (Invocation.Operation.IsEmpty() || !FOGAsterionNativeHost::IsBundled())
            { Result.Error=TEXT("The local native intelligence provider is unavailable; only an explicit installed fallback may execute."); return Result; }
            if (!FOGIntelligenceService::MaterializeSources(Invocation,Cancellation,Result.Error))
            { Result.bCancelled=Cancellation->IsCancelled(); Result.bSourceDeferred=!Result.bCancelled; return Result; }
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
