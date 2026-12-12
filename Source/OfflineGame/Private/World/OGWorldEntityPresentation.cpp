#include "World/OGWorldEntityPresentation.h"
#include "World/OGWorldSimulationReceiver.h"
#include "World/OGCivilizationDevelopmentDefinition.h"
#include "World/OGCivilizationLogisticsService.h"
#include "World/OGOperationalFacilityDefinition.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGEcologySourceState.h"
#include "World/OGPackagedEcologySource.h"
#include "World/OGPackagedWorldSubsystem.h"
#include "World/OGProjectService.h"
#include "World/OGStrategicRuleExecution.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/AssetManager.h"
#include "Engine/CollisionProfile.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "Misc/ScopeExit.h"
#include "OGSovereigntyJson.h"

namespace
{
bool Reject(FString& Error,const TCHAR* Message) { Error=Message; return false; }
bool ReadChild(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,TSharedPtr<FJsonObject>& Out)
{
    const TSharedPtr<FJsonObject>* Child=nullptr;
    if (!Object || !Object->TryGetObjectField(Key,Child) || !Child || !*Child) return false;
    Out=*Child; return true;
}
}

UOGWorldEntityPresentationComponent::UOGWorldEntityPresentationComponent()
{
    PrimaryComponentTick.bCanEverTick=true;
    PrimaryComponentTick.TickInterval=.1f;
}
void UOGWorldEntityPresentationComponent::BeginPlay()
{
    Super::BeginPlay();
    if (auto* Library=UOGDefinitionLibrary::Get())
        DefinitionsHandle=Library->OnDefinitionsChanged.AddUObject(this,&ThisClass::DefinitionsChanged);
    ObserveRuntime(); Refresh();
}
void UOGWorldEntityPresentationComponent::TickComponent(float Delta,ELevelTick TickType,FActorComponentTickFunction* Tick)
{
    Super::TickComponent(Delta,TickType,Tick); ObserveRuntime();
    if (bPublished && (!Frame.IsValid() || !Frame->IsAvailableForWorldPlacement() ||
        !Frame->GetComponentTransform().Equals(AcceptedFrameTransform)))
    { bDirty=true; Withdraw(); }
    if (bDirty && !Loading.IsValid()) Refresh();
}
void UOGWorldEntityPresentationComponent::ObserveRuntime()
{
    auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    auto* Current=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    if (Current==Core.Get()) return;
    if (SubjectFeed) SubjectFeed->Remove(SubjectHandle);
    if (LocationFeed) LocationFeed->Remove(LocationHandle);
    SubjectFeed.Reset(); LocationFeed.Reset();
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.Remove(ReleaseHandle);
    Release(); Core=Current; bDirty=true;
    if (Current)
    {
        ReleaseHandle=Current->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::ReleaseWorld);
        if (SubjectId.IsValid())
        {
            SubjectFeed=Current->GetEntityEventFeed(SubjectId);
            SubjectHandle=SubjectFeed->AddUObject(this,&ThisClass::Observe);
        }
        if (LocationId.IsValid() && LocationId!=SubjectId)
        {
            LocationFeed=Current->GetEntityEventFeed(LocationId);
            LocationHandle=LocationFeed->AddUObject(this,&ThisClass::Observe);
        }
    }
}
void UOGWorldEntityPresentationComponent::Observe(const TArray<FOGWorldEvent>&)
{
    bDirty=true;
    // The old collision cannot stand in for the just-committed physical state.
    // Withdrawal is immediate; source streaming and activation remain deferred.
    ++Generation;
    if (Loading) { Loading->CancelHandle(); Loading.Reset(); }
    Withdraw();
}
void UOGWorldEntityPresentationComponent::DefinitionsChanged(int64)
{
    Release(); bDirty=true;
}
void UOGWorldEntityPresentationComponent::ReleaseWorld()
{
    Release(); bDirty=true;
}
void UOGWorldEntityPresentationComponent::Withdraw()
{
    bPublished=false;
    if (Mesh.IsValid())
    {
        Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Mesh->SetCanEverAffectNavigation(false);
        Mesh->SetVisibility(false,true);
    }
}
void UOGWorldEntityPresentationComponent::Release()
{
    ++Generation;
    if (Loading) { Loading->CancelHandle(); Loading.Reset(); }
    auto Retained=MoveTemp(Consumer); Definition=nullptr;
    Withdraw();
    if (Mesh.IsValid() && Retained)
    {
        Mesh->EmptyOverrideMaterials(); Mesh->SetStaticMesh(nullptr);
    }
    Frame.Reset();
    SelectedVariant=NAME_None; SourceStamp.Reset(); StateStamp.Reset();
}
void UOGWorldEntityPresentationComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    if (auto* Library=UOGDefinitionLibrary::Get()) Library->OnDefinitionsChanged.Remove(DefinitionsHandle);
    if (SubjectFeed) SubjectFeed->Remove(SubjectHandle);
    if (LocationFeed) LocationFeed->Remove(LocationHandle);
    SubjectFeed.Reset(); LocationFeed.Reset();
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.Remove(ReleaseHandle);
    Release(); Core.Reset(); Super::EndPlay(Reason);
}
void UOGWorldEntityPresentationComponent::OnComponentDestroyed(bool bDestroyingHierarchy)
{
    Release(); Super::OnComponentDestroyed(bDestroyingHierarchy);
}
bool UOGWorldEntityPresentationComponent::OwnsEcologySource(const FOGContentId& Source,
    const FOGContentId& Rule,const FOGEntityId& Location) const
{
    return Definition && Consumer && Definition->Source==EOGWorldEntityPresentationSource::Ecology &&
        Definition->CanonicalDefinition.Id==Rule && EcologySourceIdentity==Source && LocationId==Location &&
        SubjectId==FOGEcologySourceState::SourceId(Source.ToString());
}
bool UOGWorldEntityPresentationComponent::ResolveNative(FString& Error)
{
    if (!GetOwner() || GetOwner()->IsActorBeingDestroyed() || MeshComponentName.IsNone() ||
        !SubjectId.IsValid() || !LocationId.IsValid())
        return Reject(Error,TEXT("World appearance requires its actual entity, Location and authored native mesh component."));
    TArray<UStaticMeshComponent*> Meshes; GetOwner()->GetComponents(Meshes);
    UStaticMeshComponent* Target=nullptr;
    for (auto* Candidate:Meshes)
        if (IsValid(Candidate) && Candidate->GetFName()==MeshComponentName && Candidate->IsRegistered())
        {
            if (Target) return Reject(Error,TEXT("Native World appearance has an ambiguous authored mesh."));
            Target=Candidate;
        }
    if (!Target) return Reject(Error,TEXT("The authored native World mesh is not resident."));
    TArray<UOGWorldEntityPresentationComponent*> Owners; GetOwner()->GetComponents(Owners);
    for (const auto* Other:Owners)
        if (Other!=this && Other->MeshComponentName==MeshComponentName && Other->IsRegistered())
            return Reject(Error,TEXT("A native World mesh cannot have two appearance writers."));
    if (Mesh.Get()!=Target) { Withdraw(); Mesh=Target; Withdraw(); }
    UOGWorldSimulationLocationComponent* ActualFrame=nullptr;
    if (!UOGWorldSimulationReceiver::ResolvePhysicalLocationFrame(*GetOwner(),LocationId,ActualFrame,Error)) return false;
    Frame=ActualFrame; return true;
}

