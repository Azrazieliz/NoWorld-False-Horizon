#include "World/OGWorldConstructionSubsystem.h"
#include "World/OGWorldConstruction.h"
#include "OGWorldCatchment.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "Runtime/OGPhoneWorkPressure.h"
#include "Async/Async.h"
#include "Containers/Queue.h"
#include "HAL/PlatformMemory.h"
#include "Misc/CoreDelegates.h"

namespace
{
struct FConstructionSlice
{
    FOGWorldConstructionPlanProgress Progress;
    FString Error;
    bool bSucceeded=false;
};
}
struct FOGRunningWorldConstruction
{
    FOGWorldConstructionPreparedWork Work;
    TSharedPtr<const FOGWorldConstructionPlanInput,ESPMode::ThreadSafe> Input;
    TSharedRef<FThreadSafeBool,ESPMode::ThreadSafe> Cancelled=MakeShared<FThreadSafeBool,ESPMode::ThreadSafe>(false);
    TFuture<FConstructionSlice> Future;
    uint64 Generation=0;
    uint64 ResidentBytes=0,ReadTextBudget=0;
    int32 Slices=0;
    bool bYield=false,bReconsidering=false;
};

/** Transient routing for the existing stored work. The Store owns the
 * frontier, admission, timing and outcomes. A cold start reconstructs
 * subscriptions from the two sparse unfinished-work indexes. */
struct FOGConstructionRounds
{
    using FSubscribers=TMap<FOGEntityId,uint64>;
    struct FWave
    {
        FSubscribers Entries;
        FSubscribers::TConstIterator Next;
        explicit FWave(FSubscribers&& Values):Entries(MoveTemp(Values)),Next(Entries.CreateConstIterator()) {}
    };
    struct FWait
    {
        TSet<FOGEntityId> Scopes;
        uint64 Ticket=0;
    };
    TMap<FOGEntityId,FWait> Waits;
    TMap<FOGEntityId,FSubscribers> Subscriptions;
    FSubscribers ClockDependent;
    int64 ObservedTick=-1;
    TQueue<TSharedPtr<FWave>> Raised;
    TSharedPtr<FWave> CurrentWave;
    TMap<FOGEntityId,TSharedPtr<FOGRunningWorldConstruction>> Parked;
    FOGEntityId DeferredCursor,Fresh;
    uint64 NextTicket=0,ParkedBytes=0;
    int32 NextLane=0;
    bool bDeferredPass=true;

