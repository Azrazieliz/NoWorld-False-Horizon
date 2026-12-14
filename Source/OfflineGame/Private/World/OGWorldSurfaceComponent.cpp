#include "World/OGWorldSurfaceComponent.h"
#include "World/OGWorldSimulationReceiver.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "ProceduralMeshComponent.h"
#include "CollisionQueryParams.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Engine/CollisionProfile.h"
#include "Engine/GameInstance.h"
#include "Materials/MaterialInterface.h"
#include "Async/Async.h"
#include "HAL/PlatformTime.h"
#include "OGSovereigntyJson.h"

namespace
{
struct FSurfaceResult { TArray<FOGWorldSurfaceSection> Sections; FString Error; bool bSucceeded=false; };
void DestroyMeshes(AActor* Owner,TArray<TObjectPtr<UProceduralMeshComponent>>& Meshes)
{
    auto Releasing=MoveTemp(Meshes);
    for (auto& Mesh:Releasing) if (IsValid(Mesh.Get()))
    { if (Owner) Owner->RemoveInstanceComponent(Mesh.Get()); Mesh->DestroyComponent(); }
}
}
struct FOGWorldSurfaceBuildJob
{
    TSharedPtr<FThreadSafeBool,ESPMode::ThreadSafe> Cancellation=MakeShared<FThreadSafeBool,ESPMode::ThreadSafe>(false);
    TFuture<FSurfaceResult> Future;
};

