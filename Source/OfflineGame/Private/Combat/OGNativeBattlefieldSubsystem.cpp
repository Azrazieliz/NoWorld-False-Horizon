#include "Combat/OGNativeBattlefieldSubsystem.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Components/BoxComponent.h"
#include "Components/SphereComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/DecalComponent.h"
#include "Particles/ParticleSystemComponent.h"
#include "ProceduralMeshComponent.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Engine/Level.h"
#include "Engine/StaticMesh.h"
#include "Engine/SkeletalMesh.h"
#include "Particles/ParticleSystem.h"
#include "Materials/MaterialInterface.h"
#include "Kismet/GameplayStatics.h"

namespace
{
bool FailField(FString& Error,const TCHAR* Message) { Error=Message; return false; }
UShapeComponent* FindVolume(AActor& Actor,FName Name,FString& Error)
{
    UShapeComponent* Found=nullptr; TArray<UActorComponent*> Components; Actor.GetComponents(Components);
    for (auto* Component:Components)
        if (Component && Component->GetFName()==Name)
        {
            if (Found || !Component->IsRegistered() ||
                (!Cast<UBoxComponent>(Component) && !Cast<USphereComponent>(Component) && !Cast<UCapsuleComponent>(Component)))
            { Error=TEXT("The field requires one exact authored native sphere, box or capsule volume; complex geometry needs its own real adapter."); return nullptr; }
            Found=Cast<UShapeComponent>(Component);
        }
    if (!Found) Error=TEXT("The authored field actor has no matching actual native membership volume.");
    return Found;
}
bool ReadShapeDimensions(const UShapeComponent& Geometry,FCollisionShape& Shape,FString& Error)
{
    if (!Geometry.GetComponentTransform().IsValid())
        return FailField(Error,TEXT("The native field volume has no finite transform."));
    if (const auto* Sphere=Cast<USphereComponent>(&Geometry))
    {
        const float Radius=Sphere->GetScaledSphereRadius();
        if (!FMath::IsFinite(Radius) || Radius<=0) return FailField(Error,TEXT("The authored sphere has no physical extent."));
        Shape=FCollisionShape::MakeSphere(Radius); return true;
    }
    if (const auto* Box=Cast<UBoxComponent>(&Geometry))
    {
        const auto Extent=Box->GetScaledBoxExtent();
        if (Extent.ContainsNaN() || Extent.GetMin()<=0) return FailField(Error,TEXT("The authored box has no physical extent."));
        Shape=FCollisionShape::MakeBox(Extent); return true;
    }
    if (const auto* Capsule=Cast<UCapsuleComponent>(&Geometry))
    {
        const float Radius=Capsule->GetScaledCapsuleRadius(),Height=Capsule->GetScaledCapsuleHalfHeight();
        if (!FMath::IsFinite(Radius) || !FMath::IsFinite(Height) || Radius<=0 || Height<Radius)
            return FailField(Error,TEXT("The authored capsule has no valid physical extent."));
        Shape=FCollisionShape::MakeCapsule(Radius,Height); return true;
    }
    return FailField(Error,TEXT("This source field geometry has no installed native overlap adapter."));
}
bool ReadShape(const UShapeComponent& Geometry,FCollisionShape& Shape,FString& Error)
{
    if (!Geometry.IsRegistered())
        return FailField(Error,TEXT("The actual field volume is no longer registered."));
    return ReadShapeDimensions(Geometry,Shape,Error);
}
bool ReadPendingShape(const AActor& Actor,const UShapeComponent& Geometry,const FTransform& PendingActor,
    FTransform& PendingGeometry,FCollisionShape& Shape,FString& Error)
{
    if (!Geometry.IsRegistered() || !Actor.GetActorTransform().IsValid() || !PendingActor.IsValid())
        return FailField(Error,TEXT("The pending field query lost its actual native volume or placement."));
    // Read the source component's actual attachment pose without moving the
    // live actor. An unregistered native primitive supplies Unreal's own
    // sphere/capsule scale semantics; its dimensions come only from that
    // authored registered component. It never enters the physical World.
    PendingGeometry=Geometry.GetComponentTransform().GetRelativeTransform(Actor.GetActorTransform())*PendingActor;
    if (!PendingGeometry.IsValid()) return FailField(Error,TEXT("The pending native field volume is not finite."));
    if (PendingGeometry.GetScale3D().Equals(Geometry.GetComponentScale()))
        return ReadShapeDimensions(Geometry,Shape,Error);
    TStrongObjectPtr<UShapeComponent> Query;
    if (const auto* Sphere=Cast<USphereComponent>(&Geometry))
    {
        auto* Native=NewObject<USphereComponent>(GetTransientPackage());
        Native->InitSphereRadius(Sphere->GetUnscaledSphereRadius()); Query.Reset(Native);
    }
    else if (const auto* Box=Cast<UBoxComponent>(&Geometry))
    {
        auto* Native=NewObject<UBoxComponent>(GetTransientPackage());
        Native->InitBoxExtent(Box->GetUnscaledBoxExtent()); Query.Reset(Native);
    }
    else if (const auto* Capsule=Cast<UCapsuleComponent>(&Geometry))
    {
        auto* Native=NewObject<UCapsuleComponent>(GetTransientPackage());
        Native->InitCapsuleSize(Capsule->GetUnscaledCapsuleRadius(),Capsule->GetUnscaledCapsuleHalfHeight()); Query.Reset(Native);
    }
    if (!Query.IsValid()) return FailField(Error,TEXT("The actual source geometry has no native pending-query adapter."));
    Query->SetWorldTransform(PendingGeometry);
    return ReadShapeDimensions(*Query.Get(),Shape,Error);
}
}