    void DropCache() { Parked.Reset(); ParkedBytes=0; }
    static bool CanReadAhead(FOGRunningWorldConstruction& Job,int32 MaximumMiB)
    {
        if (MaximumMiB<=0) return false;
        const auto& Work=Job.Work;
        // Include headroom for the temporary set of already-verified parent
        // identities and the incremental arrays' allocation slack. Estimate
        // the immutable grammar once, not via a process-memory poll per page.
        uint64 Estimate=uint64(Work.RetainedNodes)*2*
            (sizeof(FOGConstructedWorldNode)+sizeof(FVector)+sizeof(int32)+sizeof(FOGEntityId)*3)+
            Work.AdmissionJson.GetAllocatedSize()+Work.Input.Archetypes.GetAllocatedSize()+
            Work.Input.Layers.GetAllocatedSize()+Work.Input.RootTags.GetAllocatedSize();
        for (const auto& Layer:Work.Input.Layers)
            Estimate+=uint64(Layer.Anchors.GetAllocatedSize())+Layer.Choices.GetAllocatedSize();
        for (const auto& A:Work.Input.Archetypes)
        {
            const auto& S=A.Surface;
            Estimate+=uint64(A.Tags.GetAllocatedSize())+A.RequiredParentTags.GetAllocatedSize()+A.ExcludedParentTags.GetAllocatedSize()+
                S.HeightSamples.GetAllocatedSize()+S.HeightBands.GetAllocatedSize()+S.ElevationPaths.GetAllocatedSize()+
                S.Vertices.GetAllocatedSize()+S.Indices.GetAllocatedSize()+S.UVs.GetAllocatedSize()+
                S.TriangleMaterialSlots.GetAllocatedSize()+S.MaterialRegions.GetAllocatedSize();
            for (const auto& Path:S.ElevationPaths) Estimate+=Path.Points.GetAllocatedSize();
            if (const auto* T=A.Terrain.Get())
            {
                Estimate+=uint64(sizeof(*T))+T->Outlets.GetAllocatedSize()+T->Springs.GetAllocatedSize()+
                    T->Ranges.GetAllocatedSize()+T->AdjacentBiomes.GetAllocatedSize()+
                    T->Network.GetAllocatedSize()+T->Biome.GetAllocatedSize();
                for (const auto& Name:T->AdjacentBiomes) Estimate+=Name.GetAllocatedSize();
                for (const auto& Pair:T->Ranges) Estimate+=Pair.Key.GetAllocatedSize();
            }
        }
        const auto Budget=FMath::Min<uint64>(uint64(MaximumMiB)*1024*1024,
            FPlatformMemory::GetStats().AvailablePhysical/64);
        if (Estimate>Budget) return false;
        Job.ReadTextBudget=Budget-Estimate;
        return Work.RetainedTextBytes<=Job.ReadTextBudget;
    }
    TSharedPtr<FOGRunningWorldConstruction> Take(const FOGEntityId& Id)
    {
        TSharedPtr<FOGRunningWorldConstruction> Value;
        if (Parked.RemoveAndCopyValue(Id,Value)) ParkedBytes-=Value->ResidentBytes;
        return Value;
    }
    void Park(const TSharedPtr<FOGRunningWorldConstruction>& Value,int32 MaximumMiB)
    {
        if (MaximumMiB<=0 || !Value || Value->Future.IsValid() || *Value->Cancelled ||
            Value->Work.Reopening || Value->Work.Progress.bComplete || !Value->Work.Checkpoint) return;
        auto& Work=Value->Work;
        // Never hold a second worker, drainage graph or package lease.
        // Reopening acquires a fresh consumer and rechecks the exact
        // revision, admission and immutable progress before taking values.
        Work.Progress.Cache.Reset(); Work.Consumer.Reset(); Value->Input.Reset(); Work.Input={};
        const uint64 Budget=FMath::Min<uint64>(uint64(MaximumMiB)*1024*1024,
            FPlatformMemory::GetStats().AvailablePhysical/64);
        const uint64 Bytes=sizeof(FOGRunningWorldConstruction)+Work.AdmissionJson.GetAllocatedSize()+
            Work.Progress.Nodes.GetAllocatedSize()+Work.Progress.Anchors.GetAllocatedSize()+
            Work.Progress.ParentLocalPositions.GetAllocatedSize()+Work.RetainedTextBytes;
        if (Bytes>Budget || ParkedBytes>Budget-Bytes || Parked.Contains(Work.WorkId)) return;
        Value->ResidentBytes=Bytes; ParkedBytes+=Bytes; Parked.Add(Work.WorkId,Value);
    }

