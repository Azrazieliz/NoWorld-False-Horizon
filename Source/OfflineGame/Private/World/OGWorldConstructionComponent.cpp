#include "World/OGWorldConstructionComponent.h"
#include "World/OGWorldExplorationPoint.h"
#include "OGWorldLandmark.h"
#include "OGWorldCatchment.h"
#include "World/OGPackagedEcologySource.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGEcologyActivity.h"
#include "Engine/World.h"
#include "World/OGWorldSimulationReceiver.h"
#include "World/OGWorldSurfaceComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Engine/CollisionProfile.h"
#include "Engine/StaticMesh.h"
#include "Engine/GameInstance.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInterface.h"
#include "EngineUtils.h"
#include "OGSovereigntyJson.h"

UOGWorldConstructionComponent::UOGWorldConstructionComponent()
{
    PrimaryComponentTick.bCanEverTick=true;
    PrimaryComponentTick.bStartWithTickEnabled=true;
    PrimaryComponentTick.TickInterval=0.1f;
}
void UOGWorldConstructionComponent::BeginPlay()
{
    Super::BeginPlay(); ObserveRuntime(); bRefresh=ConstructionId.IsValid();
}
void UOGWorldConstructionComponent::ObserveRuntime()
{
    auto* Current=GetWorld() && GetWorld()->GetGameInstance()?GetWorld()->GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    if (Core.Get()==Current && ReleaseHandle.IsValid()) return;
    StopObservation(); Core=Current;
    if (Current)
    {
        ReleaseHandle=Current->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::HandleRuntimeRelease);
        EventHandle=Current->OnCanonicalWorldEventsCommitted.AddUObject(this,&ThisClass::HandleEvents);
    }
    if (auto* Library=UOGDefinitionLibrary::Get()) DefinitionHandle=Library->OnDefinitionsChanged.AddUObject(this,&ThisClass::HandleDefinitions);
}
void UOGWorldConstructionComponent::StopObservation()
{
    if (Core.IsValid())
    {
        Core->OnCanonicalRuntimeReleasing.Remove(ReleaseHandle);
        Core->OnCanonicalWorldEventsCommitted.Remove(EventHandle);
    }
    if (auto* Library=UOGDefinitionLibrary::Get()) Library->OnDefinitionsChanged.Remove(DefinitionHandle);
    ReleaseHandle.Reset(); EventHandle.Reset(); DefinitionHandle.Reset(); Core.Reset();
}
void UOGWorldConstructionComponent::ClearNative()
{
    if (bClearing) return;
    TGuardValue<bool> Guard(bClearing,true);
    ++LoadGeneration;
    Preparation=EPreparation::None; MeshGroups.Reset(); NativeNodeIndices.Reset(); SupportIndices.Reset();
    NextNode=NextFrame=NextMesh=NextEcologyNode=0;
    NextLandmarkNode=NextLandmarkReference=0;
    NativeLandmarkNodes.Reset(); LandmarkDefinitions.Reset();
    PrimaryComponentTick.TickInterval=0.1f;
    if (Loading) { Loading->CancelHandle(); Loading.Reset(); }
    auto RetainedSource=MoveTemp(Source);
    const auto ReleasingFrames=MoveTemp(Frames); const auto ReleasingMeshes=MoveTemp(Meshes);
    const auto ReleasingLandmarks=MoveTemp(Landmarks);
    const auto ReleasingSurfaces=MoveTemp(Surfaces);
    const auto ReleasingEcology=MoveTemp(EcologyActors);
    InstanceLocations.Reset(); PreparedInstanceTransforms.Reset(); ParentFrame.Reset(); Definition=nullptr; Snapshot={};
    // Frames unregister before collision disappears so controlled bodies can
    // persist their last real pose while the location coordinate frame exists.
    const auto DestroyPart=[](UActorComponent* Part)
    {
        if (!IsValid(Part)) return;
        if (auto* Owner=Part->GetOwner()) Owner->RemoveInstanceComponent(Part);
        Part->DestroyComponent();
    };
    for (const auto& Point:ReleasingLandmarks) DestroyPart(Point.Get());
    for (const auto& Frame:ReleasingFrames) DestroyPart(Frame.Get());
    for (const auto& Pair:ReleasingEcology) if (IsValid(Pair.Value.Get())) Pair.Value->Destroy();
    for (const auto& Surface:ReleasingSurfaces) DestroyPart(Surface.Get());
    for (const auto& Mesh:ReleasingMeshes) DestroyPart(Mesh.Get());
}
void UOGWorldConstructionComponent::ReleaseConstruction()
{
    bRefresh=false; ClearNative(); Residency=EOGWorldConstructionResidency::Inactive; Status.Reset();
}
void UOGWorldConstructionComponent::Fail(const FString& Detail)
{
    ClearNative(); bRefresh=false; Status=Detail; Residency=EOGWorldConstructionResidency::Unavailable;
    UE_LOG(LogTemp,Warning,TEXT("World construction residency: %s"),*Detail);
}
void UOGWorldConstructionComponent::HandleRuntimeRelease()
{
    ReleaseConstruction(); bRefresh=ConstructionId.IsValid();
}
void UOGWorldConstructionComponent::HandleDefinitions(int64)
{
    // A changed source never rerolls the persisted construction. Refresh will
    // require the exact retained revision and leave incompatible geometry absent.
    bRefresh=ConstructionId.IsValid();
}
void UOGWorldConstructionComponent::HandleEvents(const TArray<FOGWorldEvent>& Events)
{
    if (!ConstructionId.IsValid()) return;
    if (!Events.IsEmpty()) ++InteractionGeneration;
    for (const auto& Event:Events)
    {
        // A character moving through a site, or a harvested population,
        // is not a geometry mutation. Site actors consume their own feeds.
        if (Event.EventType!=TEXT("world.surface_altered") &&
            Event.EventType!=TEXT("world.site_ground_changed") &&
            Event.EventType!=TEXT("world.site_environment_changed") &&
            Event.EventType!=TEXT("world.construction_completed")) continue;
        if (Event.PrimaryEntity==ConstructionId || Event.RelatedEntities.Contains(ConstructionId) ||
            Event.PrimaryEntity==Snapshot.Request.ParentLocationId || NativeNodeIndices.Contains(Event.PrimaryEntity))
        { bRefresh=true; break; }
    }
}
bool UOGWorldConstructionComponent::ReadCanonical(FString& Error,bool* LayoutChanged)
{
    const uint64 Generation=LoadGeneration;
    auto* Current=GetWorld() && GetWorld()->GetGameInstance()?GetWorld()->GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Current?Current->GetWorldStore():nullptr;
    if (!Current || Current!=Core.Get() || !Current->IsCoreReady() || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive())
    { Error=TEXT("The committed World is not ready for native geographic realization."); return false; }
    bool Found=false; FOGWorldConstructionSnapshot Actual;
    if (!FOGWorldConstructionService::Read(*Store,ConstructionId,Current->GetCanonicalWorldTick(),Found,Actual,Error)) return false;
    if (!Found) { Error=TEXT("This geographic construction has not been committed."); return false; }
    if (Snapshot.ReceiptId.IsValid() && Actual.ReceiptId!=Snapshot.ReceiptId)
    { Error=TEXT("Native geography cannot replace a different original construction."); return false; }
    auto* Library=UOGDefinitionLibrary::Get(); auto* D=Library?Cast<UOGWorldConstructionDefinition>(
        Library->Resolve(UOGWorldConstructionDefinition::SystemId(),Actual.Request.DefinitionId)):nullptr;
    const bool bValidDefinition=D && D->ValidateDefinition(Error);
    if (Generation!=LoadGeneration) return false;
    if (!bValidDefinition)
    { if (Error.IsEmpty()) Error=TEXT("The original operational geographic source is unavailable."); return false; }
    TSharedPtr<FJsonObject> Provenance; TUniquePtr<FOGDefinitionConsumerLease> Retained;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(*Store,*D,Current->GetOptionalPackageHost(),Provenance,Error,&Retained)) return false;
    if (Generation!=LoadGeneration) return false;
    if (OGSovereigntyJson::Write(Provenance)!=Actual.DefinitionProvenanceJson)
    { Error=TEXT("The installed construction source differs from the original persisted source; no reroll is permitted."); return false; }
    TSet<FOGEntityId> Unsupported;
    for (auto& Node:Actual.Nodes)
    {
        FOGLocationRecord Location; const auto* Archetype=D->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;});
        if (!Archetype || !Store->TryReadLocation(Node.LocationId,Found,Location,Error)) return false;
        FOGWorldSurfaceState Surface;
        if (Archetype->Surface.Topology!=EOGWorldSurfaceTopology::None &&
            !FOGWorldSurfaceService::Read(*Store,ConstructionId,Node.LocationId,Current->GetCanonicalWorldTick(),Surface,Error)) return false;
        FOGWorldSiteGround Ground;
        if (!FOGWorldSurfaceService::ReadGround(*Store,ConstructionId,Node.LocationId,
            Current->GetCanonicalWorldTick(),Ground,Error)) return false;
        const int64 GeometryTick=FMath::Max(Ground.WorldTick,Surface.Revision?Surface.UpdatedWorldTick:Actual.CreatedWorldTick);
        if (!Found || Location.ParentLocationId!=Node.ParentLocationId || Location.Kind!=Archetype->LocationKind ||
            Location.bPhysicallyAccessible!=(Archetype->bPhysicallyAccessible && Ground.CanRealize()) ||
            Location.CreatedWorldTick!=Actual.CreatedWorldTick ||
            Location.LatestGeometryWorldTick!=GeometryTick)
        { Error=TEXT("Canonical geography changed after construction and requires its actual authored geometry adapter."); return false; }
        if (!Ground.CanRealize()) Unsupported.Add(Node.LocationId);
        Node.GroundOffset=Ground.RootOffset;
        Node.GroundReceipt=Ground.Receipt;
        if (!Node.TerrainObservationJson.IsEmpty())
        {
            FOGSiteEnvironment Terrain;
            if (!OGWorldCatchment::ReadSite(*Store,Node.LocationId,Current->GetCanonicalWorldTick(),Terrain,Error) ||
                Terrain.Construction!=ConstructionId || Terrain.Parent!=Node.ParentLocationId || !Terrain.Receipt.IsValid())
            { if (Error.IsEmpty()) Error=TEXT("Native geography requires its actual sampled terrain state."); return false; }
            Node.TerrainReceipt=Terrain.Receipt;
            Node.CatchmentCurrentRoot=Terrain.CurrentRoot;
        }
        if (!Node.PhysicalFrame().IsValid())
        { Error=TEXT("A displaced geographic frame cannot be represented natively."); return false; }
    }
    // Suppress only these physical frames. The immutable construction and
    // canonical site/population remain present, including during restoration.
    Actual.Nodes.RemoveAll([&](const auto& Node){return Unsupported.Contains(Node.LocationId);});
    if (LayoutChanged)
    {
        *LayoutChanged=Actual.Nodes.Num()!=Snapshot.Nodes.Num();
        for (int32 I=0;I<Actual.Nodes.Num() && !*LayoutChanged;++I)
            *LayoutChanged=Actual.Nodes[I].LocationId!=Snapshot.Nodes[I].LocationId ||
                Actual.Nodes[I].GroundReceipt!=Snapshot.Nodes[I].GroundReceipt ||
                (Actual.Nodes[I].TerrainReceipt!=Snapshot.Nodes[I].TerrainReceipt &&
                 LandmarkDefinitions.Contains(Actual.Nodes[I].Archetype) && !LandmarkDefinitions[Actual.Nodes[I].Archetype].IsEmpty());
    }
    Definition=D; Snapshot=MoveTemp(Actual); Source=MoveTemp(Retained); return true;
}
bool UOGWorldConstructionComponent::CheckNativePrerequisites(bool bAllowOwnFrames,FString& Error)
{
    if (!GetOwner() || GetOwner()->IsActorBeingDestroyed() || !GetWorld() || !Source || !Source->ValidateResidency(Error)) return false;
    UOGWorldSimulationLocationComponent* Root=nullptr; TSet<FOGEntityId> Locations;
    for (const auto& Node:Snapshot.Nodes) Locations.Add(Node.LocationId);
    for (TActorIterator<AActor> It(GetWorld());It;++It)
    {
        if (It->IsActorBeingDestroyed()) continue;
        TArray<UOGWorldSimulationLocationComponent*> Existing; It->GetComponents(Existing);
        for (auto* Frame:Existing) if (IsValid(Frame) && Frame->IsRegistered())
        {
            if (Frame->LocationId==Snapshot.Request.ParentLocationId && Frame->IsAvailableForWorldPlacement())
            {
                if (Root) { Error=TEXT("Native geography has ambiguous actual parent coordinate frames."); return false; }
                Root=Frame;
            }
            if (Locations.Contains(Frame->LocationId) && (!bAllowOwnFrames || !Frames.Contains(Frame)))
            { Error=TEXT("A generated Location is already represented by another native frame."); return false; }
        }
    }
    if (!Root || (bAllowOwnFrames && Root!=ParentFrame.Get()) || Root->GetOwner()!=GetOwner() || !Root->GetComponentTransform().IsValid() ||
        !Root->GetComponentScale().Equals(FVector::OneVector))
    { Error=TEXT("Generated geography requires one actual unscaled parent frame on its owning streamed actor."); return false; }
    ParentFrame=Root; return true;
}
bool UOGWorldConstructionComponent::RealizeConstruction(const FOGEntityId& Request,FString& Error)
{
    if (!IsInGameThread()) { Error=TEXT("Geographic realization requires the active native World thread."); return false; }
    if (bStarting || bClearing) { Error=TEXT("Geographic realization is already being prepared or released."); return false; }
    if (!Request.IsValid()) { Error=TEXT("Native geography requires its actual committed construction identity."); return false; }
    if (MaximumPreparationOperationsPerFrame<1 || !FMath::IsFinite(MaximumPreparationMillisecondsPerFrame) ||
        MaximumPreparationMillisecondsPerFrame<=0.0)
    { Error=TEXT("Native geographic preparation needs a finite positive scheduling budget."); return false; }
    TGuardValue<bool> Guard(bStarting,true); ClearNative(); ConstructionId=Request; ObserveRuntime(); bRefresh=false;
    const uint64 Generation=LoadGeneration;
    const bool bRead=ReadCanonical(Error);
    if (Generation!=LoadGeneration) return false;
    if (!bRead) { Fail(Error); return false; }
    if (!CheckNativePrerequisites(false,Error))
    { ClearNative(); Status=Error; Residency=EOGWorldConstructionResidency::Waiting; bRefresh=true; return false; }
    TArray<FSoftObjectPath> Assets;
    for (const auto& Node:Snapshot.Nodes)
    {
        const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;});
        if (!Archetype) continue;
        if (!Archetype->Mesh.IsNull()) Assets.AddUnique(Archetype->Mesh.ToSoftObjectPath());
        for (const auto& Material:Archetype->Materials) Assets.AddUnique(Material.ToSoftObjectPath());
    }
    for (const auto& Asset:Assets) if (!Source->ValidateAsset(Asset,Error)) { Fail(Error); return false; }
    Residency=EOGWorldConstructionResidency::Loading;
    if (Assets.IsEmpty()) CompleteLoad(Generation);
    else
    {
        auto Handle=UAssetManager::GetStreamableManager().RequestAsyncLoad(Assets,
            FStreamableDelegate::CreateWeakLambda(this,[this,Generation](){CompleteLoad(Generation);}));
        if (Generation==LoadGeneration) Loading=MoveTemp(Handle);
        else if (Handle) Handle->CancelHandle();
    }
    if (Generation!=LoadGeneration)
    { Error=Status.IsEmpty()?TEXT("The geographic source was released while preparing its instances."):Status; return false; }
    if (!Assets.IsEmpty() && !Loading) { Error=TEXT("Native geography could not request its actual installed assets."); Fail(Error); return false; }
    return Residency!=EOGWorldConstructionResidency::Unavailable;
}
void UOGWorldConstructionComponent::CompleteLoad(uint64 Generation)
{
    if (Generation!=LoadGeneration || !Definition || !Source) return;
    FString Error;
    bool LayoutChanged=false;
    const bool bRead=ReadCanonical(Error,&LayoutChanged);
    if (Generation!=LoadGeneration) return;
    if (bRead && LayoutChanged)
    {
        // The outstanding load may not include a newly restored site's
        // resources. Re-enter on the next tick, never inside this callback.
        ClearNative();
        Residency=EOGWorldConstructionResidency::Waiting; bRefresh=true;
        return;
    }
    if (!bRead || !CheckNativePrerequisites(false,Error)) { Fail(Error); return; }
    Preparation=EPreparation::Nodes; Residency=EOGWorldConstructionResidency::Realizing;
    MeshGroups.Reset(); NextNode=NextFrame=NextMesh=NextEcologyNode=0;
    PrimaryComponentTick.TickInterval=0.f;
    // The loading callback only hands off work. Allocating all geometry here
    // would move an entire construction's native cost into one game frame.
}
bool UOGWorldConstructionComponent::PrepareNode(const FOGConstructedWorldNode& Node,FString& Error)
{
    const uint64 Generation=LoadGeneration;
    const auto Location=Node.LocationId;
    const auto Transform=Node.PhysicalFrame();
    int32 SupportIndex=INDEX_NONE;
    auto* Owner=GetOwner();
    const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;});
    if (!Archetype) { Error=TEXT("The original geographic constituent is absent."); return false; }
    if (!LandmarkDefinitions.Contains(Node.Archetype))
    {
        TArray<FOGContentId> Actions;
        auto* Library=UOGDefinitionLibrary::Get();
        for (const auto& Ref:Archetype->OperationalDefinitions)
        {
            if (Ref.System!=UOGWorldExplorationDefinition::SystemId()) continue;
            auto* Verb=Library?Cast<UOGWorldExplorationDefinition>(Library->Resolve(Ref.System,Ref.Id)):nullptr;
            if (!Verb || Generation!=LoadGeneration)
            { Error=TEXT("The retained exploration dependency did not resolve."); return false; }
            if (Verb->IsA<UOGWorldLandmarkDefinition>()) Actions.Add(Ref.Id);
        }
        LandmarkDefinitions.Add(Node.Archetype,MoveTemp(Actions));
    }
    if (!LandmarkDefinitions[Node.Archetype].IsEmpty()) NativeLandmarkNodes.Add(Frames.Num());
    if (!Archetype->Mesh.IsNull() && !Archetype->EcologyDefinitionId.IsValid())
    {
        int32 Group=INDEX_NONE;
        if (const auto* Existing=MeshGroups.Find(Node.Archetype)) Group=*Existing;
        else
        {
            if (!Source->ValidateAsset(Archetype->Mesh.ToSoftObjectPath(),Error) || !Archetype->Mesh.Get() ||
                FSoftObjectPath(Archetype->Mesh.Get())!=Archetype->Mesh.ToSoftObjectPath())
            { if (Error.IsEmpty()) Error=TEXT("The exact actual geographic mesh did not load."); return false; }
            FCollisionResponseTemplate Collision;
            const auto* Profiles=UCollisionProfile::Get();
            if (!Profiles || !Profiles->GetProfileTemplate(Archetype->CollisionProfile,Collision))
            { Error=TEXT("The geographic source's actual collision profile is unavailable."); return false; }
            auto* Mesh=NewObject<UInstancedStaticMeshComponent>(Owner,NAME_None,RF_Transient);
            if (!Mesh) { Error=TEXT("Native geographic instance allocation failed."); return false; }
            Group=Meshes.Add(Mesh); InstanceLocations.AddDefaulted(); PreparedInstanceTransforms.AddDefaulted();
            MeshGroups.Add(Node.Archetype,Group);
            Mesh->SetMobility(EComponentMobility::Movable); Mesh->SetupAttachment(ParentFrame.Get());
            Mesh->SetRelativeTransform(FTransform::Identity); Mesh->SetVisibility(false); Mesh->SetHiddenInGame(true);
            Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision); Mesh->SetCanEverAffectNavigation(false);
            Mesh->SetStaticMesh(Archetype->Mesh.Get());
            if (Generation!=LoadGeneration) return false;
            for (int32 I=0;I<Archetype->Materials.Num();++I)
            {
                const auto& Material=Archetype->Materials[I];
                if (!Source->ValidateAsset(Material.ToSoftObjectPath(),Error) || !Material.Get() ||
                    FSoftObjectPath(Material.Get())!=Material.ToSoftObjectPath())
                { if (Error.IsEmpty()) Error=TEXT("The exact actual geographic material did not load."); return false; }
                Mesh->SetMaterial(I,Material.Get());
                if (Generation!=LoadGeneration) return false;
            }
            Owner->AddInstanceComponent(Mesh);
            if (Generation!=LoadGeneration) return false;
        }
        if (!Meshes.IsValidIndex(Group) || !IsValid(Meshes[Group].Get()) || !InstanceLocations.IsValidIndex(Group) ||
            !PreparedInstanceTransforms.IsValidIndex(Group))
        { Error=TEXT("A staged native mesh disappeared before it could receive its planned instance."); return false; }
        const int32 Instance=Meshes[Group]->AddInstance(Archetype->MeshTransform*Transform);
        if (Generation!=LoadGeneration) return false;
        FTransform NativeTransform;
        if (!IsValid(Meshes[Group].Get()) || Instance!=InstanceLocations[Group].Num() ||
            !Meshes[Group]->GetInstanceTransform(Instance,NativeTransform) || !NativeTransform.IsValid())
        { Error=TEXT("Native geographic instances lost their canonical identity mapping."); return false; }
        InstanceLocations[Group].Add(Location);
        PreparedInstanceTransforms[Group].Add(NativeTransform);
        SupportIndex=Instance;
    }
    auto* Frame=NewObject<UOGWorldSimulationLocationComponent>(Owner,NAME_None,RF_Transient);
    if (!Frame) { Error=TEXT("Native geographic coordinate allocation failed."); return false; }
    if (NativeNodeIndices.Contains(Location)) { Frame->DestroyComponent(); Error=TEXT("Duplicate native geographic identity."); return false; }
    NativeNodeIndices.Add(Location,Frames.Add(Frame)); Frame->LocationId=Location; Frame->SetMobility(EComponentMobility::Movable);
    Frame->bConstructionStaged=true;
    Frame->SetupAttachment(ParentFrame.Get());
    // Location coordinates are always centimetres; artistic module scale
    // belongs only to its mesh, never to a persisted body's coordinate frame.
    Frame->SetRelativeTransform(FTransform(Transform.GetRotation(),Transform.GetTranslation(),FVector::OneVector));
    if (Generation!=LoadGeneration) return false;
    Owner->AddInstanceComponent(Frame);
    if (Generation!=LoadGeneration) return false;
    if (Archetype->Surface.Topology!=EOGWorldSurfaceTopology::None)
    {
        auto* Surface=NewObject<UOGWorldSurfaceComponent>(Owner,NAME_None,RF_Transient);
        if (!Surface) { Error=TEXT("Native terrain adapter allocation failed."); return false; }
        SupportIndex=Surfaces.Add(Surface); Owner->AddInstanceComponent(Surface);
        Surface->MaximumPreparationMillisecondsPerFrame=MaximumPreparationMillisecondsPerFrame;
        Surface->RegisterComponent();
        if (Generation!=LoadGeneration) return false;
        if (!Surface->Prepare(Snapshot,Node,ParentFrame.Get(),Frame,Error)) return false;
    }
    if (Generation!=LoadGeneration) return false;
    SupportIndices.Add(SupportIndex);
    return true;
}
bool UOGWorldConstructionComponent::PrepareEcologyActor(const FOGConstructedWorldNode& Node,FString& Error)
{
    const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;});
    if (!Archetype) return false;
    if (!Archetype->EcologyDefinitionId.IsValid()) return true;
    const uint64 Generation=LoadGeneration;
    auto* World=GetWorld(); auto* Store=Core.IsValid()?Core->GetWorldStore():nullptr;
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Rule=Library?Cast<UOGEcologyHarvestDefinition>(Library->Resolve(
        UOGEcologyHarvestDefinition::SystemId(),Archetype->EcologyDefinitionId)):nullptr;
    FOGEntityId Bound,Construction;
    const FString Original=UOGEcologyHarvestDefinition::ConstructedSourceId(Node.LocationId);
    FCollisionResponseTemplate Collision;
    const auto* Profiles=UCollisionProfile::Get();
    if (!World || !World->IsGameWorld() || !Store || !Rule || !Rule->bAllowConstructedSites ||
        !Rule->ReadExactSite(*Store,Original,Core->GetCanonicalWorldTick(),Bound,Error,&Construction) ||
        Bound!=Node.LocationId || Construction!=Snapshot.Request.RequestId ||
        EcologyActors.Contains(Node.LocationId) || !ParentFrame.IsValid() ||
        Rule->SourceMesh.ToSoftObjectPath()!=Archetype->Mesh.ToSoftObjectPath() ||
        !Source->ValidateAsset(Archetype->Mesh.ToSoftObjectPath(),Error) || !Archetype->Mesh.Get() ||
        !Profiles || !Profiles->GetProfileTemplate(Archetype->CollisionProfile,Collision))
    { if (Error.IsEmpty()) Error=TEXT("Generated ecology lacks its exact canonical and native source."); return false; }
    const FTransform Local=Archetype->MeshTransform*Node.PhysicalFrame();
    const FTransform Pose=Local*ParentFrame->GetComponentTransform();
    if (!Pose.IsValid()) return false;
    TSharedPtr<FJsonObject> Properties; TSharedPtr<FOGEcologyActivity> Activity;
    if (!OGSovereigntyJson::Read(Archetype->PropertiesJson,Properties,Error) ||
        !FOGEcologyActivity::Read(Properties,Activity,Error)) return false;
    if (Activity)
    {
        if (Collision.CollisionEnabled!=ECollisionEnabled::QueryOnly && Collision.CollisionEnabled!=ECollisionEnabled::QueryAndPhysics)
        { Error=TEXT("A mobile ecological source needs a queryable native contact profile."); return false; }
        Activity->Bind(Node,Local);
    }
    auto* Actor=World->SpawnActorDeferred<AOGPackagedEcologySource>(AOGPackagedEcologySource::StaticClass(),
        Pose,GetOwner(),nullptr,ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
    if (!IsValid(Actor)) { Error=TEXT("The original ecological contact actor could not be staged."); return false; }
    if (Generation!=LoadGeneration) { Actor->Destroy(); return false; }
    EcologyActors.Add(Node.LocationId,Actor);
    Actor->ConstructionAuthority=this; Actor->ConstructedLocation=Node.LocationId;
    Actor->Activity=MoveTemp(Activity);
    Actor->bConstructionAffectsNavigation=Archetype->bAffectsNavigation;
    Actor->SourceIdentity=FOGContentId(Original); Actor->HarvestDefinitionId=Archetype->EcologyDefinitionId;
    Actor->SetActorHiddenInGame(true); Actor->SetActorEnableCollision(false);
    auto* Mesh=Actor->SourceMesh.Get();
    if (!IsValid(Mesh)) return false;
    Mesh->SetMobility(EComponentMobility::Movable); Mesh->SetCanEverAffectNavigation(false);
    Mesh->SetStaticMesh(Archetype->Mesh.Get()); Mesh->SetCollisionProfileName(Archetype->CollisionProfile,false);
    if (Actor->Activity && Mesh->GetCollisionResponseToChannel(ECC_Visibility)!=ECR_Block)
    { Error=TEXT("An ecological activity must support actual survey and collection hits."); return false; }
    for (int32 I=0;I<Archetype->Materials.Num();++I)
    {
        if (Generation!=LoadGeneration || !IsValid(Actor) || !IsValid(Mesh)) return false;
        const auto& Material=Archetype->Materials[I];
        if (!Source->ValidateAsset(Material.ToSoftObjectPath(),Error) || !Material.Get() ||
            FSoftObjectPath(Material.Get())!=Material.ToSoftObjectPath()) return false;
        Mesh->SetMaterial(I,Material.Get());
    }
    if (Generation!=LoadGeneration || !IsValid(Actor)) return false;
    Actor->FinishSpawning(Pose);
    if (Generation!=LoadGeneration || !IsValid(Actor) || !IsValid(Mesh) || !Mesh->IsRegistered() ||
        !Actor->AttachToComponent(ParentFrame.Get(),FAttachmentTransformRules::KeepWorldTransform)) return false;
    Actor->SetActorRelativeTransform(Local);
    return Generation==LoadGeneration && IsValid(Actor) && Mesh->GetRelativeTransform().Equals(Local);
}

