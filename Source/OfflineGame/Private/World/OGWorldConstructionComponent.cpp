#include "World/OGWorldConstructionComponent.h"
#include "World/OGWorldSimulationReceiver.h"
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
    Preparation=EPreparation::None; MeshGroups.Reset(); NextNode=NextFrame=NextMesh=0;
    PrimaryComponentTick.TickInterval=0.1f;
    if (Loading) { Loading->CancelHandle(); Loading.Reset(); }
    auto RetainedSource=MoveTemp(Source);
    const auto ReleasingFrames=MoveTemp(Frames); const auto ReleasingMeshes=MoveTemp(Meshes);
    InstanceLocations.Reset(); ParentFrame.Reset(); Definition=nullptr; Snapshot={};
    // Frames unregister before collision disappears so controlled bodies can
    // persist their last real pose while the location coordinate frame exists.
    const auto DestroyPart=[](UActorComponent* Part)
    {
        if (!IsValid(Part)) return;
        if (auto* Owner=Part->GetOwner()) Owner->RemoveInstanceComponent(Part);
        Part->DestroyComponent();
    };
    for (const auto& Frame:ReleasingFrames) DestroyPart(Frame.Get());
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
    for (const auto& Event:Events)
    {
        if (Event.PrimaryEntity==ConstructionId || Event.RelatedEntities.Contains(ConstructionId) ||
            Event.PrimaryEntity==Snapshot.Request.ParentLocationId ||
            Snapshot.Nodes.ContainsByPredicate([&](const auto& Node){return Node.LocationId==Event.PrimaryEntity || Event.RelatedEntities.Contains(Node.LocationId);}))
        { bRefresh=true; break; }
    }
}
bool UOGWorldConstructionComponent::ReadCanonical(FString& Error)
{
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
    if (!D || !D->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The original operational geographic source is unavailable."); return false; }
    TSharedPtr<FJsonObject> Provenance; TUniquePtr<FOGDefinitionConsumerLease> Retained;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(*Store,*D,Current->GetOptionalPackageHost(),Provenance,Error,&Retained)) return false;
    if (OGSovereigntyJson::Write(Provenance)!=Actual.DefinitionProvenanceJson)
    { Error=TEXT("The installed construction source differs from the original persisted source; no reroll is permitted."); return false; }
    for (const auto& Node:Actual.Nodes)
    {
        FOGLocationRecord Location; const auto* Archetype=D->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;});
        if (!Archetype || !Store->TryReadLocation(Node.LocationId,Found,Location,Error)) return false;
        if (!Found || Location.ParentLocationId!=Node.ParentLocationId || Location.Kind!=Archetype->LocationKind ||
            Location.bPhysicallyAccessible!=Archetype->bPhysicallyAccessible || Location.CreatedWorldTick!=Actual.CreatedWorldTick ||
            Location.LatestGeometryWorldTick!=Actual.CreatedWorldTick)
        { Error=TEXT("Canonical geography changed after construction and requires its actual authored geometry adapter."); return false; }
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
        for (auto* Frame:Existing) if (Frame->IsRegistered())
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
    if (!Root || Root->GetOwner()!=GetOwner() || !Root->GetComponentTransform().IsValid() ||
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
    if (!ReadCanonical(Error)) { Fail(Error); return false; }
    if (!CheckNativePrerequisites(false,Error))
    { ClearNative(); Status=Error; Residency=EOGWorldConstructionResidency::Waiting; bRefresh=true; return false; }
    TArray<FSoftObjectPath> Assets;
    for (const auto& Node:Snapshot.Nodes)
    {
        const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;});
        if (!Archetype || Archetype->Mesh.IsNull()) continue;
        Assets.AddUnique(Archetype->Mesh.ToSoftObjectPath());
        for (const auto& Material:Archetype->Materials) Assets.AddUnique(Material.ToSoftObjectPath());
    }
    for (const auto& Asset:Assets) if (!Source->ValidateAsset(Asset,Error)) { Fail(Error); return false; }
    Residency=EOGWorldConstructionResidency::Loading; const uint64 Generation=LoadGeneration;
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
    if (!ReadCanonical(Error) || !CheckNativePrerequisites(false,Error)) { Fail(Error); return; }
    Preparation=EPreparation::Nodes; Residency=EOGWorldConstructionResidency::Realizing;
    MeshGroups.Reset(); NextNode=NextFrame=NextMesh=0;
    PrimaryComponentTick.TickInterval=0.f;
    // The loading callback only hands off work. Allocating all geometry here
    // would move an entire construction's native cost into one game frame.
}
bool UOGWorldConstructionComponent::PrepareNode(const FOGConstructedWorldNode& Node,FString& Error)
{
    const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;});
    if (!Archetype) { Error=TEXT("The original geographic constituent is absent."); return false; }
    if (!Archetype->Mesh.IsNull())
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
            auto* Mesh=NewObject<UInstancedStaticMeshComponent>(GetOwner(),NAME_None,RF_Transient);
            if (!Mesh) { Error=TEXT("Native geographic instance allocation failed."); return false; }
            Group=Meshes.Add(Mesh); InstanceLocations.AddDefaulted(); MeshGroups.Add(Node.Archetype,Group);
            Mesh->SetMobility(EComponentMobility::Movable); Mesh->SetupAttachment(ParentFrame.Get());
            Mesh->SetRelativeTransform(FTransform::Identity); Mesh->SetVisibility(false); Mesh->SetHiddenInGame(true);
            Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision); Mesh->SetCanEverAffectNavigation(false);
            Mesh->SetStaticMesh(Archetype->Mesh.Get());
            for (int32 I=0;I<Archetype->Materials.Num();++I)
            {
                const auto& Material=Archetype->Materials[I];
                if (!Source->ValidateAsset(Material.ToSoftObjectPath(),Error) || !Material.Get() ||
                    FSoftObjectPath(Material.Get())!=Material.ToSoftObjectPath())
                { if (Error.IsEmpty()) Error=TEXT("The exact actual geographic material did not load."); return false; }
                Mesh->SetMaterial(I,Material.Get());
            }
            GetOwner()->AddInstanceComponent(Mesh);
        }
        const int32 Instance=Meshes[Group]->AddInstance(Archetype->MeshTransform*Node.RootLocalTransform);
        if (Instance!=InstanceLocations[Group].Num())
        { Error=TEXT("Native geographic instances lost their canonical identity mapping."); return false; }
        InstanceLocations[Group].Add(Node.LocationId);
    }
    auto* Frame=NewObject<UOGWorldSimulationLocationComponent>(GetOwner(),NAME_None,RF_Transient);
    if (!Frame) { Error=TEXT("Native geographic coordinate allocation failed."); return false; }
    Frames.Add(Frame); Frame->LocationId=Node.LocationId; Frame->SetMobility(EComponentMobility::Movable);
    Frame->bConstructionStaged=true;
    Frame->SetupAttachment(ParentFrame.Get());
    // Location coordinates are always centimetres; artistic module scale
    // belongs only to its mesh, never to a persisted body's coordinate frame.
    Frame->SetRelativeTransform(FTransform(Node.RootLocalTransform.GetRotation(),Node.RootLocalTransform.GetTranslation(),FVector::OneVector));
    GetOwner()->AddInstanceComponent(Frame);
    return true;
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
            if (NextNode==Snapshot.Nodes.Num()) { Preparation=EPreparation::Frames; continue; }
            if (!Snapshot.Nodes.IsValidIndex(NextNode) || !PrepareNode(Snapshot.Nodes[NextNode],Error))
            { Fail(Error.IsEmpty()?TEXT("Native geographic preparation lost its original node order."):Error); return; }
            if (Generation!=LoadGeneration) return;
            ++NextNode; ++Operations;
        }
        else if (Preparation==EPreparation::Frames)
        {
            if (NextFrame==Frames.Num()) { Preparation=EPreparation::Meshes; continue; }
            auto* Frame=Frames[NextFrame].Get();
            if (!IsValid(Frame)) { Fail(TEXT("A prepared geographic coordinate frame was removed.")); return; }
            Frame->RegisterComponent();
            if (Generation!=LoadGeneration) return;
            if (!Frame->IsRegistered()) { Fail(TEXT("A prepared geographic coordinate frame did not register.")); return; }
            ++NextFrame; ++Operations;
        }
        else if (Preparation==EPreparation::Meshes)
        {
            if (NextMesh==Meshes.Num()) { Preparation=EPreparation::Commit; continue; }
            auto* Mesh=Meshes[NextMesh].Get();
            if (!IsValid(Mesh)) { Fail(TEXT("A prepared geographic mesh was removed.")); return; }
            Mesh->RegisterComponent();
            if (Generation!=LoadGeneration) return;
            if (!Mesh->IsRegistered()) { Fail(TEXT("A prepared geographic mesh did not register.")); return; }
            ++NextMesh; ++Operations;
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
void UOGWorldConstructionComponent::CommitPreparedConstruction(uint64 Expected)
{
    if (Expected!=LoadGeneration) return;
    FString Error;
    if (!ReadCanonical(Error) || !CheckNativePrerequisites(true,Error)) { Fail(Error); return; }
    for (const auto& Pair:MeshGroups)
    {
        const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Pair.Key;});
        auto* Mesh=Meshes[Pair.Value].Get(); Mesh->SetCollisionProfileName(Archetype->CollisionProfile);
        if (Expected!=LoadGeneration) return;
        Mesh->SetCanEverAffectNavigation(Archetype->bAffectsNavigation);
        if (Expected!=LoadGeneration) return;
        Mesh->SetVisibility(true); Mesh->SetHiddenInGame(false);
        if (Expected!=LoadGeneration) return;
    }
    for (const auto& Frame:Frames) Frame->bConstructionStaged=false;
    Preparation=EPreparation::None;
    PrimaryComponentTick.TickInterval=0.1f;
    Residency=Meshes.IsEmpty()?EOGWorldConstructionResidency::SemanticOnly:EOGWorldConstructionResidency::Ready; Status.Reset();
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
            if (!ReadCanonical(Error) || !CheckNativePrerequisites(true,Error)) Fail(Error);
        }
        else if (Residency!=EOGWorldConstructionResidency::Loading) RealizeConstruction(ConstructionId,Error);
    }
    AdvancePreparation();
}
bool UOGWorldConstructionComponent::ResolveHitLocation(const FHitResult& Hit,FOGEntityId& Location) const
{
    Location={}; if (Residency!=EOGWorldConstructionResidency::Ready || !Hit.bBlockingHit || Hit.Item<0) return false;
    if (!IsValid(Hit.GetComponent()) || !Hit.GetComponent()->IsRegistered() || Hit.GetActor()!=GetOwner()) return false;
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