    void Forget(const FOGEntityId& Work)
    {
        FWait Previous;
        ClockDependent.Remove(Work);
        if (!Waits.RemoveAndCopyValue(Work,Previous)) return;
        for (const auto& Scope:Previous.Scopes)
            if (auto* List=Subscriptions.Find(Scope))
            {
                List->Remove(Work);
                if (List->IsEmpty()) Subscriptions.Remove(Scope);
            }
    }
    void Watch(const FOGEntityId& Work,TSet<FOGEntityId>&& Scopes,bool bClock=false)
    {
        Forget(Work);
        auto& Entry=Waits.Add(Work);
        Entry.Scopes=MoveTemp(Scopes); Entry.Ticket=++NextTicket;
        if (bClock) ClockDependent.Add(Work,Entry.Ticket);
        for (const auto& Scope:Entry.Scopes) Subscriptions.FindOrAdd(Scope).Add(Work,Entry.Ticket);
    }
    void ObserveTick(int64 Tick)
    {
        if (Tick<=ObservedTick) return;
        ObservedTick=Tick;
        if (!ClockDependent.IsEmpty()) Raised.Enqueue(MakeShared<FWave>(MoveTemp(ClockDependent)));
    }
    void Reopen(const FOGEntityId& Work)
    {
        if (!Work.IsValid()) return;
        Forget(Work);
        auto& Entry=Waits.Add(Work); Entry.Ticket=++NextTicket;
        FSubscribers Target; Target.Add(Work,Entry.Ticket);
        Raised.Enqueue(MakeShared<FWave>(MoveTemp(Target)));
    }
    void Raise(const FOGEntityId& Scope)
    {
        // Detach the bucket in constant time. Large fan-outs are drained
        // under the same row budget as a cold discovery pass. New waiters
        // must never be awakened by the event that caused their own denial.
        FSubscribers Targets;
        if (Subscriptions.RemoveAndCopyValue(Scope,Targets) && !Targets.IsEmpty())
            Raised.Enqueue(MakeShared<FWave>(MoveTemp(Targets)));
    }
    bool HasSignals() const { return CurrentWave || !Raised.IsEmpty(); }
    FOGEntityId Pull(int32 Limit)
    {
        for (int32 I=0;I<Limit;++I)
        {
            if (!CurrentWave && !Raised.Dequeue(CurrentWave)) break;
            if (!CurrentWave->Next) { CurrentWave.Reset(); continue; }
            const auto Work=CurrentWave->Next.Key(); const uint64 Ticket=CurrentWave->Next.Value();
            ++CurrentWave->Next;
            if (!CurrentWave->Next) CurrentWave.Reset();
            const auto* Wait=Waits.Find(Work);
            if (!Wait || Wait->Ticket!=Ticket) continue;
            Forget(Work); return Work;
        }
        return {};
    }
};

void UOGWorldConstructionSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection); Core=Collection.InitializeDependency<UOGGameCoreSubsystem>();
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
    bInitialized=true;
}
void UOGWorldConstructionSubsystem::Deinitialize()
{
    bInitialized=false; ReleaseWorld();
    if (auto* C=Core.Get())
    { C->OnCanonicalWorldEventsCommitted.RemoveAll(this); C->OnCanonicalRuntimeReleasing.RemoveAll(this); }
    if (auto* Library=UOGDefinitionLibrary::Get()) Library->OnDefinitionsChanged.Remove(DefinitionsHandle);
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(BackgroundHandle);
    FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Remove(ForegroundHandle);
    FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(DeactivateHandle);
    FCoreDelegates::ApplicationHasReactivatedDelegate.Remove(ReactivateHandle);
    if (Running && Running->Future.IsValid()) Running->Future.Wait();
    Running.Reset(); Core.Reset(); Super::Deinitialize();
}
bool UOGWorldConstructionSubsystem::IsTickable() const
{ return bInitialized && !HasAnyFlags(RF_ClassDefaultObject); }
TStatId UOGWorldConstructionSubsystem::GetStatId() const
{ RETURN_QUICK_DECLARE_CYCLE_STAT(UOGWorldConstructionSubsystem,STATGROUP_Tickables); }
void UOGWorldConstructionSubsystem::Observe(const TArray<FOGWorldEvent>& Events)
{
    if (!Rounds) return;
    for (const auto& Event:Events)
    {
        if (Event.EventType==TEXT("world.construction_planning_checkpoint")) continue;
        if (Event.EventType==TEXT("world.construction_requested"))
        {
            RequestRunnablePass();
            if (!Reading && Running && Running->Work.Reopening && !Rounds->Fresh.IsValid())
                Rounds->Fresh=FOGWorldConstructionService::RequestedWork(Event);
        }
        if (Rounds->Subscriptions.IsEmpty()) continue;
        Rounds->Raise(FOGEntityId()); // Only subscriptions with genuinely dynamic predicates.
        if (Event.PrimaryEntity.IsValid()) Rounds->Raise(Event.PrimaryEntity);
        for (const auto& Related:Event.RelatedEntities) if (Related.IsValid()) Rounds->Raise(Related);
    }
}
void UOGWorldConstructionSubsystem::RequestRunnablePass()
{ bNeedsScan=true; bWrapScan|=Cursor.IsValid(); }
void UOGWorldConstructionSubsystem::DefinitionsChanged(int64)
{
    SuspendWorker(); ++ContextEpoch; AttemptEpoch.Reset();
    Cursor={}; bNeedsScan=true; bWrapScan=false;
    Rounds=MakeShared<FOGConstructionRounds>();
}
void UOGWorldConstructionSubsystem::ReleaseWorld()
{
    bInterrupted=false; InterruptedWork={};
    Rounds.Reset(); Reading.Reset(); bWrapScan=false;
    ++Generation; BoundStore=nullptr; Cursor={}; AttemptEpoch.Reset(); bNeedsScan=true;
    if (Running)
    {
        *Running->Cancelled=true;
        // Workers have copied scalar/transform grammar only. Native definition
        // consumers can release on this game thread before package-host teardown.
        Running->Work.Consumer.Reset();
    }
}
void UOGWorldConstructionSubsystem::Background()
{ if (Lifecycle.Enter(EOGApplicationSuspensionReason::Background)) { bBackground=true; SuspendWorker(); } }
void UOGWorldConstructionSubsystem::Foreground()
{ if (Lifecycle.Leave(EOGApplicationSuspensionReason::Background)) { bBackground=false; ResumeWorker(); } }
void UOGWorldConstructionSubsystem::Deactivated()
{ if (Lifecycle.Enter(EOGApplicationSuspensionReason::Deactivated)) { bBackground=true; SuspendWorker(); } }
void UOGWorldConstructionSubsystem::Reactivated()
{ if (Lifecycle.Leave(EOGApplicationSuspensionReason::Deactivated)) { bBackground=false; ResumeWorker(); } }
void UOGWorldConstructionSubsystem::SuspendWorker()
{
    if (Rounds) Rounds->DropCache();
    if (Reading)
    {
        if (Rounds && Reading->Generation==Generation) Rounds->Reopen(Reading->Work.WorkId);
        Reading.Reset();
    }
    if (!Running || Running->Generation!=Generation || *Running->Cancelled) return;
    *Running->Cancelled=true;
    // Drop only the interrupted admission, never its durable frontier,
    // the package lease beneath an active worker or unrelated attempts.
    AttemptEpoch.Remove(Running->Work.WorkId);
    InterruptedWork=Running->Work.WorkId;
    bInterrupted=true;
}
void UOGWorldConstructionSubsystem::ResumeWorker()
{
    if (bBackground || bPaused) return;
    FOGPhoneWorkPressure::Invalidate();
    bDeviceHold=true;
}
void UOGWorldConstructionSubsystem::SetWorkPaused(bool bPause)
{
    if (bPaused==bPause) return;
    bPaused=bPause;
    if (bPause) SuspendWorker();
    else ResumeWorker();
}
void UOGWorldConstructionSubsystem::BeginSlice()
{
    if (!Running || Running->Future.IsValid() || *Running->Cancelled || bBackground || bPaused ||
        bDeviceHold || MaximumNodesPerSlice<=0) return;
    if (Running->Work.Reopening)
    {
        // A retained page and its immutable receipt are one indivisible
        // recovery unit. Never replay a large atlas in a single frame.
        auto* C=Core.Get();
        if (!C || !BoundStore || C->GetWorldStore()!=BoundStore || Running->Generation!=Generation ||
            !FOGWorldConstructionService::RestorePage(*BoundStore,C->GetCanonicalWorldTick(),Running->Work,TechnicalStatus))
        {
            if (Rounds && Running->Generation==Generation)
                Rounds->Watch(Running->Work.WorkId,TSet<FOGEntityId>{FOGEntityId()});
            Running.Reset(); return;
        }
        if (Running->Work.Reopening) return;
    }
    if (!Running->Input)
    {
        // Keep only the request on the owning thread during planning. The
        // worker consumes one immutable copy of the value-only grammar.
        Running->Input=MakeShared<const FOGWorldConstructionPlanInput,ESPMode::ThreadSafe>(MoveTemp(Running->Work.Input));
        Running->Work.Input.Request=Running->Input->Request;
    }
    Running->bReconsidering=Running->Work.Progress.bComplete;
    const auto Input=Running->Input; const auto Cancelled=Running->Cancelled;
    auto Progress=MoveTemp(Running->Work.Progress);
    const int32 Budget=bConserve?FMath::Max(1,MaximumNodesPerSlice/2):MaximumNodesPerSlice;
    Running->Future=Async(EAsyncExecution::ThreadPool,[Input,Cancelled,Progress=MoveTemp(Progress),Budget]() mutable
    {
        FConstructionSlice Result; Result.Progress=MoveTemp(Progress);
        Result.bSucceeded=FOGWorldConstructionService::BuildSlice(*Input,Result.Progress,Budget,Result.Error,&Cancelled.Get());
        if (!Result.bSucceeded && Result.Error.IsEmpty()) Result.Error=TEXT("The retained geographic calculation could not advance.");
        return Result;
    });
}
void UOGWorldConstructionSubsystem::DrainCompleted()
{
    if (!Running || !Running->Future.IsValid() || !Running->Future.IsReady()) return;
    auto* C=Core.Get(); auto* Store=C?C->GetWorldStore():nullptr;
    if (C && C->IsCoreReady() && Store==BoundStore && Running->Generation==Generation && Store && Store->IsWriteTransactionActive()) return;
    auto Result=Running->Future.Get(); Running->Future={};
    if (!C || !C->IsCoreReady() || Store!=BoundStore || Running->Generation!=Generation ||
        bBackground || bPaused || bDeviceHold || *Running->Cancelled)
    { Running.Reset(); return; }
    Running->Work.Progress=MoveTemp(Result.Progress);
    auto* Runtime=C->GetWorldStrategicRuntime(); bool Published=false;
    const auto Job=Running;
    const bool Accepted=Runtime && Runtime->ExecuteGameplayAction([&](int64 Tick,const auto&,FString& Error)
        {
            if (Generation!=Job->Generation || *Job->Cancelled || BoundStore!=Store || bPaused || bBackground || bDeviceHold)
            { Error=TEXT("The construction worker no longer owns this active World."); return false; }
            return FOGWorldConstructionService::CheckpointWork(*Store,C->GetOptionalPackageHost(),Job->Work,Tick,
                Result.bSucceeded?FString():Result.Error,Published,Error);
        },TechnicalStatus);
    if (Job!=Running || Job->Generation!=Generation || *Job->Cancelled || !Rounds)
    { if (Job==Running) Running.Reset(); return; }
    const auto WorkId=Job->Work.WorkId;
    AttemptEpoch.Remove(WorkId);
    if (!Accepted)
    {
        // A rejected transaction did not advance the admitted page.
        // Retry only from the last durable revision, not this worker copy.
        Rounds->Watch(WorkId,TSet<FOGEntityId>{FOGEntityId()}); Running.Reset(); return;
    }
    if (Published || !Result.bSucceeded || Running->Work.Progress.bComplete)
    {
        if (!Published && Result.bSucceeded)
        {
            // First denial: derive its concrete dependencies once. A veto
            // during a recheck waits for new evidence rather than spinning.
            if (!Job->bReconsidering) Rounds->Reopen(WorkId);
            else Rounds->Watch(WorkId,TSet<FOGEntityId>{FOGEntityId()});
        }
        Running.Reset(); return;
    }
    TechnicalStatus.Reset();
    if (++Running->Slices>=FMath::Max(1,MaximumSlicesPerTurn))
    {
        Running->bYield=true;
        RequestRunnablePass();
    }
}