bool UOGWorldEntityPresentationComponent::ReadProjection(FString& State,FName& Variant,FString& Error)
{
    State.Reset(); Variant=NAME_None;
    const uint64 Expected=Generation;
    auto* Current=Core.Get(); auto* Store=Current?Current->GetWorldStore():nullptr;
    auto* Library=UOGDefinitionLibrary::Get();
    if (!Current || !Current->IsCoreReady() || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive() ||
        !Definition || !Consumer || !Consumer->ValidateResidency(Error) || !Library)
        return Reject(Error,TEXT("World appearance requires the actual committed World and retained source."));
    const int64 Tick=Current->GetCanonicalWorldTick(); bool Found=false;
    FOGLocationRecord Location;
    if (!Store->TryReadLocation(LocationId,Found,Location,Error)) return false;
    if (!Found || !Location.bPhysicallyAccessible || Location.CreatedWorldTick>Tick || Location.LatestGeometryWorldTick>Tick)
        return Reject(Error,TEXT("The exact physical Location is unavailable at the canonical boundary."));
    auto Facts=MakeShared<FJsonObject>(); auto Place=MakeShared<FJsonObject>();
    Place->SetStringField(TEXT("location_id"),LocationId.ToString());
    Place->SetStringField(TEXT("parent_location_id"),Location.ParentLocationId.ToString());
    Place->SetStringField(TEXT("kind"),Location.Kind.ToString());
    OGSovereigntyJson::PutInteger(Place,TEXT("geometry_world_tick_exact"),Location.LatestGeometryWorldTick);
    Facts->SetObjectField(TEXT("location"),Place);
    auto* Canonical=Cast<UOGReusableDefinition>(Library->Resolve(Definition->CanonicalDefinition.System,Definition->CanonicalDefinition.Id));
    if (!Canonical || !Canonical->ValidateDefinition(Error))
        return Reject(Error,TEXT("The exact canonical World source is no longer available."));
    if (Expected!=Generation || !Definition || !Consumer || Current!=Core.Get() || Current->GetWorldStore()!=Store) return false;
    FOGStrategicRuleContext Context; Context.SubjectId=SubjectId; Context.TargetId=SubjectId;
    Context.LocationId=LocationId; Context.WorldTick=Tick; Context.PackageHost=Current->GetOptionalPackageHost();
    bool EcologyAvailable=false;
    if (Definition->Source==EOGWorldEntityPresentationSource::Settlement)
    {
        const auto* DevelopmentSource=Cast<UOGCivilizationDevelopmentDefinition>(Canonical);
        FOGCivilizationStateRecord Civilization; TSharedPtr<FJsonObject> Root,Development;
        if (!Store->TryReadCivilizationState(SubjectId,Found,Civilization,Error)) return false;
        if (!Found || !DevelopmentSource || DevelopmentSource->GenreProfileId!=Civilization.GenreProfileId ||
            !OGSovereigntyJson::Read(Civilization.StateJson,Root,Error) || !ReadChild(Root,TEXT("development"),Development))
            return Reject(Error,TEXT("Native settlement requires its existing civilization allocation and exact source program."));
        const TArray<TSharedPtr<FJsonValue>>* Programs=nullptr;
        if (!Development->TryGetArrayField(TEXT("programs"),Programs) || !Programs) return false;
        TSharedPtr<FJsonObject> ActualProgram,ActualSettlement;
        for (const auto& Entry:*Programs)
        {
            const auto Program=Entry?Entry->AsObject():nullptr; FString SourceId;
            const TArray<TSharedPtr<FJsonValue>>* Settlements=nullptr;
            if (!Program || !Program->TryGetStringField(TEXT("definition_id"),SourceId) ||
                SourceId!=Definition->CanonicalDefinition.Id.ToString()) continue;
            if (!Program->TryGetArrayField(TEXT("settlements"),Settlements) || !Settlements) return false;
            for (const auto& Row:*Settlements)
            {
                const auto Settlement=Row?Row->AsObject():nullptr; FOGEntityId Site;
                if (!Settlement || !OGSovereigntyJson::Id(Settlement,TEXT("location_id"),Site)) return false;
                if (Site!=LocationId) continue;
                if (ActualSettlement) return Reject(Error,TEXT("Two canonical allocations claim the same native settlement."));
                ActualProgram=Program; ActualSettlement=Settlement;
            }
        }
        int64 Population=-1,Updated=-1; TSharedPtr<FJsonObject> Original,Provenance;
        if (!ActualSettlement || !OGSovereigntyJson::Integer(ActualSettlement,TEXT("population_exact"),Population,-1) || Population<0 ||
            !OGSovereigntyJson::Integer(ActualProgram,TEXT("updated_world_tick_exact"),Updated,-1) || Updated<0 || Updated>Tick ||
            !ReadChild(ActualProgram,TEXT("definition_provenance"),Original) ||
            !FOGStrategicRuleExecution::CaptureDefinitionProvenance(*Store,*Canonical,Current->GetOptionalPackageHost(),Provenance,Error) ||
            OGSovereigntyJson::Write(Original)!=OGSovereigntyJson::Write(Provenance) ||
            !OGSovereigntyJson::Id(ActualProgram,TEXT("territory_id"),Context.TerritoryId))
            return Reject(Error,TEXT("Settlement appearance cannot substitute another population history or source revision."));
        TMap<FName,FOGEntityId> Roles;
        if (!FOGCivilizationLogisticsService::DecodeSettlementRoles(ActualProgram,nullptr,Roles,Error)) return false;
        int32 ExactMatches=0; FString RetainedRole;
        ActualSettlement->TryGetStringField(TEXT("location_role"),RetainedRole);
        for (const auto& Spec:DevelopmentSource->Settlements)
        {
            if (Spec.LocationRole.IsNone())
            {
                if (Spec.LocationId==LocationId && RetainedRole.IsEmpty()) ++ExactMatches;
            }
            else if (Roles.FindRef(Spec.LocationRole)==LocationId && RetainedRole==Spec.LocationRole.ToString())
                ++ExactMatches;
        }
        if (ExactMatches!=1) return Reject(Error,TEXT("Native settlement cannot substitute a different geographic source role."));
        FOGTerritoryRecord ActualTerritory;
        if (!Store->TryReadTerritory(Context.TerritoryId,Found,ActualTerritory,Error)) return false;
        bool Member=false;
        if (Found && !FOGCivilizationLogisticsService::ReadSettlementMembership(*Store,LocationId,ActualTerritory,
            Tick,Member,Error)) return false;
        Facts->SetBoolField(TEXT("site_in_territory"),Member);
        Context.Bindings.Add(TEXT("settlement"),LocationId);
        if (Expected!=Generation || !Definition || !Consumer) return false;
        Facts->SetObjectField(TEXT("settlement"),ActualSettlement);
        Facts->SetObjectField(TEXT("program"),ActualProgram);
    }
    else if (Definition->Source==EOGWorldEntityPresentationSource::Facility)
    {
        FName Kind; FString Json; int64 Revision=0; TSharedPtr<FJsonObject> Entity,Payload,Physical;
        bool HasPhysical=false,PhysicalOperational=false,Operational=false; FOGEntityId PhysicalReceipt,CommissionReceipt,Site;
        if (!Store->TryReadEntity(SubjectId,Found,Kind,Json,Revision,Error)) return false;
        FString SourceId;
        if (!Found || Kind!=TEXT("production_facility") || !Cast<UOGOperationalFacilityDefinition>(Canonical) ||
            !OGSovereigntyJson::Read(Json,Entity,Error) || !OGSovereigntyJson::Id(Entity,TEXT("location_id"),Site) || Site!=LocationId ||
            !Entity->TryGetStringField(TEXT("facility_type_id"),SourceId) || SourceId!=Canonical->DefinitionId.ToString() ||
            !FOGProjectService::ReadFacilityPhysicalAt(*Store,SubjectId,Tick,HasPhysical,PhysicalOperational,PhysicalReceipt,Error) || !HasPhysical ||
            !FOGProjectService::ReadOperationalFacilityAt(*Store,SubjectId,LocationId,Tick,Operational,CommissionReceipt,Error))
            return Reject(Error,TEXT("Native facility requires its actual commissioned, receipt-backed physical state."));
        FOGWorldEvent Receipt;
        if (!Store->TryReadWorldEvent(PhysicalReceipt,Found,Receipt,Error) || !Found ||
            !OGSovereigntyJson::Read(Receipt.PayloadJson,Payload,Error) || !ReadChild(Payload,TEXT("physical_state"),Physical)) return false;
        Facts->SetObjectField(TEXT("facility"),Physical); Facts->SetBoolField(TEXT("operational"),Operational);
        Facts->SetStringField(TEXT("operation_receipt_id"),CommissionReceipt.ToString());
        OGSovereigntyJson::PutInteger(Facts,TEXT("entity_revision_exact"),Revision);
    }
    else
    {
        const auto* Rule=Cast<UOGEcologyHarvestDefinition>(Canonical);
        const auto* Source=Cast<AOGPackagedEcologySource>(GetOwner());
        auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
        const auto* Packages=Game?Game->GetSubsystem<UOGPackagedWorldSubsystem>():nullptr;
        FOGEcologySourceState Ecology;
        if (!Rule || !Source || Source->SourceMesh!=Mesh.Get() || Source->SourceIdentity!=EcologySourceIdentity ||
            Source->HarvestDefinitionId!=Rule->DefinitionId || !FOGEcologySourceState::IsQualifiedSource(EcologySourceIdentity.ToString()) ||
            SubjectId!=FOGEcologySourceState::SourceId(EcologySourceIdentity.ToString()) ||
            Rule->SurveySites.FindRef(EcologySourceIdentity.ToString())!=LocationId ||
            !Packages || !Packages->OwnsReadyActor(Source,LocationId) || !Ecology.Read(*Store,EcologySourceIdentity.ToString(),Error) ||
            (Ecology.bReadFound && (Ecology.Location!=LocationId || Ecology.HarvestRule!=Rule->DefinitionId)))
            return Reject(Error,TEXT("Ecology appearance requires the actual admitted source actor and canonical population member."));
        if (!Ecology.RequirePopulationStateAt(Tick,Error)) return false;
        auto CurrentEcology=Ecology.Payload?Ecology.Payload:MakeShared<FJsonObject>();
        CurrentEcology->SetBoolField(TEXT("state_record_present"),Ecology.bReadFound);
        CurrentEcology->SetBoolField(TEXT("removed"),Ecology.bRemoved);
        CurrentEcology->SetStringField(TEXT("source_id"),EcologySourceIdentity.ToString());
        CurrentEcology->SetStringField(TEXT("location_id"),LocationId.ToString());
        Facts->SetObjectField(TEXT("ecology"),CurrentEcology);
        EcologyAvailable=!Ecology.bRemoved;
    }
    Context.Facts=Facts;
    for (const auto& Candidate:Definition->Variants)
    {
        bool Matches=false;
        if (!FOGStrategicRuleExecution::Evaluate(*Store,Candidate.VisibleWhen,Context,Matches,Error)) return false;
        if (!Matches) continue;
        if (!Variant.IsNone()) return Reject(Error,TEXT("Actual canonical state matches multiple native appearance variants."));
        if (EcologyAvailable && Candidate.Mesh.ToSoftObjectPath()!=CastChecked<UOGEcologyHarvestDefinition>(Canonical)->SourceMesh.ToSoftObjectPath())
            return Reject(Error,TEXT("An available ecology source must retain its genuine harvest-contact mesh."));
        Variant=Candidate.Key;
    }
    if (Variant.IsNone() && !Definition->bAbsentWhenNoVariant)
        return Reject(Error,TEXT("No authored native appearance matches the actual canonical state."));
    State=OGSovereigntyJson::Write(Facts); return true;
}

