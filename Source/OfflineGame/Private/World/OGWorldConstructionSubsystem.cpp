#include "World/OGWorldConstructionSubsystem.h"
#include "World/OGWorldConstruction.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGWorldStrategicRuntime.h"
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
{ bBackground=true; if (Running) *Running->Cancelled=true; }
void UOGWorldConstructionSubsystem::Foreground()
{ bBackground=false; ++ContextEpoch; bNeedsScan=true; }
void UOGWorldConstructionSubsystem::SetWorkPaused(bool bPause)
{
    bPaused=bPause;
    if (bPause && Running) *Running->Cancelled=true;
    if (!bPause) { ++ContextEpoch; bNeedsScan=true; }
}
void UOGWorldConstructionSubsystem::BeginSlice()
{
    if (!Running || Running->Future.IsValid()) return;
    const auto Input=Running->Input; const auto Cancelled=Running->Cancelled;
    auto Progress=MoveTemp(Running->Work.Progress); const int32 Budget=MaximumNodesPerSlice;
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
    if (!C || !C->IsCoreReady() || Store!=BoundStore || Running->Generation!=Generation || bBackground || bPaused || *Running->Cancelled)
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
    if (Running && Running->Future.IsValid() && Running->Future.IsReady()) DrainCompleted();
    if (!bInitialized || bBackground || bPaused || !C || !C->IsCoreReady() || !Store || !Store->IsOpen() ||
        Store->IsWriteTransactionActive() || MaximumNodesPerSlice<=0 || MaximumDiscoveryRowsPerFrame<=0) return;
    if (Running) { BeginSlice(); return; }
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
        if (!FOGWorldConstructionService::PrepareWork(*Store,C->GetOptionalPackageHost(),WorkId,C->GetCanonicalWorldTick(),Candidate->Work,TechnicalStatus)) continue;
        Candidate->Generation=Generation;
        Candidate->Input=MakeShared<const FOGWorldConstructionPlanInput,ESPMode::ThreadSafe>(Candidate->Work.Input);
        Running=MoveTemp(Candidate); BeginSlice(); return;
    }
    Cursor=Next;
    if (!Next.IsValid()) bNeedsScan=false;
}