void UOGWorldConstructionSubsystem::ChooseNextWork()
{
    const auto Turn=Rounds;
    auto* C=Core.Get();
    if (!Turn || !C || !BoundStore || Reading || (Running && Running->Future.IsValid())) return;
    const int32 Limit=bConserve?FMath::Max(1,MaximumDiscoveryRowsPerFrame/2):MaximumDiscoveryRowsPerFrame;
    FOGEntityId WorkId;
    if (Running && !Running->bYield)
    {
        // A newly admitted small job need not wait for a long cold resume.
        // All other admissions remain discoverable in the sparse pass.
        if (!Running->Work.Reopening || !Turn->Fresh.IsValid()) return;
        WorkId=Turn->Fresh; Turn->Fresh={};
        if (bConserve || !Turn->CanReadAhead(*Running,MaximumParkedFrontierMiB)) return;
    }
    else Turn->Fresh={};
    // Alternate runnable work, recovery of old deferred subscriptions,
    // and newly matching events. At most one keyset page or wake batch and
    // one expensive source admission in a native frame.
    for (int32 Pass=0;!WorkId.IsValid() && Pass<3;++Pass)
    {
        const int32 Lane=Turn->NextLane;
        Turn->NextLane=(Lane+1)%3;
        if (Lane==2)
        {
            if (!Turn->HasSignals()) continue;
            WorkId=Turn->Pull(Limit);
            break;
        }
        const bool Deferred=Lane==1;
        bool& Needed=Deferred?Turn->bDeferredPass:bNeedsScan;
        if (!Needed) continue;
        auto& After=Deferred?Turn->DeferredCursor:Cursor;
        TArray<FOGEntityId> Page; FOGEntityId Next;
        if (!BoundStore->ListConstructionWorkPage(Deferred,After,Limit,Page,Next,TechnicalStatus)) return;
        if (Next.IsValid() && (Page.IsEmpty() || Next!=Page.Last() ||
            (After.IsValid() && Next.ToString()<=After.ToString())))
        { TechnicalStatus=TEXT("Construction cursor did not advance."); return; }
        for (const auto& Id:Page)
        {
            After=Id;
            if ((Running && Id==Running->Work.WorkId) || Turn->Waits.Contains(Id)) continue;
            if (const auto* Epoch=AttemptEpoch.Find(Id); Epoch && *Epoch==ContextEpoch) continue;
            WorkId=Id; break;
        }
        if (!Next.IsValid() && (Page.IsEmpty() || After==Page.Last()))
        {
            After={};
            Needed=!Deferred && bWrapScan;
            if (!Deferred) bWrapScan=false;
        }
        break;
    }
    if (!WorkId.IsValid() || (Running && Running->Work.WorkId==WorkId)) return;
    auto Warm=Turn->Take(WorkId);
    auto Candidate=MakeShared<FOGRunningWorldConstruction>();
    TSet<FOGEntityId> WaitFor;
    Candidate->Generation=Generation;
    const bool Admitted=FOGWorldConstructionService::OpenWork(*BoundStore,C->GetOptionalPackageHost(),
        WorkId,C->GetCanonicalWorldTick(),Candidate->Work,TechnicalStatus,
        Warm && Warm->Generation==Generation?&Warm->Work:nullptr,&WaitFor);
    if (Turn!=Rounds || Generation!=Candidate->Generation) return;
    if (!Admitted)
    {
        if (!WaitFor.IsEmpty()) Turn->Watch(WorkId,MoveTemp(WaitFor),Candidate->Work.bRetryOnClockChange);
        else AttemptEpoch.Add(WorkId,ContextEpoch); // Re-open when definitions or Store change.
        return;
    }
    if (bPaused || bBackground || bDeviceHold)
    { Turn->Reopen(WorkId); return; }
    AttemptEpoch.Remove(WorkId);
    if (Running && Running->Work.Reopening)
    {
        if (Candidate->Work.Reopening) { Turn->Reopen(WorkId); return; }
        Turn->DropCache(); Reading=MoveTemp(Running);
    }
    else if (Running && Candidate->Work.Reopening && !bConserve &&
        Turn->CanReadAhead(*Candidate,MaximumParkedFrontierMiB))
    {
        // Do not idle the single worker while a competing frontier
        // verifies its immutable receipts on the owning thread.
        Turn->DropCache(); Reading=MoveTemp(Candidate); return;
    }
    ActivateTurn(Candidate);
}