UOGWorldSurfaceComponent::UOGWorldSurfaceComponent()
{
    PrimaryComponentTick.bCanEverTick=true;
    PrimaryComponentTick.bStartWithTickEnabled=true;
}
void UOGWorldSurfaceComponent::DiscardStaged()
{
    ++Generation;
    if (Loading) { Loading->CancelHandle(); Loading.Reset(); }
    if (Build) { *Build->Cancellation=true; Build.Reset(); }
    DestroyMeshes(GetOwner(),StagedMeshes); StagedFaces.Reset(); StagedGeometry.Reset(); NextSection=0; bGeometryReady=false;
}
void UOGWorldSurfaceComponent::Release()
{
    if (bClearing) return;
    TGuardValue<bool> Guard(bClearing,true);
    bPublished=bRefreshing=bCanAutoPublish=false;
    auto RetainedSource=MoveTemp(Source);
    DiscardStaged(); DestroyMeshes(GetOwner(),CurrentMeshes); CurrentFaces.Reset();
    Definition=nullptr; RootFrame.Reset(); LocationFrame.Reset(); Snapshot={}; Node={}; RequestedState={}; Failure.Reset();
}
void UOGWorldSurfaceComponent::Fail(const FString& Error)
{
    if (LocationFrame.IsValid()) LocationFrame->bConstructionStaged=true;
    Release(); Failure=Error.IsEmpty()?TEXT("The native surface could not retain its actual source geometry."):Error;
    UE_LOG(LogTemp,Warning,TEXT("Constructed surface: %s"),*Failure);
}
bool UOGWorldSurfaceComponent::ReadSourceAndState(FOGWorldSurfaceState& State,FString& Error)
{
    auto* Core=GetWorld() && GetWorld()->GetGameInstance()?GetWorld()->GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    if (!Core || !Core->IsCoreReady() || !Store || Store->IsWriteTransactionActive() || !RootFrame.IsValid() || !LocationFrame.IsValid() ||
        !RootFrame->IsRegistered() || RootFrame->GetOwner()!=GetOwner() || !RootFrame->GetComponentTransform().IsValid() ||
        !RootFrame->GetComponentScale().Equals(FVector::OneVector))
    { Error=TEXT("The committed World or original native surface frame is unavailable."); return false; }
    auto* Library=UOGDefinitionLibrary::Get(); auto* Actual=Library?Cast<UOGWorldConstructionDefinition>(
        Library->Resolve(UOGWorldConstructionDefinition::SystemId(),Snapshot.Request.DefinitionId)):nullptr;
    TSharedPtr<FJsonObject> Provenance; TUniquePtr<FOGDefinitionConsumerLease> Retained;
    if (!Actual || !Actual->ValidateDefinition(Error) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(*Store,*Actual,Core->GetOptionalPackageHost(),Provenance,Error,&Retained)) return false;
    if (OGSovereigntyJson::Write(Provenance)!=Snapshot.DefinitionProvenanceJson)
    { Error=TEXT("Surface construction source differs from the original canonical revision."); return false; }
    const auto* Archetype=Actual->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;});
    FOGLocationRecord Location; bool Found=false;
    if (!Archetype || !Store->TryReadLocation(Node.LocationId,Found,Location,Error) || !Found ||
        !FOGWorldSurfaceService::Read(*Store,Snapshot.Request.RequestId,Node.LocationId,Core->GetCanonicalWorldTick(),State,Error)) return false;
    FOGWorldSiteGround Ground;
    if (!FOGWorldSurfaceService::ReadGround(*Store,Snapshot.Request.RequestId,Node.LocationId,
        Core->GetCanonicalWorldTick(),Ground,Error)) return false;
    const int64 GeometryTick=FMath::Max(Ground.WorldTick,State.Revision?State.UpdatedWorldTick:Snapshot.CreatedWorldTick);
    if (Ground.Receipt!=Node.GroundReceipt || Ground.RootOffset!=Node.GroundOffset || !Ground.CanRealize())
    { Error=TEXT("The physical support of this surface changed before native activation."); return false; }
    if (Archetype->Surface.Topology==EOGWorldSurfaceTopology::None || Location.ParentLocationId!=Node.ParentLocationId ||
        Location.Kind!=Archetype->LocationKind || Location.bPhysicallyAccessible!=Archetype->bPhysicallyAccessible ||
        Location.CreatedWorldTick!=Snapshot.CreatedWorldTick || Location.LatestGeometryWorldTick!=GeometryTick)
    { Error=TEXT("The Location no longer matches its constructed surface and retained alteration history."); return false; }
    Source=MoveTemp(Retained); Definition=Actual; return true;
}
bool UOGWorldSurfaceComponent::Prepare(const FOGWorldConstructionSnapshot& Construction,const FOGConstructedWorldNode& InNode,
    UOGWorldSimulationLocationComponent* Root,UOGWorldSimulationLocationComponent* Location,FString& Error)
{
    if (!IsInGameThread() || bClearing || !Root || !Location || Location->LocationId!=InNode.LocationId ||
        Root->LocationId!=Construction.Request.ParentLocationId || !InNode.RootLocalTransform.IsValid())
    { Error=TEXT("Surface preparation requires its real canonical and native geographic frames."); return false; }
    Release(); Snapshot.Request=Construction.Request; Snapshot.ReceiptId=Construction.ReceiptId;
    Snapshot.CreatedWorldTick=Construction.CreatedWorldTick; Snapshot.DefinitionProvenanceJson=Construction.DefinitionProvenanceJson;
    Node=InNode; RootFrame=Root; LocationFrame=Location;
    if (!ReadSourceAndState(RequestedState,Error) || !BeginBuild(Error)) { Fail(Error); return false; }
    return true;
}
bool UOGWorldSurfaceComponent::Refresh(FString& Error)
{
    if (IsUnavailable()) { Error=Failure; return false; }
    FOGWorldSurfaceState Actual;
    if (!ReadSourceAndState(Actual,Error)) { Fail(Error); return false; }
    if (Actual.Revision==RequestedState.Revision && Actual.LastReceiptId==RequestedState.LastReceiptId) return true;
    RequestedState=MoveTemp(Actual);
    if (!BeginBuild(Error)) { Fail(Error); return false; }
    return true;
}
bool UOGWorldSurfaceComponent::BeginBuild(FString& Error)
{
    DiscardStaged(); Failure.Reset(); bRefreshing=true;
    if (LocationFrame.IsValid()) LocationFrame->bConstructionStaged=true;
    if (!Definition || !Source || !Source->ValidateResidency(Error)) return false;
    const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;});
    if (!Archetype) { Error=TEXT("The actual source terrain archetype is unavailable."); return false; }
    TArray<FSoftObjectPath> Assets;
    for (const auto& Material:Archetype->Materials)
    { if (!Source->ValidateAsset(Material.ToSoftObjectPath(),Error)) return false; Assets.AddUnique(Material.ToSoftObjectPath()); }
    const uint64 Expected=Generation;
    if (Assets.IsEmpty()) { Error=TEXT("Native surfaces require original installed materials."); return false; }
    auto Handle=UAssetManager::GetStreamableManager().RequestAsyncLoad(Assets,
        FStreamableDelegate::CreateWeakLambda(this,[this,Expected](){AssetsReady(Expected);}));
    if (Generation==Expected) Loading=MoveTemp(Handle);
    else if (Handle) Handle->CancelHandle();
    if (Generation!=Expected || !Loading) { Error=TEXT("Surface material residency could not be established."); return false; }
    return true;
}
void UOGWorldSurfaceComponent::AssetsReady(uint64 Expected)
{
    if (Expected!=Generation || !Definition || !Source) return;
    FString Error;
    if (!Source->ValidateResidency(Error)) { Fail(Error); return; }
    const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;});
    if (!Archetype) { Fail(TEXT("The surface source disappeared during loading.")); return; }
    for (const auto& Material:Archetype->Materials)
        if (!Material.Get() || FSoftObjectPath(Material.Get())!=Material.ToSoftObjectPath() || !Source->ValidateAsset(Material.ToSoftObjectPath(),Error))
        { Fail(Error.IsEmpty()?TEXT("The exact source terrain material did not load."):Error); return; }
    auto Work=MakeShared<FOGWorldSurfaceBuildJob,ESPMode::ThreadSafe>();
    auto Cancel=Work->Cancellation;
    Work->Future=Async(EAsyncExecution::ThreadPool,[Surface=Archetype->Surface,Seed=Snapshot.Request.Seed,
        Transform=Node.RootLocalTransform,Patches=RequestedState.Patches,Cancel]() mutable
    {
        FSurfaceResult Result; FOGWorldSurfaceGeometry Geometry;
        Result.bSucceeded=FOGWorldSurfaceBuilder::Build(Surface,Seed,Transform,Geometry,Result.Error,Cancel.Get()) &&
            FOGWorldSurfaceBuilder::Apply(Patches,Geometry,Result.Error,Cancel.Get()) &&
            FOGWorldSurfaceBuilder::Sections(Surface,Geometry,Result.Sections,Result.Error,Cancel.Get());
        return Result;
    });
    Build=MoveTemp(Work);
}
bool UOGWorldSurfaceComponent::BuildNativeSection(const FOGWorldSurfaceSection& Section,FString& Error)
{
    const uint64 Expected=Generation;
    const auto* Archetype=Definition?Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;}):nullptr;
    if (!Archetype || !Archetype->Materials.IsValidIndex(Section.MaterialSlot) || !RootFrame.IsValid() || !Source ||
        !Source->ValidateResidency(Error)) return false;
    const auto& Material=Archetype->Materials[Section.MaterialSlot];
    if (!Material.Get() || !Source->ValidateAsset(Material.ToSoftObjectPath(),Error)) return false;
    FCollisionResponseTemplate Collision;
    if (!UCollisionProfile::Get() || !UCollisionProfile::Get()->GetProfileTemplate(Archetype->CollisionProfile,Collision))
    { Error=TEXT("Native surface source collision profile is unavailable."); return false; }
    auto* Mesh=NewObject<UProceduralMeshComponent>(GetOwner(),NAME_None,RF_Transient);
    if (!Mesh) { Error=TEXT("Native surface section allocation failed."); return false; }
    StagedMeshes.Add(Mesh); StagedFaces.Add(Section.SourceFaces);
    Mesh->SetMobility(EComponentMobility::Movable); Mesh->SetupAttachment(RootFrame.Get());
    Mesh->SetRelativeTransform(Node.PhysicalFrame()); Mesh->SetVisibility(false); Mesh->SetHiddenInGame(true);
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision); Mesh->SetCanEverAffectNavigation(false);
    // A native section is bounded by the source partition. Its collision is
    // cooked before publication; an outstanding async cook is never "ready".
    Mesh->bUseAsyncCooking=false; Mesh->bUseComplexAsSimpleCollision=true;
    TArray<FLinearColor> Colors; TArray<FProcMeshTangent> Tangents;
    Mesh->CreateMeshSection_LinearColor(0,Section.Vertices,Section.Indices,Section.Normals,Section.UVs,Colors,Tangents,true);
    if (Expected!=Generation) return false;
    Mesh->SetMaterial(0,Material.Get()); GetOwner()->AddInstanceComponent(Mesh); Mesh->RegisterComponent();
    if (Expected!=Generation) return false;
    const auto* Actual=IsValid(Mesh)?Mesh->GetProcMeshSection(0):nullptr;
    if (!IsValid(Mesh) || !Mesh->IsRegistered() || !Actual || Actual->ProcVertexBuffer.Num()!=Section.Vertices.Num() ||
        Actual->ProcIndexBuffer.Num()!=Section.Indices.Num())
    { Error=TEXT("The actual native terrain section did not retain its source topology."); return false; }
    return true;
}
bool UOGWorldSurfaceComponent::IsPrepared() const
{
    return Failure.IsEmpty() && bRefreshing && bGeometryReady && !Build && !Loading && NextSection==StagedGeometry.Num();
}
bool UOGWorldSurfaceComponent::Publish(FString& Error,bool bPublishLocation)
{
    if (!IsPrepared() || !LocationFrame.IsValid() || !LocationFrame->IsRegistered())
    { Error=TEXT("The complete native terrain is not prepared for placement."); return false; }
    const uint64 Expected=Generation;
    FOGWorldSurfaceState Actual;
    if (!ReadSourceAndState(Actual,Error)) return false;
    if (Actual.Revision!=RequestedState.Revision || Actual.LastReceiptId!=RequestedState.LastReceiptId)
    { Error=TEXT("Canonical terrain changed while its native replacement was being prepared."); return false; }
    const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;});
    if (!Archetype || StagedMeshes.Num()!=StagedGeometry.Num() || StagedFaces.Num()!=StagedMeshes.Num()) return false;
    for (int32 I=0;I<StagedMeshes.Num();++I)
    {
        auto* Mesh=StagedMeshes[I].Get();
        if (!IsValid(Mesh) || !Mesh->IsRegistered() || Mesh->GetAttachParent()!=RootFrame.Get() ||
            !Mesh->GetRelativeTransform().Equals(Node.PhysicalFrame()))
        { Error=TEXT("Staged terrain lost its exact native coordinate frame."); return false; }
        Mesh->SetCollisionProfileName(Archetype->CollisionProfile,false);
        if (Expected!=Generation) return false;
        Mesh->SetCanEverAffectNavigation(Archetype->bAffectsNavigation);
        if (Expected!=Generation) return false;
        Mesh->SetVisibility(true); Mesh->SetHiddenInGame(false);
        if (Expected!=Generation) return false;
    }
    auto Old=MoveTemp(CurrentMeshes);
    CurrentMeshes=MoveTemp(StagedMeshes); CurrentFaces=MoveTemp(StagedFaces);
    StagedGeometry.Reset(); NextSection=0; bRefreshing=false; bPublished=bCanAutoPublish=true;
    if (bPublishLocation) LocationFrame->bConstructionStaged=false;
    DestroyMeshes(GetOwner(),Old);
    if (Expected!=Generation) return false;
    return !bPublishLocation || NotifyPublished(Error);
}
bool UOGWorldSurfaceComponent::NotifyPublished(FString& Error)
{
    if (!IsPublished() || !LocationFrame.IsValid() || LocationFrame->bConstructionStaged)
    { Error=TEXT("The complete canonical Location has not been published for native placement."); return false; }
    const uint64 Expected=Generation;
    for (auto& Part:CurrentMeshes)
    {
        if (!IsValid(Part.Get()) || !Part->IsRegistered()) { Error=TEXT("Published terrain was released during native publication."); return false; }
        Part->UpdateOverlaps(); if (Expected!=Generation) return false;
    }
    return true;
}
void UOGWorldSurfaceComponent::TickComponent(float Delta,ELevelTick TickType,FActorComponentTickFunction* Tick)
{
    Super::TickComponent(Delta,TickType,Tick);
    if (!bRefreshing || !Failure.IsEmpty()) return;
    FString Error;
    if (!Source || !Source->ValidateResidency(Error) || !RootFrame.IsValid() || !GetOwner() || GetOwner()->IsActorBeingDestroyed())
    { Fail(Error); return; }
    if (Build)
    {
        if (!Build->Future.IsReady()) return;
        auto Result=Build->Future.Get(); Build.Reset();
        if (!Result.bSucceeded) { Fail(Result.Error); return; }
        StagedGeometry=MoveTemp(Result.Sections); bGeometryReady=true;
    }
    if (!bGeometryReady) return;
    if (MaximumSectionsPerFrame<1 || !FMath::IsFinite(MaximumPreparationMillisecondsPerFrame) || MaximumPreparationMillisecondsPerFrame<=0)
    { Fail(TEXT("Native surface preparation requires a valid operational scheduling budget.")); return; }
    const uint64 Expected=Generation; const double Started=FPlatformTime::Seconds(); int32 Work=0;
    while (NextSection<StagedGeometry.Num() && Work<MaximumSectionsPerFrame &&
        (Work==0 || (FPlatformTime::Seconds()-Started)*1000.0<MaximumPreparationMillisecondsPerFrame))
    {
        const bool Prepared=BuildNativeSection(StagedGeometry[NextSection],Error);
        if (Expected!=Generation) return;
        if (!Prepared) { Fail(Error); return; } ++NextSection; ++Work;
    }
    // Keep every original material resident until all staged sections own their
    // hard references, including materials used only by the last partition.
    if (NextSection==StagedGeometry.Num() && Loading) { Loading->ReleaseHandle(); Loading.Reset(); }
    if (IsPrepared() && bCanAutoPublish)
    {
        if (!Refresh(Error)) return;
        if (Expected!=Generation) return;
        if (!Publish(Error)) Fail(Error);
    }
}
bool UOGWorldSurfaceComponent::ResolveHit(const FHitResult& Hit,FOGEntityId& Location,int32& SourceFace) const
{
    Location={}; SourceFace=INDEX_NONE;
    if (!IsPublished() || !Hit.bBlockingHit || Hit.GetActor()!=GetOwner()) return false;
    const int32 Index=CurrentMeshes.IndexOfByPredicate([&](const auto& P){return P.Get()==Hit.GetComponent();});
    if (Index==INDEX_NONE || !IsValid(CurrentMeshes[Index].Get()) || !CurrentMeshes[Index]->IsRegistered() ||
        !CurrentFaces.IsValidIndex(Index)) return false;
    Location=Node.LocationId;
    if (CurrentFaces[Index].IsValidIndex(Hit.FaceIndex)) SourceFace=CurrentFaces[Index][Hit.FaceIndex];
    return true;
}
bool UOGWorldSurfaceComponent::TracePublishedSurface(const FVector& Start,const FVector& End,FHitResult& OutHit) const
{
    OutHit=FHitResult(); FString Error;
    if (!IsInGameThread() || !IsPublished() || Start.ContainsNaN() || End.ContainsNaN() ||
        !Source || !Source->ValidateResidency(Error) || !LocationFrame.IsValid() ||
        !LocationFrame->IsAvailableForWorldPlacement()) return false;
    FCollisionQueryParams Params(SCENE_QUERY_STAT(OGConstructedSurface),true);
    Params.bReturnFaceIndex=true;
    bool bFound=false;
    for (const auto& Part:CurrentMeshes)
    {
        auto* Mesh=Part.Get(); FHitResult Hit; FOGEntityId Location; int32 SourceFace=INDEX_NONE;
        if (!IsValid(Mesh) || !Mesh->IsRegistered() || !Mesh->K2_IsQueryCollisionEnabled() ||
            !Mesh->LineTraceComponent(Hit,Start,End,Params) || !FMath::IsFinite(Hit.Time) ||
            Hit.ImpactPoint.ContainsNaN() || !ResolveHit(Hit,Location,SourceFace)) continue;
        if (!bFound || Hit.Time<OutHit.Time) { OutHit=Hit; bFound=true; }
    }
    return bFound;
}
void UOGWorldSurfaceComponent::EndPlay(const EEndPlayReason::Type Reason) { Release(); Super::EndPlay(Reason); }
void UOGWorldSurfaceComponent::OnComponentDestroyed(bool bDestroyingHierarchy) { Release(); Super::OnComponentDestroyed(bDestroyingHierarchy); }