bool UOGWorldConstructionComponent::OwnsRealizedEcologySource(const AOGPackagedEcologySource* Actor,
    const FOGEntityId& Location) const
{
    if (!IsInGameThread() || bClearing || Residency!=EOGWorldConstructionResidency::Ready ||
        !IsValid(Actor) || Actor->IsActorBeingDestroyed() || !Source || !Definition || !ParentFrame.IsValid() ||
        !ParentFrame->IsAvailableForWorldPlacement() || !Actor->SourceMesh || !Actor->SourceMesh->IsRegistered() ||
        Actor->GetOwner()!=GetOwner() || Actor->GetConstructionAuthority()!=this ||
        Actor->GetConstructedLocation()!=Location || Actor->SourceIdentity.ToString()!=
            UOGEcologyHarvestDefinition::ConstructedSourceId(Location)) return false;
    const auto* Entry=EcologyActors.Find(Location); FString Error;
    if (!Entry || Entry->Get()!=Actor || !Source->ValidateResidency(Error)) return false;
    const auto* NodeIndex=NativeNodeIndices.Find(Location);
    if (!NodeIndex) return false;
    const int32 Index=*NodeIndex;
    if (!Snapshot.Nodes.IsValidIndex(Index) || !Frames.IsValidIndex(Index) || !IsValid(Frames[Index].Get()) ||
        !Frames[Index]->IsAvailableForWorldPlacement()) return false;
    const auto& Node=Snapshot.Nodes[Index];
    if (Node.LocationId!=Location || Frames[Index]->LocationId!=Location) return false;
    const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;});
    return Archetype && Archetype->EcologyDefinitionId.IsValid() &&
        Actor->HarvestDefinitionId==Archetype->EcologyDefinitionId &&
        Actor->SourceMesh->GetStaticMesh()==Archetype->Mesh.Get() &&
        Actor->SourceMesh->GetAttachParent()==ParentFrame.Get() &&
        (Actor->Activity ?
            Actor->Activity->Owns(Node,Archetype->MeshTransform*Node.PhysicalFrame(),Actor->SourceMesh->GetRelativeTransform()) :
            Actor->SourceMesh->GetRelativeTransform().Equals(Archetype->MeshTransform*Node.PhysicalFrame()));
}