void UOGWorldConstructionSubsystem::ActivateTurn(const TSharedPtr<FOGRunningWorldConstruction>& Candidate)
{
    const auto Turn=Rounds;
    if (!Turn || !Candidate || Candidate->Generation!=Generation || Candidate->Future.IsValid()) return;
    if (Running)
    {
        // Yield only a committed value frontier. With no competing work,
        // the one live worker keeps its source, placement and drainage caches.
        RequestRunnablePass();
        if (!bConserve && !Candidate->Work.Reopening) Turn->Park(Running,MaximumParkedFrontierMiB);
        else Turn->DropCache();
        if (Turn!=Rounds || Generation!=Candidate->Generation) return;
    }
    Running=Candidate;
}

void UOGWorldConstructionSubsystem::AdvanceReadAhead()
{
    if (!Reading || !Rounds || !BoundStore || !Core.IsValid()) return;
    const auto Next=Reading;
    if (Next->Generation!=Generation || *Next->Cancelled)
    { Reading.Reset(); return; }
    const bool Serialize=bConserve || !Running || Next->Work.RetainedTextBytes>Next->ReadTextBudget;
    if (!Serialize && Next->Work.Reopening)
    {
        const bool Ok=FOGWorldConstructionService::RestorePage(
            *BoundStore,Core->GetCanonicalWorldTick(),Next->Work,TechnicalStatus);
        if (Next!=Reading || Next->Generation!=Generation) return;
        if (!Ok)
        {
            Rounds->Watch(Next->Work.WorkId,TSet<FOGEntityId>{FOGEntityId()});
            Reading.Reset(); return;
        }
    }
    if ((Serialize || !Next->Work.Reopening) && (!Running || !Running->Future.IsValid()))
    {
        // The current slice has committed (or terminated). No future is
        // abandoned and the second frontier cannot advance independently.
        Reading.Reset(); ActivateTurn(Next);
    }
}