bool UOGNativeBattlefieldPresentationComponent::ValidateActualPresentation(
    const FOGDefinitionConsumerLease& Source,FString& Error) const
{
    if (!GetOwner() || RendererComponentNames.IsEmpty() || !Source.ValidateResidency(Error))
        return FailField(Error,TEXT("A battlefield field requires its retained original native environmental renderers."));
    TSet<FName> Seen;
    TArray<UActorComponent*> Components; GetOwner()->GetComponents(Components);
    for (const FName Name:RendererComponentNames)
    {
        if (Name.IsNone() || Seen.Contains(Name)) return FailField(Error,TEXT("Field renderer names must be distinct actual source components."));
        Seen.Add(Name); UActorComponent* Found=nullptr;
        for (auto* Component:Components) if (Component && Component->GetFName()==Name)
        {
            if (Found) return FailField(Error,TEXT("The field renderer component identity is ambiguous."));
            Found=Component;
        }
        const auto* Scene=Cast<USceneComponent>(Found);
        if (!Scene || !Scene->IsRegistered() || !Scene->IsVisible())
            return FailField(Error,TEXT("An authored field renderer is absent or not enabled for visible presentation."));
        UObject* Asset=nullptr; bool Geometry=false;
        if (const auto* Static=Cast<UStaticMeshComponent>(Found)) { Asset=Static->GetStaticMesh(); Geometry=Asset!=nullptr; }
        else if (const auto* Skeletal=Cast<USkeletalMeshComponent>(Found)) { Asset=Skeletal->GetSkeletalMeshAsset(); Geometry=Asset!=nullptr; }
        else if (const auto* Particles=Cast<UParticleSystemComponent>(Found)) { Asset=Particles->Template; Geometry=Asset!=nullptr; }
        else if (const auto* Decal=Cast<UDecalComponent>(Found)) { Asset=Decal->GetDecalMaterial(); Geometry=Asset!=nullptr; }
        else if (auto* Procedural=Cast<UProceduralMeshComponent>(Found))
        {
            for (int32 I=0;I<Procedural->GetNumSections();++I)
                if (const auto* Section=Procedural->GetProcMeshSection(I); Section &&
                    !Section->ProcVertexBuffer.IsEmpty() && !Section->ProcIndexBuffer.IsEmpty()) { Geometry=true; break; }
        }
        if (!Geometry) return FailField(Error,TEXT("A field renderer needs real authored mesh, particle, decal or procedural source geometry."));
        if (Asset && !Source.ValidateAsset(FSoftObjectPath(Asset),Error)) return false;
        if (const auto* Mesh=Cast<UMeshComponent>(Found))
            for (int32 I=0;I<Mesh->GetNumMaterials();++I)
                if (auto* Material=Mesh->GetMaterial(I); Material && !Source.ValidateAsset(FSoftObjectPath(Material),Error)) return false;
    }
    return true;
}
bool UOGNativeBattlefieldPresentationComponent::CanPresentField_Implementation(
    const FOGNativeCombatFieldSpecification&,const FOGNativeFieldInstance& Field,
    const TArray<FOGNativeFieldInstance>& Fields,FString& Error) const
{
    for (const auto& Other:Fields)
        if (Other.InstanceId!=Field.InstanceId)
            for (const auto& Id:Field.Members)
                if (Other.Members.Contains(Id) && Other.EffectiveMembers.Contains(Id) && !Field.EffectiveMembers.Contains(Id))
                    return FailField(Error,TEXT("This overlapping field requires its authored native boundary/conflict presentation; no substitute fracture is generated."));
    return true;
}

void UOGNativeBattlefieldSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{ Super::Initialize(Collection); }
void UOGNativeBattlefieldSubsystem::Deinitialize() { ReleaseRuntime(); Super::Deinitialize(); }
TStatId UOGNativeBattlefieldSubsystem::GetStatId() const
{ RETURN_QUICK_DECLARE_CYCLE_STAT(UOGNativeBattlefieldSubsystem,STATGROUP_Tickables); }
void UOGNativeBattlefieldSubsystem::BindBattle(UOGGameCoreSubsystem& Owner,FOGTurnBattle& Battle)
{
    if (Core.Get()!=&Owner)
    {
        ReleaseRuntime(); Core=&Owner; BoundStore=Owner.GetWorldStore();
        Owner.OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::ReleaseRuntime);
    }
    const TWeakObjectPtr<UOGNativeBattlefieldSubsystem> Self(this);
    Battle.BindFieldWitnesses([Self](const FOGTurnBattleState& State,const FOGNativeCombatFieldSpecification& Spec,
        FOGNativeFieldInstance& Field,FString& Error)
    {
        return Self.IsValid()?Self->CaptureWitness(State,Spec,Field,Error):
            FailField(Error,TEXT("The actual native battlefield World is unavailable."));
    });
}
bool UOGNativeBattlefieldSubsystem::PrepareSources(const FOGTurnBattle& Battle,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get(); auto* Owner=Core.Get();
    if (!Owner || !Owner->IsCoreReady()) return FailField(Error,TEXT("Native fields require their current canonical World."));
    TArray<FOGNativeCombatFieldSpecification> Definitions; Battle.GetNativeFieldDefinitions(Definitions);
    for (const auto& Spec:Definitions)
    {
        if (const auto* Existing=Sources.Find(Spec.FieldId); Existing && (*Existing)->Specification==Spec &&
            (*Existing)->ActorClass.IsValid() && (*Existing)->Lease->ValidateResidency(Error)) continue;
        SourceFailures.Remove(Spec.FieldId); FString Failure;
        auto* Definition=Library?Cast<UOGNativeCombatFieldDefinition>(Library->Resolve(UOGNativeCombatFieldDefinition::SystemId(),Spec.FieldId)):nullptr;
        TUniquePtr<FOGDefinitionConsumerLease> Lease;
        if (Definition && Definition->Specification==Spec)
            Lease=Library->AcquireConsumer(UOGNativeCombatFieldDefinition::SystemId(),Spec.FieldId,Definition,
                Owner->GetOptionalPackageHost(),Failure);
        const auto Path=Spec.PresentationClass.ToSoftObjectPath();
        UClass* Class=nullptr;
        if (Lease && Lease->ValidateAsset(Path,Failure)) Class=Spec.PresentationClass.LoadSynchronous();
        if (!Class || !Class->IsChildOf(AActor::StaticClass()) || Class->HasAnyClassFlags(CLASS_Abstract) ||
            !Lease || !Lease->ValidateAsset(Path,Failure))
        {
            SourceFailures.Add(Spec.FieldId,Failure.IsEmpty()?TEXT("The exact source field actor class is unavailable."):Failure);
            Sources.Remove(Spec.FieldId); continue;
        }
        auto Prepared=MakeShared<FSource>(); Prepared->Specification=Spec; Prepared->ActorClass.Reset(Class);
        Prepared->Lease=MoveTemp(Lease); Sources.Add(Spec.FieldId,MoveTemp(Prepared));
    }
    Error.Reset(); return true;
}
bool UOGNativeBattlefieldSubsystem::BeginAction(UOGGameCoreSubsystem& Owner,FOGTurnBattle& Battle,FString& Error)
{
    if (!IsInGameThread() || bStaging || bProjecting || !GetWorld() || Owner.GetWorld()!=GetWorld() ||
        !Owner.GetWorldStore() || Owner.GetWorldStore()->IsWriteTransactionActive())
        return FailField(Error,TEXT("Native field staging requires the settled original World before its action transaction."));
    BindBattle(Owner,Battle);
    if (BattleId.IsValid() && BattleId!=Battle.GetState().BattleId)
    {
        for (auto& Pair:Active) DestroyProjection(Pair.Value); Active.Reset(); Sources.Reset(); SourceFailures.Reset();
    }
    BattleId=Battle.GetState().BattleId;
    // A lost presentation actor is recovered from the same retained field
    // definition and anchor. No live actor is removed during preparation.
    for (auto It=Active.CreateIterator();It;++It)
        if (!It.Value() || !It.Value()->Actor.IsValid() || It.Value()->Actor->IsActorBeingDestroyed()) It.RemoveCurrent();
    if (!PrepareSources(Battle,Error)) return false;
    bStaging=true; PreparedFields.Reset(); return true;
}
bool UOGNativeBattlefieldSubsystem::HasPendingObservations(const FOGTurnBattle& Battle,bool& Changed,FString& Error)
{
    Changed=false;
    if (!IsInGameThread() || bStaging || bProjecting || !Core.IsValid() || !BoundStore ||
        Core->GetWorldStore()!=BoundStore || BoundStore->IsWriteTransactionActive() || Battle.GetState().BattleId!=BattleId)
        return FailField(Error,TEXT("A field change query requires the settled original native projection."));
    TArray<FOGNativeFieldInstance> Previous; Battle.GetNativeFields(Previous);
    for (const auto& Field:Previous)
    {
        const auto Projection=Active.FindRef(Field.InstanceId);
        if (!Projection || !Projection->Actor.IsValid() || Projection->Actor->IsActorBeingDestroyed())
        { Changed=true; return true; }
    }
    // This copy only derives actual geometry/recipients and queues local
    // lifecycle records. No native reactions, clocks or canonical writes run.
    FOGTurnBattle Preview=Battle;
    if (!Preview.RefreshNativeFields(Error)) return false;
    TArray<FOGNativeFieldInstance> Actual; Preview.GetNativeFields(Actual);
    Changed=Previous.Num()!=Actual.Num();
    for (int32 I=0;!Changed && I<Previous.Num();++I)
        Changed=!FOGNativeFieldInstance::StaticStruct()->CompareScriptStruct(&Previous[I],&Actual[I],0);
    return true;
}
bool UOGNativeBattlefieldSubsystem::BeginReadOnlyPreviewAction(UOGGameCoreSubsystem& Owner,
    const FOGTurnBattle& Battle,FString& Error)
{
    if (!IsInGameThread() || bStaging || bProjecting || bReadOnlyPreview || !Staged.IsEmpty() ||
        !PreparedFields.IsEmpty() || Core.Get()!=&Owner || !GetWorld() || Owner.GetWorld()!=GetWorld() ||
        !BoundStore || Owner.GetWorldStore()!=BoundStore || !BoundStore->IsOpen() || BoundStore->IsWriteTransactionActive() ||
        BattleId!=Battle.GetState().BattleId)
        return FailField(Error,TEXT("A field preview requires the same settled existing native projection and Store."));
    bStaging=true; bReadOnlyPreview=true; return true;
}
bool UOGNativeBattlefieldSubsystem::ResolveTransform(const FOGTurnBattleState& State,
    const FOGNativeCombatFieldSpecification& Spec,FOGNativeFieldInstance& Field,FTransform& Out,FString& Error) const
{
    if (Field.bHasAnchorTransform && !Spec.bFollowAnchor)
    { Out=Field.AnchorTransform; return Out.IsValid() || FailField(Error,TEXT("The saved actual field anchor is invalid.")); }
    auto* Anchor=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),State.BattleId,Field.AnchorUnitId);
    if (!Anchor) return FailField(Error,TEXT("A field cannot materialize or follow without its actual bound native anchor body."));
    FTransform AnchorTransform=Anchor->GetActorTransform();
    if (!Spec.AnchorSocket.IsNone())
    {
        USkeletalMeshComponent* SocketPart=nullptr; TArray<USkeletalMeshComponent*> Parts; Anchor->GetComponents(Parts);
        for (auto* Part:Parts) if (Part && Part->GetSkeletalMeshAsset() && Part->DoesSocketExist(Spec.AnchorSocket))
        {
            if (SocketPart) return FailField(Error,TEXT("The field anchor socket is ambiguous across the actual native rig."));
            SocketPart=Part;
        }
        if (!SocketPart) return FailField(Error,TEXT("The actual source rig has no authored field anchor socket."));
        AnchorTransform=SocketPart->GetSocketTransform(Spec.AnchorSocket,RTS_World);
    }
    Out=Spec.RelativeTransform*AnchorTransform;
    if (!Out.IsValid()) return FailField(Error,TEXT("The actual source field placement is not finite."));
    Field.AnchorTransform=Out; Field.bHasAnchorTransform=true; return true;
}
bool UOGNativeBattlefieldSubsystem::StageProjection(const FOGNativeCombatFieldSpecification& Spec,
    FOGNativeFieldInstance& Field,const FTransform& Transform,TSharedPtr<FProjection>& Out,FString& Error)
{
    if (const auto* Existing=Staged.Find(Field.InstanceId)) Out=*Existing;
    else if (const auto* Existing=Active.Find(Field.InstanceId)) Out=*Existing;
    if (Out)
    {
        if (!Out->Actor.IsValid() || !Out->Source || !(Out->Source->Specification==Spec) ||
            Out->Field.OwnerUnitId!=Field.OwnerUnitId || Out->Field.AnchorUnitId!=Field.AnchorUnitId ||
            Out->Field.SourceActionId!=Field.SourceActionId || Out->Field.SourceSkillId!=Field.SourceSkillId ||
            Out->Field.SourceVersionId!=Field.SourceVersionId || Out->Field.SourceAbilityKey!=Field.SourceAbilityKey ||
            Out->Field.SourceTargetId!=Field.SourceTargetId || Out->Field.SourceOperationIndex!=Field.SourceOperationIndex ||
            !Out->Source->Lease->ValidateResidency(Error))
            return FailField(Error,TEXT("A retained field no longer owns its original actor, source or activation."));
        const auto* Root=Out->Actor->GetRootComponent();
        if (!Root || !Root->IsRegistered() ||
            (!Transform.Equals(Out->Actor->GetActorTransform(),0.f) && Root->Mobility!=EComponentMobility::Movable))
            return FailField(Error,TEXT("The retained field has no registered movable root for its actual pending placement."));
        return true;
    }
    if (bReadOnlyPreview)
        return FailField(Error,TEXT("Cancellation preview requires a new or missing native field actor; authored construction cannot be rolled back."));
    if (!bStaging) return FailField(Error,TEXT("An absent native field requires the actual action or recovery staging boundary."));
    const auto* Prepared=Sources.Find(Spec.FieldId);
    if (!Prepared) { Error=SourceFailures.FindRef(Spec.FieldId); if (Error.IsEmpty()) Error=TEXT("The original field class was not prepared before the canonical action."); return false; }
    auto Source=*Prepared;
    FActorSpawnParameters Parameters; Parameters.OverrideLevel=GetWorld()->PersistentLevel;
    Parameters.SpawnCollisionHandlingOverride=ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    Parameters.bDeferConstruction=true;
    AActor* Actor=GetWorld()->SpawnActor<AActor>(Source->ActorClass.Get(),Transform,Parameters);
    if (!Actor) return FailField(Error,TEXT("The installed native field actor could not be staged."));
    Out=MakeShared<FProjection>(); Out->Actor=Actor; Out->Source=Source; Out->Field=Field;
    Out->bActorTick=Actor->IsActorTickEnabled(); Out->bCollision=Actor->GetActorEnableCollision();
    Actor->SetActorHiddenInGame(true); Actor->SetActorEnableCollision(false); Actor->SetActorTickEnabled(false);
    Actor->FinishSpawning(Transform);
    if (!IsValid(Actor) || Actor->IsActorBeingDestroyed()) { Out.Reset(); return FailField(Error,TEXT("The source field actor was lost during native construction.")); }
    Actor->SetActorHiddenInGame(true); Actor->SetActorEnableCollision(false); Actor->SetActorTickEnabled(false);
    TArray<UActorComponent*> Components; Actor->GetComponents(Components);
    for (auto* Component:Components) if (Component)
    { Out->ComponentTicks.Emplace(Component,Component->IsComponentTickEnabled()); Component->SetComponentTickEnabled(false); }
    Out->Presentation=Actor->FindComponentByClass<UOGNativeBattlefieldPresentationComponent>();
    Out->Geometry=FindVolume(*Actor,Spec.GeometryComponentName,Error);
    const auto* Root=Actor->GetRootComponent();
    FCollisionShape Shape;
    if (!Root || !Root->IsRegistered() || !Out->Presentation.IsValid() || !Out->Geometry.IsValid() ||
        !Out->Presentation->ValidateActualPresentation(*Source->Lease,Error) || !ReadShape(*Out->Geometry.Get(),Shape,Error))
    { if (Error.IsEmpty()) Error=TEXT("The installed actor lacks its reusable actual field presentation component."); DestroyProjection(Out); return false; }
    Staged.Add(Field.InstanceId,Out); return true;
}
bool UOGNativeBattlefieldSubsystem::CaptureWitness(const FOGTurnBattleState& State,
    const FOGNativeCombatFieldSpecification& Spec,FOGNativeFieldInstance& Field,FString& Error)
{
    if (!IsInGameThread() || !Core.IsValid() || !Core->IsCoreReady() || Core->GetWorld()!=GetWorld() ||
        !BoundStore || Core->GetWorldStore()!=BoundStore || !BoundStore->IsOpen() ||
        (BoundStore->IsWriteTransactionActive() && !bStaging) || State.BattleId!=BattleId ||
        !Field.InstanceId.IsValid() || Field.DefinitionId!=Spec.FieldId)
        return FailField(Error,TEXT("The physical field witness does not belong to this exact live encounter."));
    FTransform Transform;
    if (!ResolveTransform(State,Spec,Field,Transform,Error)) return false;
    TSharedPtr<FProjection> Projection;
    if (!StageProjection(Spec,Field,Transform,Projection,Error)) return false;
    if (!Projection->Presentation.IsValid() || !Projection->Geometry.IsValid() ||
        !Projection->Presentation->ValidateActualPresentation(*Projection->Source->Lease,Error)) return false;
    FCollisionShape Shape; FTransform PendingGeometry;
    if (!ReadPendingShape(*Projection->Actor.Get(),*Projection->Geometry.Get(),Transform,PendingGeometry,Shape,Error)) return false;
    TArray<FOverlapResult> Overlaps; const auto* Geometry=Projection->Geometry.Get();
    FCollisionQueryParams Query(SCENE_QUERY_STAT(NoWorldNativeBattlefield),false,Projection->Actor.Get());
    GetWorld()->OverlapMultiByChannel(Overlaps,PendingGeometry.GetLocation(),PendingGeometry.GetRotation(),
        Geometry->GetCollisionObjectType(),Shape,Query,FCollisionResponseParams(Geometry->GetCollisionResponseToChannels()));
    Field.Members.Reset();
    for (const auto& Unit:State.Units)
    {
        if (!Unit.IsAlive() || Unit.Presence==EOGCombatPresence::Removed ||
            (!Spec.bIncludeReserves && !Unit.IsLivingFieldTarget())) continue;
        AActor* Body=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),State.BattleId,Unit.UnitEntityId);
        if (!Body) return FailField(Error,TEXT("Field membership waits for every relevant participant's actual native body."));
        if (Overlaps.ContainsByPredicate([&](const auto& Contact){return Contact.GetActor()==Body;})) Field.Members.Add(Unit.UnitEntityId);
    }
    Field.Members.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();}); return true;
}
bool UOGNativeBattlefieldSubsystem::PrepareCommit(const FOGTurnBattle& Battle,FString& Error)
{
    if (!bStaging || bReadOnlyPreview || Battle.GetState().BattleId!=BattleId) return FailField(Error,TEXT("Native field preparation lost its publishable action boundary."));
    Battle.GetNativeFields(PreparedFields);
    for (const auto& Field:PreparedFields)
    {
        const auto* Spec=Battle.FindNativeFieldDefinition(Field.DefinitionId);
        if (!Spec) return FailField(Error,TEXT("A live field lost its retained original specification."));
        auto Witness=Field;
        if (!CaptureWitness(Battle.GetState(),*Spec,Witness,Error) || Witness.Members!=Field.Members ||
            !Witness.AnchorTransform.Equals(Field.AnchorTransform))
        { if (Error.IsEmpty()) Error=TEXT("Actual field geometry changed before the canonical field commit."); return false; }
        const auto Projection=Staged.Contains(Field.InstanceId)?Staged.FindChecked(Field.InstanceId):Active.FindRef(Field.InstanceId);
        if (!Projection || !Projection->Presentation.IsValid() ||
            !Projection->Presentation->CanPresentField(*Spec,Field,PreparedFields,Error)) return false;
    }
    return true;
}
void UOGNativeBattlefieldSubsystem::Commit(const FOGTurnBattle& Battle)
{
    if (bReadOnlyPreview) { Status=TEXT("A read-only field preview cannot publish native presentation."); Rollback(); return; }
    if (!bStaging || Battle.GetState().BattleId!=BattleId) return;
    TGuardValue<bool> Projecting(bProjecting,true);
    Status.Reset();
    TSet<FOGEntityId> Retained;
    for (const auto& Field:PreparedFields)
    {
        Retained.Add(Field.InstanceId);
        auto Projection=Staged.Contains(Field.InstanceId)?Staged.FindChecked(Field.InstanceId):Active.FindRef(Field.InstanceId);
        if (!Projection || !Projection->Actor.IsValid() || !Projection->Presentation.IsValid())
        { Status=TEXT("A committed field is waiting for its exact native source presentation."); continue; }
        if (!Projection->Actor->SetActorTransform(Field.AnchorTransform,false,nullptr,ETeleportType::TeleportPhysics))
        { Status=TEXT("The committed field is waiting for its exact native transform projection."); continue; }
        Projection->Field=Field; Projection->Presentation->AcceptedField=Field;
        Projection->Presentation->PresentField(Projection->Source->Specification,Field,PreparedFields);
        if (!Projection->Actor.IsValid() || !Projection->Presentation.IsValid())
        { Status=TEXT("The authored projection released its field actor during activation."); continue; }
        Projection->Actor->SetActorHiddenInGame(false); Projection->Actor->SetActorEnableCollision(Projection->bCollision);
        Projection->Actor->SetActorTickEnabled(Projection->bActorTick);
        for (const auto& Tick:Projection->ComponentTicks) if (Tick.Key.IsValid()) Tick.Key->SetComponentTickEnabled(Tick.Value);
        Active.Add(Field.InstanceId,Projection); Staged.Remove(Field.InstanceId);
    }
    for (auto It=Active.CreateIterator();It;++It) if (!Retained.Contains(It.Key()))
    { DestroyProjection(It.Value()); It.RemoveCurrent(); }
    Rollback();
}
void UOGNativeBattlefieldSubsystem::DestroyProjection(TSharedPtr<FProjection>& Projection)
{
    if (Projection && Projection->Actor.IsValid())
    {
        auto* Actor=Projection->Actor.Get(); Actor->SetActorEnableCollision(false); Actor->SetActorHiddenInGame(true);
        TArray<AActor*> Attached; Actor->GetAttachedActors(Attached,true,true);
        for (auto* Child:Attached)
            if (IsValid(Child) && Child->GetOwner()==Actor &&
                !Child->FindComponentByClass<UOGInteractionParticipantComponent>() &&
                !Child->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>()) Child->Destroy();
        Actor->Destroy();
    }
    Projection.Reset();
}
void UOGNativeBattlefieldSubsystem::Rollback()
{
    for (auto& Pair:Staged) DestroyProjection(Pair.Value);
    Staged.Reset(); PreparedFields.Reset(); bStaging=false; bReadOnlyPreview=false;
}
bool UOGNativeBattlefieldSubsystem::Recover(UOGGameCoreSubsystem& Owner,FOGTurnBattle& Battle,FString& Error)
{
    FOGTurnBattle Candidate=Battle;
    if (!BeginAction(Owner,Candidate,Error)) return false;
    if (!Candidate.RefreshNativeFields(Error,true) || !PrepareCommit(Candidate,Error)) { Rollback(); return false; }
    Battle=MoveTemp(Candidate);
    Commit(Battle); return true;
}
void UOGNativeBattlefieldSubsystem::ReleaseRuntime()
{
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    Rollback(); for (auto& Pair:Active) DestroyProjection(Pair.Value);
    Active.Reset(); Sources.Reset(); SourceFailures.Reset(); Core.Reset(); BoundStore=nullptr; BattleId={};
}
void UOGNativeBattlefieldSubsystem::Tick(float)
{
    if (bStaging || bProjecting || !Core.IsValid() || !Core->IsCoreReady() || Core->IsNativeEncounterAwaitingWorldRebind() ||
        Core->bSubmittingNativeAction || !BoundStore || BoundStore->IsWriteTransactionActive()) return;
    const auto* Battle=Core->GetOwnedLuminousTurnBattle();
    if (!Battle || Battle->GetState().BattleId!=BattleId) { ReleaseRuntime(); return; }
    // CaptureWitness queries the pending transform without moving the live
    // actor. Only a successful canonical Commit publishes that placement.
    FString Error;
    if (!Core->ObserveOwnedNativeFields(Error)) Status=Error;
}
FOGNativeBattlefieldTransaction::~FOGNativeBattlefieldTransaction() { if (Runtime.IsValid()) Runtime->Rollback(); }
bool FOGNativeBattlefieldTransaction::Begin(UOGGameCoreSubsystem& Core,FOGTurnBattle& Battle,FString& Error)
{
    auto* World=Core.GetWorld(); auto* Native=World?World->GetSubsystem<UOGNativeBattlefieldSubsystem>():nullptr;
    if (!Native)
    {
        TArray<FOGNativeFieldInstance> Fields; Battle.GetNativeFields(Fields);
        return Fields.IsEmpty() || FailField(Error,TEXT("The native battlefield subsystem is not available in this actual World."));
    }
    if (!Native->BeginAction(Core,Battle,Error)) return false;
    Runtime=Native; return true;
}
bool FOGNativeBattlefieldTransaction::BeginReadOnlyPreview(UOGGameCoreSubsystem& Core,FOGTurnBattle& Battle,FString& Error)
{
    TArray<FOGNativeFieldInstance> Fields; Battle.GetNativeFields(Fields);
    if (Fields.IsEmpty())
    {
        // No current actor can witness a newly created field. Reject the exact
        // creation if the simulated cancellation reaches it, without loading
        // or constructing any authored class merely to answer a preview.
        Battle.BindFieldWitnesses([](const FOGTurnBattleState&,const FOGNativeCombatFieldSpecification&,
            FOGNativeFieldInstance&,FString& Failure)
        { return FailField(Failure,TEXT("Cancellation preview requires a new native field actor; authored construction cannot be rolled back.")); });
        return true;
    }
    auto* World=Core.GetWorld(); auto* Native=World?World->GetSubsystem<UOGNativeBattlefieldSubsystem>():nullptr;
    if (!Native || !Native->BeginReadOnlyPreviewAction(Core,Battle,Error))
    { if (Error.IsEmpty()) Error=TEXT("Cancellation preview has no current retained native field projections."); return false; }
    Runtime=Native; return true;
}
bool FOGNativeBattlefieldTransaction::Prepare(const FOGTurnBattle& Battle,FString& Error)
{
    if (Runtime.IsValid()) return Runtime->PrepareCommit(Battle,Error);
    TArray<FOGNativeFieldInstance> Fields; Battle.GetNativeFields(Fields);
    return Fields.IsEmpty() || FailField(Error,TEXT("An active field has no native staging boundary."));
}
void FOGNativeBattlefieldTransaction::Commit(const FOGTurnBattle& Battle)
{ if (Runtime.IsValid()) Runtime->Commit(Battle); Runtime.Reset(); }