void UOGWorldConstructionComponent::AdvancePreparation()
{
    if (Preparation==EPreparation::None || Residency!=EOGWorldConstructionResidency::Realizing) return;
    FString Error;
    if (!Source || !Source->ValidateResidency(Error) || !Definition || !ParentFrame.IsValid() ||
        !ParentFrame->IsRegistered() || !ParentFrame->IsAvailableForWorldPlacement() || !GetOwner() ||
        ParentFrame->GetOwner()!=GetOwner() || GetOwner()->IsActorBeingDestroyed() ||
        !ParentFrame->GetComponentTransform().IsValid() || !ParentFrame->GetComponentScale().Equals(FVector::OneVector))
    { Fail(Error.IsEmpty()?TEXT("The actual parent frame or source was released while preparing geography."):Error); return; }
    if (MaximumPreparationOperationsPerFrame<1 || !FMath::IsFinite(MaximumPreparationMillisecondsPerFrame) ||
        MaximumPreparationMillisecondsPerFrame<=0.0)
    { Fail(TEXT("Native geographic preparation lost its valid scheduling budget.")); return; }
    const uint64 Generation=LoadGeneration;
    const double Started=FPlatformTime::Seconds(); int32 Operations=0;
    while (Operations<MaximumPreparationOperationsPerFrame &&
        (Operations==0 || (FPlatformTime::Seconds()-Started)*1000.0<MaximumPreparationMillisecondsPerFrame))
    {
        if (Preparation==EPreparation::Nodes)
        {
            // Admit one outstanding terrain build per construction. This
            // bounds worker input residency without limiting the World graph.
            if (!Surfaces.IsEmpty())
            {
                const auto& Surface=Surfaces.Last();
                if (!IsValid(Surface.Get()) || Surface->IsUnavailable())
                { Fail(IsValid(Surface.Get())?Surface->GetFailure():TEXT("A staged native surface was released.")); return; }
                if (!Surface->IsPrepared()) return;
            }
            if (NextNode==Snapshot.Nodes.Num()) { Preparation=EPreparation::Frames; continue; }
            if (!Snapshot.Nodes.IsValidIndex(NextNode)) { Fail(TEXT("Native geographic preparation lost its original node order.")); return; }
            const bool Prepared=PrepareNode(Snapshot.Nodes[NextNode],Error);
            if (Generation!=LoadGeneration) return;
            if (!Prepared) { Fail(Error.IsEmpty()?TEXT("Native geographic node preparation failed."):Error); return; }
            ++NextNode; ++Operations;
        }
        else if (Preparation==EPreparation::Frames)
        {
            if (NextFrame==Frames.Num()) { Preparation=EPreparation::Meshes; continue; }
            auto* Frame=Frames[NextFrame].Get();
            if (!IsValid(Frame)) { Fail(TEXT("A prepared geographic coordinate frame was removed.")); return; }
            Frame->RegisterComponent();
            if (Generation!=LoadGeneration) return;
            if (!IsValid(Frame) || !Frame->IsRegistered()) { Fail(TEXT("A prepared geographic coordinate frame did not register.")); return; }
            ++NextFrame; ++Operations;
        }
        else if (Preparation==EPreparation::Meshes)
        {
            if (NextMesh==Meshes.Num()) { Preparation=EPreparation::Landmarks; continue; }
            auto* Mesh=Meshes[NextMesh].Get();
            if (!IsValid(Mesh)) { Fail(TEXT("A prepared geographic mesh was removed.")); return; }
            Mesh->RegisterComponent();
            if (Generation!=LoadGeneration) return;
            if (!IsValid(Mesh) || !Mesh->IsRegistered()) { Fail(TEXT("A prepared geographic mesh did not register.")); return; }
            ++NextMesh; ++Operations;
        }
        else if (Preparation==EPreparation::Landmarks)
        {
            if (NextLandmarkNode==NativeLandmarkNodes.Num()) { Preparation=EPreparation::EcologyActors; continue; }
            const bool Prepared=PrepareLandmarkStep(Error);
            if (Generation!=LoadGeneration) return;
            if (!Prepared) { Fail(Error.IsEmpty()?TEXT("The physical landmark could not be prepared."):Error); return; }
            ++Operations;
        }
        else if (Preparation==EPreparation::EcologyActors)
        {
            if (NextEcologyNode==Snapshot.Nodes.Num()) { Preparation=EPreparation::Commit; continue; }
            if (!Snapshot.Nodes.IsValidIndex(NextEcologyNode)) { Fail(TEXT("Ecological preparation lost its geographic node.")); return; }
            const bool Prepared=PrepareEcologyActor(Snapshot.Nodes[NextEcologyNode],Error);
            if (Generation!=LoadGeneration) return;
            if (!Prepared) { Fail(Error.IsEmpty()?TEXT("Ecological native preparation failed."):Error); return; }
            ++NextEcologyNode; ++Operations;
        }
        else if (Preparation==EPreparation::Commit)
        {
            // Native collision/navigation activation is still indivisible.
            // Never expose partial terrain as a completed placement surface.
            CommitPreparedConstruction(Generation); return;
        }
        else return;
    }
}
bool UOGWorldConstructionComponent::ValidatePreparedComponents(FString& Error) const
{
    Error=TEXT("Staged geography lost its registered native parts or canonical instance mapping.");
    const auto* Root=ParentFrame.Get();
    if (!Root || Frames.Num()!=Snapshot.Nodes.Num() || MeshGroups.Num()!=Meshes.Num() ||
        InstanceLocations.Num()!=Meshes.Num() || PreparedInstanceTransforms.Num()!=Meshes.Num()) return false;
    for (int32 Group=0;Group<Meshes.Num();++Group)
    {
        const auto* Mesh=Meshes[Group].Get();
        if (!IsValid(Mesh) || !Mesh->IsRegistered() || Mesh->GetAttachParent()!=Root || Mesh->GetOwner()!=GetOwner() ||
            !Mesh->GetRelativeTransform().Equals(FTransform::Identity) || Mesh->GetInstanceCount()!=InstanceLocations[Group].Num() ||
            PreparedInstanceTransforms[Group].Num()!=InstanceLocations[Group].Num()) return false;
    }
    TMap<FName,const FOGWorldConstructionArchetype*> Archetypes;
    for (const auto& Archetype:Definition->Archetypes) Archetypes.Add(Archetype.Key,&Archetype);
    TArray<int32> InstanceCursors; InstanceCursors.SetNumZeroed(Meshes.Num());
    int32 EcologyCount=0;
    for (int32 Index=0;Index<Snapshot.Nodes.Num();++Index)
    {
        const auto& Node=Snapshot.Nodes[Index]; const auto* Frame=Frames[Index].Get();
        const auto* NodeIndex=NativeNodeIndices.Find(Node.LocationId);
        if (!NodeIndex || *NodeIndex!=Index) return false;
        const FTransform Local(Node.RootLocalTransform.GetRotation(),Node.PhysicalFrame().GetTranslation(),FVector::OneVector);
        if (!IsValid(Frame) || !Frame->IsRegistered() || !Frame->bConstructionStaged || Frame->GetAttachParent()!=Root ||
            Frame->GetOwner()!=GetOwner() || Frame->LocationId!=Node.LocationId || !Frame->GetRelativeTransform().Equals(Local)) return false;
        const auto* Archetype=Archetypes.FindRef(Node.Archetype);
        if (!Archetype) return false;
        if (Archetype->EcologyDefinitionId.IsValid())
        {
            ++EcologyCount;
            const auto* Entry=EcologyActors.Find(Node.LocationId);
            const auto* Actor=Entry?Entry->Get():nullptr;
            if (!IsValid(Actor) || Actor->GetConstructionAuthority()!=this || Actor->GetConstructedLocation()!=Node.LocationId ||
                Actor->HarvestDefinitionId!=Archetype->EcologyDefinitionId || Actor->GetActorEnableCollision() ||
                !Actor->SourceMesh || !Actor->SourceMesh->IsRegistered() || Actor->SourceMesh->GetStaticMesh()!=Archetype->Mesh.Get() ||
                Actor->SourceMesh->GetAttachParent()!=Root ||
                !Actor->SourceMesh->GetRelativeTransform().Equals(Archetype->MeshTransform*Node.PhysicalFrame())) return false;
            continue;
        }
        if (Archetype->Mesh.IsNull()) continue;
        const auto* Group=MeshGroups.Find(Node.Archetype);
        if (!Group || !Meshes.IsValidIndex(*Group) || Meshes[*Group]->GetStaticMesh()!=Archetype->Mesh.Get()) return false;
        const int32 Instance=InstanceCursors[*Group]++;
        FTransform NativeTransform;
        if (!InstanceLocations[*Group].IsValidIndex(Instance) || InstanceLocations[*Group][Instance]!=Node.LocationId ||
            !Meshes[*Group]->GetInstanceTransform(Instance,NativeTransform) ||
            !NativeTransform.Equals(PreparedInstanceTransforms[*Group][Instance])) return false;
    }
    if (EcologyCount!=EcologyActors.Num() || NativeNodeIndices.Num()!=Snapshot.Nodes.Num() ||
        SupportIndices.Num()!=Snapshot.Nodes.Num()) return false;
    for (const auto& Point:Landmarks)
        if (!IsValid(Point.Get()) || !OwnsLandmark(*Point.Get(),false)) return false;
    for (int32 Group=0;Group<Meshes.Num();++Group)
        if (InstanceCursors[Group]==0 || InstanceCursors[Group]!=InstanceLocations[Group].Num()) return false;
    Error.Reset(); return true;
}
void UOGWorldConstructionComponent::CommitPreparedConstruction(uint64 Expected)
{
    if (Expected!=LoadGeneration) return;
    FString Error;
    bRefresh=false;
    bool LayoutChanged=false;
    const bool bRead=ReadCanonical(Error,&LayoutChanged);
    if (Expected!=LoadGeneration) return;
    if (bRead && LayoutChanged)
    {
        const auto Request=ConstructionId;
        RealizeConstruction(Request,Error);
        return;
    }
    if (!bRead || !CheckNativePrerequisites(true,Error) || !ValidatePreparedComponents(Error)) { Fail(Error); return; }
    for (const auto& Surface:Surfaces)
    {
        if (!IsValid(Surface.Get()) || !Surface->IsPrepared())
        { Fail(IsValid(Surface.Get())?Surface->GetFailure():TEXT("A prepared native surface was released.")); return; }
        if (!Surface->Publish(Error,false)) { if (Expected==LoadGeneration) Fail(Error); return; }
        if (Expected!=LoadGeneration) return;
    }
    for (const auto& Pair:MeshGroups)
    {
        const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Pair.Key;});
        auto* Mesh=Meshes[Pair.Value].Get();
        const auto IsStillRegistered=[&](){return IsValid(Mesh) && Mesh->IsRegistered();};
        if (!Archetype || !IsStillRegistered()) { Fail(TEXT("A prepared geographic mesh changed before activation.")); return; }
        // Hold overlap notifications until frames and hit mappings have been published together.
        Mesh->SetCollisionProfileName(Archetype->CollisionProfile,false);
        if (Expected!=LoadGeneration) return;
        if (!IsStillRegistered()) { Fail(TEXT("A prepared geographic mesh changed during activation.")); return; }
        Mesh->SetCanEverAffectNavigation(Archetype->bAffectsNavigation);
        if (Expected!=LoadGeneration) return;
        if (!IsStillRegistered()) { Fail(TEXT("A prepared geographic mesh changed during activation.")); return; }
        Mesh->SetVisibility(true);
        if (Expected!=LoadGeneration) return;
        if (!IsStillRegistered()) { Fail(TEXT("A prepared geographic mesh changed during activation.")); return; }
        Mesh->SetHiddenInGame(false);
        if (Expected!=LoadGeneration) return;
    }
    if (bRefresh)
    {
        bRefresh=false;
        const bool bReadAfterActivation=ReadCanonical(Error,&LayoutChanged);
        if (Expected!=LoadGeneration) return;
        if (bReadAfterActivation && LayoutChanged)
        {
            ClearNative();
            Residency=EOGWorldConstructionResidency::Waiting; bRefresh=true;
            return;
        }
        if (!bReadAfterActivation || bRefresh) { Fail(Error.IsEmpty()?TEXT("Canonical geography changed during activation."):Error); return; }
    }
    if (!CheckNativePrerequisites(true,Error) || !ValidatePreparedComponents(Error)) { Fail(Error); return; }
    for (const auto& Frame:Frames) Frame->bConstructionStaged=false;
    PreparedInstanceTransforms.Reset();
    Preparation=EPreparation::None;
    PrimaryComponentTick.TickInterval=0.1f;
    Residency=Meshes.IsEmpty() && Surfaces.IsEmpty() && EcologyActors.IsEmpty()?
        EOGWorldConstructionResidency::SemanticOnly:EOGWorldConstructionResidency::Ready; Status.Reset();
    // Staged source Actors now observe their admitted frame and source lease;
    // their existing canonical population consumer controls actual collision,
    // appearance and navigation rather than treating vacancy as scenery.
    for (const auto& Surface:Surfaces)
    {
        if (!Surface->NotifyPublished(Error)) { if (Expected==LoadGeneration) Fail(Error); return; }
        if (Expected!=LoadGeneration) return;
    }
    for (int32 Group=0;Group<Meshes.Num();++Group)
    {
        auto* Mesh=Meshes[Group].Get();
        if (!IsValid(Mesh) || !Mesh->IsRegistered()) { Fail(TEXT("A published geographic mesh was removed during overlap notification.")); return; }
        Mesh->UpdateOverlaps();
        if (Expected!=LoadGeneration) return;
        if (!IsValid(Mesh) || !Mesh->IsRegistered())
        { Fail(TEXT("A published geographic mesh was removed by its overlap notification.")); return; }
    }
    // A landmark is never a placement surface. Publish its pawn overlap
    // only after the actual source geometry and its frame are both live.
    for (int32 I=0;I<Landmarks.Num();++I)
    {
        auto* Point=Landmarks[I].Get();
        if (!IsValid(Point) || !Point->IsRegistered()) { Fail(TEXT("A native landmark was released before activation.")); return; }
        Point->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        if (Expected!=LoadGeneration) return;
        if (!IsValid(Point) || !Point->IsRegistered()) { Fail(TEXT("A landmark lost its admitted query volume.")); return; }
        Point->SetGenerateOverlapEvents(true);
        if (Expected!=LoadGeneration) return;
        if (!IsValid(Point) || !Point->IsRegistered()) { Fail(TEXT("A landmark lost its registered contact.")); return; }
        Point->UpdateOverlaps();
        if (Expected!=LoadGeneration) return;
        if (!IsValid(Point) || !Point->IsRegistered()) { Fail(TEXT("A landmark was removed during overlap notification.")); return; }
    }
}
void UOGWorldConstructionComponent::TickComponent(float Delta,ELevelTick TickType,FActorComponentTickFunction* Tick)
{
    Super::TickComponent(Delta,TickType,Tick);
    if (!ConstructionId.IsValid()) return;
    ObserveRuntime(); auto* Store=Core.IsValid()?Core->GetWorldStore():nullptr;
    if (!Core.IsValid() || !Core->IsCoreReady() || !Store || Store->IsWriteTransactionActive()) return;
    if (bRefresh)
    {
        bRefresh=false; FString Error;
        if (Residency==EOGWorldConstructionResidency::Ready || Residency==EOGWorldConstructionResidency::SemanticOnly ||
            Residency==EOGWorldConstructionResidency::Realizing)
        {
            const uint64 Generation=LoadGeneration;
            bool LayoutChanged=false;
            const bool bRead=ReadCanonical(Error,&LayoutChanged);
            if (Generation!=LoadGeneration) return;
            if (bRead && LayoutChanged)
            {
                // Location frame retirement invokes the existing canonical body
                // handoff before collision, native ecology and nav are rebuilt.
                const auto Request=ConstructionId;
                RealizeConstruction(Request,Error);
                return;
            }
            if (!bRead || !CheckNativePrerequisites(true,Error)) Fail(Error);
            else for (const auto& Surface:Surfaces)
            {
                if (!IsValid(Surface.Get()) || !Surface->Refresh(Error))
                { if (Generation==LoadGeneration) Fail(Error); break; }
                if (Generation!=LoadGeneration) return;
            }
        }
        else if (Residency!=EOGWorldConstructionResidency::Loading) RealizeConstruction(ConstructionId,Error);
    }
    AdvancePreparation();
    for (const auto& Surface:Surfaces)
        if (!IsValid(Surface.Get()) || Surface->IsUnavailable())
        { const FString Error=IsValid(Surface.Get())?Surface->GetFailure():TEXT("A native constructed surface was released."); Fail(Error); return; }
}
bool UOGWorldConstructionComponent::ResolveHitLocation(const FHitResult& Hit,FOGEntityId& Location) const
{
    Location={}; if (Residency!=EOGWorldConstructionResidency::Ready || !Hit.bBlockingHit) return false;
    if (!IsValid(Hit.GetComponent()) || !Hit.GetComponent()->IsRegistered()) return false;
    if (const auto* Actor=Cast<AOGPackagedEcologySource>(Hit.GetActor()))
    {
        const auto& Site=Actor->GetConstructedLocation();
        if (Hit.GetComponent()==Actor->SourceMesh.Get() && Actor->GetActorEnableCollision() && OwnsRealizedEcologySource(Actor,Site))
        { Location=Site; return true; }
        return false;
    }
    if (Hit.GetActor()!=GetOwner()) return false;
    for (const auto& Surface:Surfaces)
    { int32 Face=INDEX_NONE; if (IsValid(Surface.Get()) && Surface->ResolveHit(Hit,Location,Face)) return true; }
    if (Hit.Item<0) return false;
    const int32 Group=Meshes.IndexOfByPredicate([&](const auto& Mesh){return Mesh.Get()==Hit.GetComponent();});
    if (Group==INDEX_NONE || !InstanceLocations.IsValidIndex(Group) || !InstanceLocations[Group].IsValidIndex(Hit.Item)) return false;
    Location=InstanceLocations[Group][Hit.Item]; return true;
}
void UOGWorldConstructionComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    ReleaseConstruction(); StopObservation(); Super::EndPlay(Reason);
}
void UOGWorldConstructionComponent::OnComponentDestroyed(bool bDestroyingHierarchy)
{
    ReleaseConstruction(); StopObservation(); Super::OnComponentDestroyed(bDestroyingHierarchy);
}