void UOGWorldConstructionSubsystem::Tick(float)
{
    auto* C=Core.Get(); auto* Store=C?C->GetWorldStore():nullptr;
    if (Store!=BoundStore)
    { ReleaseWorld(); BoundStore=Store; }
    if (Store && !Rounds) Rounds=MakeShared<FOGConstructionRounds>();
    if (!bBackground && !bPaused)
    {
        const auto Pressure=FOGPhoneWorkPressure::Current();
        if (!bDeviceHold && Pressure.bHold) SuspendWorker();
        bDeviceHold=Pressure.bHold;
        bConserve=Pressure.bConserve;
        if (C)
        {
            const auto Telemetry=C->GetPerformanceTelemetry();
            bConserve|=Telemetry.Profile==EOGPerformanceProfile::Thermal30 ||
                (Telemetry.TargetFps>0 && Telemetry.LastFrameMs>1500.0/Telemetry.TargetFps);
        }
    }
    if (Rounds && (bBackground || bPaused || bDeviceHold || bConserve)) Rounds->DropCache();
    if (Running && Running->Future.IsValid() && Running->Future.IsReady()) DrainCompleted();
    if (Running && !Running->Future.IsValid() && *Running->Cancelled) Running.Reset();
    if (!bInitialized || bBackground || bPaused || bDeviceHold || !C || !C->IsCoreReady() || !Store || !Store->IsOpen() ||
        Store->IsWriteTransactionActive() || MaximumNodesPerSlice<=0 || MaximumDiscoveryRowsPerFrame<=0) return;
    if (Rounds) Rounds->ObserveTick(C->GetCanonicalWorldTick());
    AdvanceReadAhead();
    if (Running && Running->Future.IsValid()) return;
    if (bInterrupted)
    {
        // Re-open the canceled job only after its old worker has drained.
        if (Rounds) Rounds->Reopen(InterruptedWork);
        bInterrupted=false; InterruptedWork={};
    }
    if (!Reading && (!Running || Running->bYield || (Rounds && Rounds->Fresh.IsValid()))) ChooseNextWork();
    if (Running)
    {
        if (Running->bYield) { Running->bYield=false; Running->Slices=0; }
        BeginSlice();
    }
}
