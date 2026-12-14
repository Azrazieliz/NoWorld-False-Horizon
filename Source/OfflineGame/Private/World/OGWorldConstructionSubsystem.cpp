#include "World/OGWorldConstructionSubsystem.h"
#include "World/OGWorldConstruction.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "Runtime/OGPhoneWorkPressure.h"
#include "Async/Async.h"
#include "Misc/CoreDelegates.h"
#include "OGSovereigntyJson.h"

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
    if (Events.IsEmpty()) return;
    ++ContextEpoch; bNeedsScan=true;
}
void UOGWorldConstructionSubsystem::DefinitionsChanged(int64)
{ ++ContextEpoch; bNeedsScan=true; }
void UOGWorldConstructionSubsystem::ReleaseWorld()
{
    bInterrupted=false;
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
    if (!Running || Running->Generation!=Generation || *Running->Cancelled) return;
    *Running->Cancelled=true;
    // Drop only the interrupted admission, never its durable frontier,
    // the package lease beneath an active worker or unrelated attempts.
    AttemptEpoch.Remove(Running->Work.WorkId);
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
        { Running.Reset(); return; }
        if (Running->Work.Reopening) return;
    }
    if (!Running->Input)
    {
        // Keep only the request on the owning thread during planning. The
        // worker consumes one immutable copy of the value-only grammar.
        Running->Input=MakeShared<const FOGWorldConstructionPlanInput,ESPMode::ThreadSafe>(MoveTemp(Running->Work.Input));
        Running->Work.Input.Request=Running->Input->Request;
    }
    const auto Input=Running->Input; const auto Cancelled=Running->Cancelled;
    auto Progress=MoveTemp(Running->Work.Progress);
    const int32 Budget=bConserve?FMath::Max(1,MaximumNodesPerSlice/2):MaximumNodesPerSlice;
    Running->Future=Async(EAsyncExecution::ThreadPool,[Input,Cancelled,Progress=MoveTemp(Progress),Budget]() mutable
    {
        FConstructionSlice Result; Result.Progress=MoveTemp(Progress);
        Result.bSucceeded=FOGWorldConstructionService::BuildSlice(*Input,Result.Progress,Budget,Result.Error,&Cancelled.Get());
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
    if (!Runtime || !Runtime->ExecuteGameplayAction([&](int64 Tick,const auto&,FString& Error)
        { return FOGWorldConstructionService::CheckpointWork(*Store,C->GetOptionalPackageHost(),Running->Work,Tick,
            Result.bSucceeded?FString():Result.Error,Published,Error); },TechnicalStatus))
    { Running.Reset(); return; }
    if (Published || !Result.bSucceeded || Running->Work.Progress.bComplete)
    { Running.Reset(); bNeedsScan=true; return; }
    TechnicalStatus.Reset(); BeginSlice();
}
void UOGWorldConstructionSubsystem::Tick(float)
{
    auto* C=Core.Get(); auto* Store=C?C->GetWorldStore():nullptr;
    if (Store!=BoundStore)
    { ReleaseWorld(); BoundStore=Store; }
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
    if (Running && Running->Future.IsValid() && Running->Future.IsReady()) DrainCompleted();
    if (Running && !Running->Future.IsValid() && *Running->Cancelled) Running.Reset();
    if (!bInitialized || bBackground || bPaused || bDeviceHold || !C || !C->IsCoreReady() || !Store || !Store->IsOpen() ||
        Store->IsWriteTransactionActive() || MaximumNodesPerSlice<=0 || MaximumDiscoveryRowsPerFrame<=0) return;
    if (Running) { BeginSlice(); return; }
    if (bInterrupted)
    {
        // Only after the old future has drained can the persisted request
        // be rediscovered, with current definitions and a fresh consumer.
        Cursor={}; bNeedsScan=true; bInterrupted=false;
    }
    if (!bNeedsScan) return;
    TArray<FOGEntityId> Page; FOGEntityId Next;
    if (!Store->ListEntityIdsByKindPage(TEXT("world_construction_work"),Cursor,MaximumDiscoveryRowsPerFrame,Page,Next,TechnicalStatus)) return;
    for (const auto& WorkId:Page)
    {
        Cursor=WorkId;
        if (const auto* Epoch=AttemptEpoch.Find(WorkId); Epoch && *Epoch==ContextEpoch) continue;
        bool Found=false; FName Kind; FString Text; int64 Revision=0; TSharedPtr<FJsonObject> State; FString Status;
        if (!Store->TryReadEntity(WorkId,Found,Kind,Text,Revision,TechnicalStatus) || !Found ||
            !OGSovereigntyJson::Read(Text,State,TechnicalStatus) || !State->TryGetStringField(TEXT("status"),Status)) continue;
        if (Status==TEXT("completed") || Status==TEXT("failed")) continue;
        AttemptEpoch.Add(WorkId,ContextEpoch);
        auto Candidate=MakeShared<FOGRunningWorldConstruction>();
        if (!FOGWorldConstructionService::OpenWork(*Store,C->GetOptionalPackageHost(),WorkId,C->GetCanonicalWorldTick(),Candidate->Work,TechnicalStatus,nullptr)) continue;
        Candidate->Generation=Generation;
        Running=MoveTemp(Candidate); BeginSlice(); return;
    }
    Cursor=Next;
    if (!Next.IsValid()) bNeedsScan=false;
}