void UOGWorldEntityPresentationComponent::Refresh()
{
    if (bRefreshing || !IsInGameThread()) return;
    TGuardValue<bool> Guard(bRefreshing,true);
    const uint64 Expected=Generation;
    FString Error;
    if (!ResolveNative(Error)) { TechnicalFailure=MoveTemp(Error); Withdraw(); return; }
    auto* Current=Core.Get(); auto* Store=Current?Current->GetWorldStore():nullptr;
    if (!Current || !Current->IsCoreReady() || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive())
    { Withdraw(); return; }
    if (!Definition)
    {
        auto* Library=UOGDefinitionLibrary::Get();
        auto* Source=Library?Cast<UOGWorldEntityPresentationDefinition>(Library->Resolve(
            UOGWorldEntityPresentationDefinition::SystemId(),PresentationDefinitionId)):nullptr;
        TSharedPtr<FJsonObject> Provenance; TUniquePtr<FOGDefinitionConsumerLease> Retained;
        if (!Source || !Source->ValidateDefinition(Error) ||
            !FOGStrategicRuleExecution::CaptureDefinitionProvenance(*Store,*Source,
                Current->GetOptionalPackageHost(),Provenance,Error,&Retained))
        { TechnicalFailure=MoveTemp(Error); Withdraw(); bDirty=false; return; }
        if (Expected!=Generation) return;
        Definition=Source; Consumer=MoveTemp(Retained); SourceStamp=OGSovereigntyJson::Write(Provenance);
    }
    FString State; FName Variant;
    if (!ReadProjection(State,Variant,Error))
    { TechnicalFailure=MoveTemp(Error); Withdraw(); bDirty=false; return; }
    if (Expected!=Generation) return;
    StateStamp=MoveTemp(State); SelectedVariant=Variant;
    AcceptedFrameTransform=Frame->GetComponentTransform();
    if (Variant.IsNone())
    {
        Withdraw(); Mesh->EmptyOverrideMaterials(); Mesh->SetStaticMesh(nullptr);
        if (Expected!=Generation) return;
        bDirty=false; bPublished=true; TechnicalFailure.Reset(); return;
    }
    const auto* Spec=Definition->Variants.FindByPredicate([&](const auto& Entry){return Entry.Key==Variant;});
    if (!Spec) { Withdraw(); bDirty=false; return; }
    TArray<FSoftObjectPath> Assets; Assets.Add(Spec->Mesh.ToSoftObjectPath());
    for (const auto& Material:Spec->Materials) Assets.AddUnique(Material.ToSoftObjectPath());
    for (const auto& Asset:Assets)
        if (!Consumer->ValidateAsset(Asset,Error))
        { TechnicalFailure=MoveTemp(Error); Withdraw(); bDirty=false; return; }
    Loading=UAssetManager::GetStreamableManager().RequestAsyncLoad(Assets,
        FStreamableDelegate::CreateWeakLambda(this,[this,Expected](){CompleteLoad(Expected);}),
        FStreamableManager::DefaultAsyncLoadPriority,false,true);
    if (!Loading)
    { TechnicalFailure=TEXT("The actual native World appearance assets could not be requested."); Withdraw(); bDirty=false; return; }
    auto Started=Loading; Started->StartStalledHandle();
}
void UOGWorldEntityPresentationComponent::CompleteLoad(uint64 Expected)
{
    if (Expected!=Generation || !Definition || !Consumer || !Mesh.IsValid() || !Frame.IsValid()) return;
    // Retain the completed streaming handle until native references are installed.
    auto Completed=MoveTemp(Loading);
    FString Error,Actual; FName Variant;
    if (!ResolveNative(Error) || !ReadProjection(Actual,Variant,Error) || Actual!=StateStamp ||
        Variant!=SelectedVariant || !Frame->GetComponentTransform().Equals(AcceptedFrameTransform))
    { TechnicalFailure=MoveTemp(Error); Withdraw(); bDirty=true; return; }
    if (Expected!=Generation) return;
    auto* Library=UOGDefinitionLibrary::Get();
    if (!Library || Library->Resolve(UOGWorldEntityPresentationDefinition::SystemId(),PresentationDefinitionId)!=Definition)
    { Withdraw(); bDirty=true; return; }
    const auto* Spec=Definition->Variants.FindByPredicate([&](const auto& Entry){return Entry.Key==SelectedVariant;});
    FCollisionResponseTemplate Collision;
    if (!Spec || !Spec->Mesh.Get() || !Consumer->ValidateAsset(Spec->Mesh.ToSoftObjectPath(),Error) ||
        FSoftObjectPath(Spec->Mesh.Get())!=Spec->Mesh.ToSoftObjectPath() ||
        !UCollisionProfile::Get() || !UCollisionProfile::Get()->GetProfileTemplate(Spec->CollisionProfile,Collision) ||
        Spec->Materials.Num()>Spec->Mesh->GetStaticMaterials().Num())
    { TechnicalFailure=Error.IsEmpty()?TEXT("The native World appearance mesh, collision or material slots do not match source."):Error; Withdraw(); bDirty=false; return; }
    for (const auto& Material:Spec->Materials)
        if (!Material.Get() || !Consumer->ValidateAsset(Material.ToSoftObjectPath(),Error) ||
            FSoftObjectPath(Material.Get())!=Material.ToSoftObjectPath())
        { TechnicalFailure=MoveTemp(Error); Withdraw(); bDirty=false; return; }
    auto NativeLease=Consumer->Duplicate(Error);
    if (!NativeLease) { TechnicalFailure=MoveTemp(Error); Withdraw(); bDirty=false; return; }
    TSharedPtr<FJsonObject> Provenance;
    auto* Current=Core.Get(); auto* Store=Current?Current->GetWorldStore():nullptr;
    if (!Store || !FOGStrategicRuleExecution::CaptureDefinitionProvenance(*Store,*Definition,
            Current->GetOptionalPackageHost(),Provenance,Error) || OGSovereigntyJson::Write(Provenance)!=SourceStamp)
    { TechnicalFailure=MoveTemp(Error); Withdraw(); bDirty=false; return; }
    if (Expected!=Generation || !Definition || !Consumer) return;
    // Copy source values before callbacks from registration/overlaps can release it.
    const auto NativeMesh=Spec->Mesh.Get(); TArray<UMaterialInterface*> Materials;
    for (const auto& Material:Spec->Materials) Materials.Add(Material.Get());
    const auto Placement=Spec->LocalTransform*AcceptedFrameTransform;
    const FName Profile=Spec->CollisionProfile; const bool Navigation=Spec->bAffectsNavigation;
    auto* Target=Mesh.Get();
    Target->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    if (Expected!=Generation) return;
    Target->SetMobility(EComponentMobility::Movable);
    if (Expected!=Generation) return;
    Target->SetStaticMesh(NativeMesh);
    if (Expected!=Generation) return;
    Target->EmptyOverrideMaterials();
    for (int32 Index=0;Index<Materials.Num();++Index)
    {
        Target->SetMaterial(Index,Materials[Index]);
        if (Expected!=Generation) return;
    }
    Target->SetWorldTransform(Placement,false,nullptr,ETeleportType::TeleportPhysics);
    if (Expected!=Generation) return;
    Target->SetCollisionProfileName(Profile);
    if (Expected!=Generation) return;
    Target->SetCanEverAffectNavigation(Navigation);
    if (Expected!=Generation) return;
    Target->SetHiddenInGame(false); Target->SetVisibility(true,true);
    if (Expected!=Generation) return;
    bDirty=false; bPublished=true; TechnicalFailure.Reset();
}
