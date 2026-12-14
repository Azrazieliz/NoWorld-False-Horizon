#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Combat/OGWorldPartyExecution.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGNativeCombatSpatialQuery.h"
#include "Combat/OGNativeWorldProjectileSubsystem.h"
#include "Combat/OGWorldSolidTraversal.h"
#include "Combat/OGNativeBattlefieldSubsystem.h"
#include "Combat/OGTurnBattle.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SphereComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Engine/EngineTypes.h"
#include "Engine/CollisionProfile.h"
#include "Engine/OverlapResult.h"
#include "GameFramework/Character.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"

namespace
{
UOGSharedMotionControllerComponent* WorldMotion(AActor* Actor)
{
    if (!Actor) return nullptr;
    if (auto* Appearance=Actor->FindComponentByClass<UOGCharacterAppearanceComponent>())
        if (auto* Motion=Appearance->GetMotionController()) return Motion;
    return Actor->FindComponentByClass<UOGSharedMotionControllerComponent>();
}
FOGEntityId BodyId(AActor* Actor,const FOGEntityId& Battle)
{
    const auto* Binding=Actor?Actor->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>():nullptr;
    return Binding && Binding->GetBoundBattleId()==Battle?Binding->GetBoundUnitId():FOGEntityId();
}
void AddPhysicalContact(TArray<FOGWorldPhysicalContact>& Contacts,const FOGEntityId& Id,AActor* Actor)
{
    if (Id.IsValid() && IsValid(Actor) && !Contacts.ContainsByPredicate([&](const auto& Contact)
        { return Contact.UnitId==Id && Contact.Body.Get()==Actor; }))
        Contacts.Add(FOGWorldPhysicalContact{Id,TWeakObjectPtr<AActor>(Actor)});
}
bool KeepEligiblePhysicalContacts(const FOGTurnBattle& Battle,const FOGResolvedCombatAction& Root,
    TArray<FOGWorldPhysicalContact>& Contacts,FString& Error)
{
    TArray<FOGEntityId> Ids,Eligible;
    for (const auto& Contact:Contacts) Ids.AddUnique(Contact.UnitId);
    if (!Battle.FilterWorldContacts(Root,Ids,Eligible,Error)) return false;
    Contacts.RemoveAll([&](const auto& Contact){return !Eligible.Contains(Contact.UnitId);});
    return true;
}
bool VisibleBetween(UWorld* World,AActor* Source,AActor* Target,const FVector& From,const FVector& To,
    ECollisionChannel Channel,const AActor* AlsoIgnore=nullptr)
{
    if (!World || !Source || !Target) return false;
    bool Visible=false; FString Error;
    return FOGNativeCombatSpatialQuery::LineOfSight(*World,*Source,*Target,From,To,Channel,false,Visible,Error,AlsoIgnore) && Visible;
}
}
AOGNativeWorldProjectile::AOGNativeWorldProjectile()
{
    PrimaryActorTick.bCanEverTick=true;
    SphereCollision=CreateDefaultSubobject<USphereComponent>(TEXT("SourceCollision"));
    BoxCollision=CreateDefaultSubobject<UBoxComponent>(TEXT("SourceBoxCollision"));
    CapsuleCollision=CreateDefaultSubobject<UCapsuleComponent>(TEXT("SourceCapsuleCollision"));
    Collision=SphereCollision; RootComponent=Collision;
    BoxCollision->SetupAttachment(Collision); CapsuleCollision->SetupAttachment(Collision);
    BoxCollision->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    CapsuleCollision->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Visual=CreateDefaultSubobject<UStaticMeshComponent>(TEXT("SourceVisual")); Visual->SetupAttachment(Collision);
    Visual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Movement=CreateDefaultSubobject<UProjectileMovementComponent>(TEXT("SourceMovement")); Movement->SetUpdatedComponent(Collision);
    Movement->bRotationFollowsVelocity=true; Movement->bShouldBounce=false;
    Collision->OnComponentHit.AddDynamic(this,&ThisClass::OnPhysicalHit);
    BoxCollision->OnComponentHit.AddDynamic(this,&ThisClass::OnPhysicalHit);
    CapsuleCollision->OnComponentHit.AddDynamic(this,&ThisClass::OnPhysicalHit);
}
bool AOGNativeWorldProjectile::InitializeAcceptedStep(UOGWorldAbilityExecutionComponent* InSource,
    const FOGEntityId& Cast,int32 Step,const FOGWorldAbilityStep& Spec,const FVector& Direction,FString& Error)
{
    auto* Mesh=Spec.ProjectileMesh.LoadSynchronous();
    if (!InSource || !Cast.IsValid() || Step<0 || !Mesh ||
        Direction.ContainsNaN() || Direction.IsNearlyZero() ||
        !FMath::IsFinite(Spec.ProjectileSpeed) || Spec.ProjectileSpeed<=0.f ||
        !FMath::IsFinite(Spec.RangeCentimeters) || Spec.RangeCentimeters<=0.f ||
        !FMath::IsFinite(Spec.RadiusCentimeters) || Spec.RadiusCentimeters<0.f ||
        (Spec.RadiusCentimeters==0.f && Spec.ProjectileTrajectory.Shape!=EOGWorldProjectileShape::Box) ||
        !FMath::IsFinite(Spec.ProjectileGravityScale) ||
        Spec.ClosesAtMilliseconds<=Spec.OpensAtMilliseconds)
    { Error=TEXT("Projectile requires its accepted cast, original installed visual, valid geometry and authored timing."); return false; }
    Source=InSource; CastId=Cast; StepIndex=Step;
    LaunchOrigin=GetActorLocation(); MaximumTravelCentimeters=Spec.RangeCentimeters;
    if (!ConfigureTrajectory(Spec,InSource->Root,InSource->BattleId,Error)) return false;
    Collision->SetCollisionProfileName(Spec.ProjectileCollisionProfile);
    Collision->SetNotifyRigidBodyCollision(true); Collision->IgnoreActorWhenMoving(InSource->GetOwner(),true);
    Visual->SetStaticMesh(Mesh); Visual->SetRelativeTransform(Spec.ProjectileMeshTransform);
    Movement->InitialSpeed=Spec.ProjectileSpeed; Movement->MaxSpeed=Spec.ProjectileSpeed;
    Movement->ProjectileGravityScale=Spec.ProjectileGravityScale; Movement->Velocity=Direction.GetSafeNormal()*Spec.ProjectileSpeed;
    RecoveryRemainingLife=(Spec.ClosesAtMilliseconds-Spec.OpensAtMilliseconds)/1000.0f;
    bRecoveryPaused=false;
    SetLifeSpan(RecoveryRemainingLife); return true;
}
void AOGNativeWorldProjectile::SetAcceptedRemainingLife(float Seconds)
{
    // Unreal treats SetLifeSpan(0) as an infinite lifetime, not immediate expiry.
    // A late projectile with no remaining authored contact window must not persist.
    if (!FMath::IsFinite(Seconds) || Seconds<=0.f)
    {
        RecoveryRemainingLife=0.f;
        Destroy();
        return;
    }
    RecoveryRemainingLife=Seconds;
    SetLifeSpan(bRecoveryPaused?0.f:RecoveryRemainingLife);
}
bool AOGNativeWorldProjectile::CaptureCheckpoint(FOGNativeProjectileCheckpoint& Out) const
{
    if (!Source.IsValid() || !CastId.IsValid() || StepIndex<0 || !Movement || IsActorBeingDestroyed()) return false;
    Out.StepIndex=StepIndex; Out.Transform=GetActorTransform(); Out.Velocity=Movement->Velocity;
    Out.LaunchOrigin=LaunchOrigin;
    Out.GuidanceTargetId=GuidanceTargetId; Out.bGuidanceHolding=bGuidanceHolding;
    Out.RemainingLifeSeconds=bRecoveryPaused?RecoveryRemainingLife:GetLifeSpan();
    // Checkpoints must never persist an already expired or nonphysical missile.
    return FMath::IsFinite(Out.RemainingLifeSeconds) && Out.RemainingLifeSeconds>0.f &&
        !Out.Velocity.ContainsNaN() && !Out.LaunchOrigin.ContainsNaN() &&
        !Out.Transform.ContainsNaN() && FMath::IsFinite(Movement->MaxSpeed) &&
        Movement->MaxSpeed>0.f &&
        Out.Velocity.SizeSquared()<=FMath::Square(Movement->MaxSpeed*1.01f) && HasOriginalCollisionGeometry();
}
bool AOGNativeWorldProjectile::RestoreCheckpoint(const FOGNativeProjectileCheckpoint& State,FString& Error)
{
    // Never restore an invalid or already out-of-range missile into the live
    // encounter. The original launch origin is authoritative across recovery.
    if (!Source.IsValid() || Source->GetActiveCastId()!=CastId ||
        State.StepIndex!=StepIndex || State.Transform.ContainsNaN() ||
        State.Velocity.ContainsNaN() || State.LaunchOrigin.ContainsNaN() ||
        !FMath::IsFinite(State.RemainingLifeSeconds) ||
        State.RemainingLifeSeconds<=0.f ||
        !Movement || !FMath::IsFinite(Movement->MaxSpeed) || Movement->MaxSpeed<=0.f ||
        !State.Transform.GetScale3D().Equals(FVector::OneVector) || !HasOriginalCollisionGeometry() ||
        State.GuidanceTargetId!=GuidanceTargetId ||
        (State.bGuidanceHolding && Trajectory.OnTargetUnavailable!=EOGWorldProjectileTargetLoss::HoldPosition) ||
        State.Velocity.SizeSquared()>FMath::Square(Movement->MaxSpeed*1.01f) ||
        !FMath::IsFinite(MaximumTravelCentimeters) || MaximumTravelCentimeters<=0.f ||
        FVector::DistSquared(State.LaunchOrigin,State.Transform.GetLocation())>
            FMath::Square(MaximumTravelCentimeters))
    { Error=TEXT("Saved projectile has no matching live cast, valid geometry, range or remaining lifetime."); return false; }
    SetActorTransform(State.Transform,false,nullptr,ETeleportType::TeleportPhysics);
    LaunchOrigin=State.LaunchOrigin; Movement->Velocity=State.Velocity;
    bGuidanceHolding=State.bGuidanceHolding;
    bRecoveryPaused=Source.IsValid() && Source->IsRecoveryPaused(); RecoveryRemainingLife=State.RemainingLifeSeconds;
    Movement->SetComponentTickEnabled(!bRecoveryPaused && !bGuidanceHolding); SetLifeSpan(bRecoveryPaused?0:RecoveryRemainingLife);
    return true;
}
void AOGNativeWorldProjectile::OnPhysicalHit(UPrimitiveComponent* HitComponent,AActor* Other,UPrimitiveComponent*,FVector,const FHitResult& Hit)
{
    if (HitComponent!=Collision.Get() || !Hit.bBlockingHit) return;
    if (bIndependent)
    {
        if (bIndependentPublished && !bIndependentPaused && IndependentRuntime.IsValid() && (!Other || Other!=GetOwner()))
            IndependentRuntime->HandlePhysicalHit(*this,Hit);
        return;
    }
    if (Other==GetOwner() || (Source.IsValid() && Source->IsRecoveryPaused())) return;
    // A projectile must never outlive its original authoritative cast.
    if (!Source.IsValid() || Source->GetActiveCastId()!=CastId)
    { Destroy(); return; }
    // The actual collision point is authoritative for the projectile's
    // source-authored maximum range. The moving sphere's centre can still be
    // within range when its leading surface strikes an actor beyond it.
    // A recovered projectile retains its original LaunchOrigin.
    const FVector ContactPoint=Hit.bBlockingHit && !Hit.ImpactPoint.ContainsNaN()
        ? Hit.ImpactPoint : GetActorLocation();
    if (MaximumTravelCentimeters<=0.f || ContactPoint.ContainsNaN() || LaunchOrigin.ContainsNaN() ||
        FVector::DistSquared(LaunchOrigin,ContactPoint)>
            FMath::Square(MaximumTravelCentimeters))
    {
        Destroy();
        return;
    }
    if (Source.IsValid())
    {
        FString Error;
        Source->CommitProjectileContact(this,CastId,StepIndex,Other,ContactPoint,Error);
    }
    Destroy();
}
void AOGNativeWorldProjectile::Tick(float Delta)
{
    Super::Tick(Delta);
    if (bIndependent)
    {
        if (!IndependentRuntime.IsValid()) { SetIndependentProjection(bIndependentPublished,true); return; }
        const auto Flight=IndependentRuntime->Flights.FindRef(IndependentProjectileId);
        if (!Flight || Flight->Actor.Get()!=this) { SetIndependentProjection(bIndependentPublished,true); return; }
        SetIndependentProjection(Flight->bPublished,!IndependentRuntime->CanSimulate(*Flight));
        FOGIndependentProjectileCheckpoint Physical; FString Error;
        if (!CaptureIndependent(Physical,Error))
        { SetIndependentProjection(Flight->bPublished,true); IndependentRuntime->Status=Error; return; }
        if (!bIndependentPaused)
        {
            const auto* Battle=IndependentRuntime->Core.IsValid()?IndependentRuntime->Core->GetOwnedLuminousTurnBattle():nullptr;
            FVector Steering=FVector::ZeroVector;
            if (!Battle)
            { SetIndependentProjection(Flight->bPublished,true); IndependentRuntime->Status=TEXT("Independent flight lost its canonical encounter."); return; }
            // Avoid touching the field projection for legacy/nonsteering battles.
            TArray<FOGNativeFieldInstance> Fields; Battle->GetNativeFields(Fields);
            const bool HasSteering=Fields.ContainsByPredicate([&](const auto& Field)
            { const auto* Spec=Battle->FindNativeFieldDefinition(Field.DefinitionId); return Spec && Spec->HasProjectileSteering(); });
            if (HasSteering)
            {
                auto* NativeFields=GetWorld()->GetSubsystem<UOGNativeBattlefieldSubsystem>();
                if (!NativeFields || !NativeFields->ResolveProjectileSteering(*Battle,IndependentProjectileId,GetActorLocation(),Steering,Error))
                { SetIndependentProjection(Flight->bPublished,true); IndependentRuntime->Status=Error.IsEmpty()?TEXT("The actual steering field is unavailable."):Error; return; }
            }
            const FVector PriorVelocity=Movement->Velocity;
            if (!UpdateGuidance(Delta,Error) ||
                (!bGuidanceHolding && !FOGNativeCombatFieldSpecification::ApplyProjectileSteering(Steering,Delta,Movement->Velocity,Error)))
            { Movement->Velocity=PriorVelocity; SetIndependentProjection(Flight->bPublished,true); IndependentRuntime->Status=Error; return; }
            if (!ActiveSolidTransits.IsEmpty() && !Movement->Velocity.GetSafeNormal().Equals(PriorVelocity.GetSafeNormal(),UE_DOUBLE_SMALL_NUMBER))
            { Movement->Velocity=PriorVelocity; SetIndependentProjection(Flight->bPublished,true);
              IndependentRuntime->Status=TEXT("Redirected in-material travel requires a newly accepted physical interval."); return; }
            // Existing custody captures this exact trajectory, including a save
            // between steering and collision. A field cannot manufacture a hit.
            IndependentVelocity=Movement->Velocity;
            if (!ActiveSolidTransits.IsEmpty() && !AdvanceSolidTransit(Delta,Flight->View,Error))
            { SetIndependentProjection(Flight->bPublished,true); IndependentRuntime->Status=Error; return; }
        }
        if (!bIndependentPaused &&
            FVector::DistSquared(LaunchOrigin,GetActorLocation())>FMath::Square(MaximumTravelCentimeters))
            IndependentRuntime->HandleRangeExhausted(*this);
        return;
    }
    if (!Source.IsValid() || Source->GetActiveCastId()!=CastId)
    { Destroy(); return; }
    const bool bShouldPause=Source->IsRecoveryPaused();
    if (bShouldPause!=bRecoveryPaused)
    {
        bRecoveryPaused=bShouldPause;
        Movement->SetComponentTickEnabled(!bRecoveryPaused);
        // Unreal's actor lifespan timer continues while the encounter is
        // paused unless explicitly suspended; preserve the remaining window.
        SetLifeSpan(bRecoveryPaused?0.f:RecoveryRemainingLife);
    }
    if (bRecoveryPaused) return;
    FString GuidanceError;
    if (!UpdateGuidance(Delta,GuidanceError))
    { Movement->SetComponentTickEnabled(false); if (Source.IsValid()) Source->Status=GuidanceError; return; }
    if (FMath::IsFinite(Delta) && Delta>0.f)
        RecoveryRemainingLife=FMath::Max(0.f,RecoveryRemainingLife-Delta);
    if (!FMath::IsFinite(RecoveryRemainingLife) || RecoveryRemainingLife<=0.f ||
        GetActorLocation().ContainsNaN() || Movement->Velocity.ContainsNaN() ||
        FVector::DistSquared(LaunchOrigin,GetActorLocation())>FMath::Square(MaximumTravelCentimeters))
        Destroy();
}
void AOGNativeWorldProjectile::EndPlay(const EEndPlayReason::Type Reason)
{
    if (bIndependent && IndependentRuntime.IsValid()) IndependentRuntime->HandleProjectionEnd(*this);
    Super::EndPlay(Reason);
}

bool AOGNativeWorldProjectile::InitializeIndependent(UOGNativeWorldProjectileSubsystem& Runtime,
    const FOGWorldProjectileView& Projectile,const FOGWorldAbilityStep& Spec,const FOGResolvedCombatAction& Accepted,UStaticMesh* Mesh,
    AActor* OriginalSource,FString& Error)
{
    if (!Projectile.ProjectileId.IsValid() || !Projectile.CastId.IsValid() || Projectile.StepIndex<0 || !Mesh ||
        !Spec.IsProjectileDeliveryIndex(Projectile.DeliveryIndex) ||
        Spec.Delivery!=EOGWorldAbilityDelivery::Projectile ||
        Spec.ProjectileLifecycle.Lifetime!=EOGWorldProjectileLifetime::Independent ||
        !Spec.ProjectileLifecycle.Validate(Error) || Projectile.LaunchOrigin.ContainsNaN() ||
        Projectile.LaunchDirection.ContainsNaN() || !Projectile.LaunchDirection.IsNormalized() ||
        !FMath::IsFinite(Spec.ProjectileSpeed) || Spec.ProjectileSpeed<=0.f ||
        !FMath::IsFinite(Spec.RadiusCentimeters) || Spec.RadiusCentimeters<0.f ||
        (Spec.RadiusCentimeters==0.f && Spec.ProjectileTrajectory.Shape!=EOGWorldProjectileShape::Box) ||
        !FMath::IsFinite(Spec.RangeCentimeters) || Spec.RangeCentimeters<=0.f ||
        !FMath::IsFinite(Spec.ProjectileGravityScale))
    { if (Error.IsEmpty()) Error=TEXT("Independent native projectile requires its exact authored physical source and accepted trajectory."); return false; }
    FCollisionResponseTemplate Profile;
    if (!UCollisionProfile::Get() || !UCollisionProfile::Get()->GetProfileTemplate(Spec.ProjectileCollisionProfile,Profile) ||
        (Profile.CollisionEnabled!=ECollisionEnabled::QueryOnly && Profile.CollisionEnabled!=ECollisionEnabled::QueryAndPhysics))
    { Error=TEXT("Independent native projectile requires its installed authored query-collision profile."); return false; }
    IndependentRuntime=&Runtime; IndependentProjectileId=Projectile.ProjectileId; bIndependent=true;
    CastId=Projectile.CastId; StepIndex=Projectile.StepIndex; LaunchOrigin=Projectile.LaunchOrigin;
    MaximumTravelCentimeters=Spec.RangeCentimeters; Source.Reset();
    SetLifeSpan(0); SetActorHiddenInGame(true); SetActorEnableCollision(false);
    if (Accepted.ActionId!=Projectile.CastId || Accepted.SourceUnitId!=Projectile.SourceUnitId ||
        Accepted.SkillId!=Projectile.SkillId || !ConfigureTrajectory(Spec,Accepted,Runtime.BattleId,Error))
    { if (Error.IsEmpty()) Error=TEXT("The guided delivery has no retained accepted source action."); return false; }
    Collision->SetCollisionProfileName(Spec.ProjectileCollisionProfile);
    Collision->SetNotifyRigidBodyCollision(true);
    Collision->bReturnMaterialOnMove=true;
    IndependentCollisionProfile=Collision->GetCollisionProfileName();
    IndependentCollisionRadius=Spec.RadiusCentimeters;
    IndependentCollisionEnabled=static_cast<uint8>(Profile.CollisionEnabled);
    IndependentCollisionObjectType=Collision->GetCollisionObjectType(); IndependentCollisionResponses.Reset();
    for (int32 Channel=0;Channel<static_cast<int32>(ECC_OverlapAll_Deprecated);++Channel)
        IndependentCollisionResponses.Add(Collision->GetCollisionResponseToChannel(static_cast<ECollisionChannel>(Channel)));
    if (OriginalSource && Projectile.OwnershipTransfers.IsEmpty()) Collision->IgnoreActorWhenMoving(OriginalSource,true);
    Visual->SetStaticMesh(Mesh); Visual->SetRelativeTransform(Spec.ProjectileMeshTransform);
    IndependentMesh=Mesh; IndependentVisualTransform=Spec.ProjectileMeshTransform;
    IndependentSpeed=Spec.ProjectileSpeed; IndependentGravityScale=Spec.ProjectileGravityScale;
    Movement->InitialSpeed=Spec.ProjectileSpeed; Movement->MaxSpeed=Spec.ProjectileSpeed;
    Movement->ProjectileGravityScale=Spec.ProjectileGravityScale;
    // The blocking callback must observe velocity before the engine stops
    // non-bouncing movement at the end of the incoming sweep.
    Movement->bSimulationUseScopedMovement=false;
    IndependentVelocity=Projectile.LaunchDirection*Spec.ProjectileSpeed;
    Movement->Velocity=IndependentVelocity; Movement->SetComponentTickEnabled(false);
    bIndependentPublished=false; bIndependentPaused=true;
    return true;
}
void AOGNativeWorldProjectile::SetIndependentProjection(bool Published,bool Paused)
{
    if (!bIndependent || !Movement) return;
    Paused|=!Published;
    if (Paused && !bIndependentPaused) IndependentVelocity=Movement->Velocity;
    if (!Paused && bIndependentPaused)
    {
        Movement->SetUpdatedComponent(Collision);
        Movement->Velocity=IndependentVelocity;
    }
    bIndependentPublished=Published; bIndependentPaused=Paused;
    SetActorHiddenInGame(!Published); SetActorEnableCollision(Published && !Paused);
    Movement->SetComponentTickEnabled(Published && !Paused && !bGuidanceHolding && ActiveSolidTransits.IsEmpty());
    if (Paused) ClearSolidIgnores();
    SetLifeSpan(0); // Only the canonical World clock owns independent expiry.
}
bool AOGNativeWorldProjectile::CaptureIndependent(FOGIndependentProjectileCheckpoint& Out,FString& Error) const
{
    if (!bIndependent || !Movement || !IndependentProjectileId.IsValid())
    { Error=TEXT("The independent projectile has no issued native physical state."); return false; }
    Out.Transform=GetActorTransform(); Out.Velocity=bIndependentPaused?IndependentVelocity:Movement->Velocity;
    if (Out.Transform.ContainsNaN() || !Out.Transform.GetRotation().IsNormalized() ||
        Out.Velocity.ContainsNaN() || !FMath::IsFinite(Movement->MaxSpeed) || Movement->MaxSpeed<=0 ||
        Out.Velocity.SizeSquared()>FMath::Square(Movement->MaxSpeed*1.01f))
    { Error=TEXT("The independent projectile has nonfinite or unauthored physical motion."); return false; }
    if (!HasOriginalCollisionGeometry() || !Out.Transform.GetScale3D().Equals(FVector::OneVector) ||
        Movement->MaxSpeed!=IndependentSpeed ||
        Movement->ProjectileGravityScale!=IndependentGravityScale || !Visual || !IndependentMesh.IsValid() ||
        Visual->GetStaticMesh()!=IndependentMesh.Get() || !Visual->GetRelativeTransform().Equals(IndependentVisualTransform) ||
        Collision->GetCollisionProfileName()!=IndependentCollisionProfile ||
        Collision->GetCollisionObjectType()!=IndependentCollisionObjectType ||
        IndependentCollisionResponses.Num()!=static_cast<int32>(ECC_OverlapAll_Deprecated))
    { Error=TEXT("The independent flight's original native collision representation changed."); return false; }
    for (int32 Channel=0;Channel<static_cast<int32>(ECC_OverlapAll_Deprecated);++Channel)
        if (Collision->GetCollisionResponseToChannel(static_cast<ECollisionChannel>(Channel))!=IndependentCollisionResponses[Channel])
        { Error=TEXT("The independent flight's authored native collision responses changed."); return false; }
    Out.bHasCollisionWitness=true; Out.CollisionProfile=IndependentCollisionProfile;
    Out.CollisionRadius=IndependentCollisionRadius; Out.CollisionEnabled=IndependentCollisionEnabled;
    Out.CollisionShape=Trajectory.Shape; Out.CollisionBoxHalfExtents=Trajectory.BoxHalfExtents;
    Out.CollisionCapsuleHalfHeight=Trajectory.CapsuleHalfHeight;
    Out.GuidanceTargetId=GuidanceTargetId; Out.bGuidanceHolding=bGuidanceHolding;
    Out.CollisionObjectType=IndependentCollisionObjectType; Out.CollisionResponses=IndependentCollisionResponses;
    Out.ActiveSolidTransits=ActiveSolidTransits;
    return true;
}
bool AOGNativeWorldProjectile::RestoreIndependent(const FOGIndependentProjectileCheckpoint& Saved,FString& Error)
{
    if (!bIndependent || IndependentProjectileId!=Saved.Projectile.ProjectileId || CastId!=Saved.Projectile.CastId ||
        StepIndex!=Saved.Projectile.StepIndex || !Movement || Saved.Transform.ContainsNaN() ||
        !Saved.Transform.GetRotation().IsNormalized() || Saved.Velocity.ContainsNaN() ||
        Saved.Velocity.SizeSquared()>FMath::Square(Movement->MaxSpeed*1.01f) || !Saved.bHasCollisionWitness ||
        Saved.CollisionProfile!=IndependentCollisionProfile || Saved.CollisionEnabled!=IndependentCollisionEnabled ||
        Saved.CollisionObjectType!=IndependentCollisionObjectType || Saved.CollisionResponses!=IndependentCollisionResponses ||
        !HasOriginalCollisionGeometry() || Saved.CollisionRadius!=IndependentCollisionRadius ||
        Saved.CollisionShape!=Trajectory.Shape || Saved.CollisionBoxHalfExtents!=Trajectory.BoxHalfExtents ||
        Saved.CollisionCapsuleHalfHeight!=Trajectory.CapsuleHalfHeight || Saved.GuidanceTargetId!=GuidanceTargetId ||
        (Saved.bGuidanceHolding && Trajectory.OnTargetUnavailable!=EOGWorldProjectileTargetLoss::HoldPosition))
    { Error=TEXT("Independent projectile recovery does not match its exact issued physical state."); return false; }
    // Recovery may restore the captured position, but it may not invent
    // a new component, changed geometry or an uncommitted transit.
    for (const auto Order:Saved.ActiveSolidTransits)
    {
        const auto* Pass=Saved.Projectile.BodyPasses.FindByPredicate([&](const auto& P){return P.Observation==Order;});
        if (!Pass || !Pass->bHasSolidTraversal || !Pass->SolidTraversal.ContainsCenter(Saved.Transform.GetLocation()) ||
            !OGWorldSolidTraversal::Resolve(GetWorld(),Pass->SolidTraversal))
        { Error=TEXT("Recovered solid transit awaits its exact original collision geometry."); return false; }
    }
    SetIndependentProjection(false,true);
    ActiveSolidTransits=Saved.ActiveSolidTransits;
    SetActorTransform(Saved.Transform,false,nullptr,ETeleportType::TeleportPhysics);
    LaunchOrigin=Saved.Projectile.LaunchOrigin; IndependentVelocity=Saved.Velocity; Movement->Velocity=Saved.Velocity;
    bGuidanceHolding=Saved.bGuidanceHolding;
    bGuidanceSuppressed=Saved.Projectile.bGuidanceSuppressed;
    return true;
}
UOGWorldAbilityExecutionComponent::UOGWorldAbilityExecutionComponent()
{
    PrimaryComponentTick.bCanEverTick=true; PrimaryComponentTick.TickGroup=TG_PostPhysics;
}
void UOGWorldAbilityExecutionComponent::BeginPlay()
{
    Super::BeginPlay(); FString Error; ResolveRuntime(Error);
    if (auto* Motion=WorldMotion(GetOwner())) AddTickPrerequisiteComponent(Motion);
    if (auto* Actions=GetOwner()?GetOwner()->FindComponentByClass<UOGWorldActionRuntimeComponent>():nullptr)
        Actions->OnAuthoredActionEnded.AddUObject(this,&ThisClass::CancelActiveCast);
}
bool UOGWorldAbilityExecutionComponent::ResolveRuntime(FString& Error)
{
    auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Binding=GetOwner()?GetOwner()->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>():nullptr;
    if (!Core.IsValid() || !Core->IsCoreReady() || !Binding || !Binding->GetBoundUnitId().IsValid() ||
        !Core->GetOwnedLuminousTurnBattle() || Binding->GetBoundBattleId()!=Core->GetOwnedLuminousTurnBattle()->GetState().BattleId)
    { Error=TEXT("World ability runner requires its real bound native combat body."); return false; }
    return true;
}
USceneComponent* UOGWorldAbilityExecutionComponent::TracePart(const FOGWorldAbilityStep& Step,FName& Start,FName& End,FString& Error) const
{
    Start=Step.StartSocket; End=Step.EndSocket.IsNone()?Step.StartSocket:Step.EndSocket; auto* Motion=WorldMotion(GetOwner());
    if (Motion)
    {
        if (const auto* Alias=Motion->SharedSourceBoneAliases.Find(Start)) Start=*Alias;
        if (const auto* Alias=Motion->SharedSourceBoneAliases.Find(End)) End=*Alias;
    }
    TArray<USceneComponent*> Parts; if (GetOwner()) GetOwner()->GetComponents<USceneComponent>(Parts);
    if (!Step.TraceComponentName.IsNone())
    {
        auto Matches=Parts.FilterByPredicate([&](const auto* P){return P && P->GetFName()==Step.TraceComponentName;});
        if (Matches.Num()==1 && Matches[0]->DoesSocketExist(Start) && Matches[0]->DoesSocketExist(End)) return Matches[0];
    }
    else
    {
        if (Motion) for (const auto& Ref:Motion->GetNativeParts())
            if (auto* Part=Ref.Get(); Part && Part->DoesSocketExist(Start) && Part->DoesSocketExist(End)) return Part;
        if (auto* Character=Cast<ACharacter>(GetOwner()))
            if (Character->GetMesh() && Character->GetMesh()->DoesSocketExist(Start) && Character->GetMesh()->DoesSocketExist(End))
                return Character->GetMesh();
    }
    Error=TEXT("Authored physical trace sockets do not exist on the connected actual rig."); return nullptr;
}
bool UOGWorldAbilityExecutionComponent::HasStartControl(const FOGEntityId& Source,bool FromAI) const
{
    const auto* Pawn=Cast<APawn>(GetOwner());
    const bool Human=Pawn && Cast<APlayerController>(Pawn->GetController());
    auto* GI=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    const auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    const auto* Party=GetWorld()?GetWorld()->GetSubsystem<UOGWorldPartyExecutionSubsystem>():nullptr;
    if (!FromAI && Party && Party->OwnsPendingAssist(GetOwner(),Source)) return true;
    return FromAI?!Human:(Human && Session && Core.IsValid() && Core->GetOwnedBattleRulerId()==Session->BoundRulerId &&
        (Source==Session->SelectedManifestationId || Source==Session->BoundRulerId));
}
bool UOGWorldAbilityExecutionComponent::ResolveProjectileLaunchOrigin(const FOGWorldAbilityStep& Step,
    FVector& Origin,FString& Error) const
{
    if (!GetOwner()) { Error=TEXT("World projectile needs its actual source body."); return false; }
    Origin=GetOwner()->GetActorLocation();
    if (!Step.StartSocket.IsNone())
    {
        FName Start,End;
        const auto* Part=TracePart(Step,Start,End,Error);
        if (!Part) return false;
        Origin=Part->GetSocketLocation(Start);
    }
    if (Origin.ContainsNaN()) { Error=TEXT("World projectile launch location is invalid."); return false; }
    return true;
}
bool UOGWorldAbilityExecutionComponent::ReadAuthoredTargetApproach(const FOGWorldAbilitySpecification& Spec,
    AActor& Focus,bool& bNeedsApproach,float& AcceptanceRange,FString& Error) const
{
    bNeedsApproach=false; AcceptanceRange=0.f;
    auto* Owner=GetOwner();
    auto* World=GetWorld();
    if (!Owner || !World || Focus.GetWorld()!=World)
    { Error=TEXT("World aim needs the source and focus in the same actual world."); return false; }
    if (Owner==&Focus) return true;
    const FVector Root=Owner->GetActorLocation(),Target=Focus.GetActorLocation();
    if (Root.ContainsNaN() || Target.ContainsNaN())
    { Error=TEXT("World aim needs finite actor geometry."); return false; }
    bool bHasRange=false,bNeedsLineOfSight=false;
    for (const auto& Step:Spec.Steps)
    {
        // Keep authored melee approach range, but no instantaneous body line
        // can stand in for the future actual socket sweep's visibility.
        const bool bMelee=Step.Delivery==EOGWorldAbilityDelivery::MeleeSweep;
        FVector Origin=Root;
        if (Step.Delivery==EOGWorldAbilityDelivery::Projectile && !ResolveProjectileLaunchOrigin(Step,Origin,Error)) return false;
        if (!bMelee && Step.bRequireLineOfSight && !VisibleBetween(World,Owner,&Focus,Origin,Target,Step.VisibilityChannel))
        { bNeedsApproach=true; bNeedsLineOfSight=true; }
        if (Step.RangeCentimeters>0.f && FVector::DistSquared(Origin,Target)>FMath::Square(Step.RangeCentimeters))
        {
            bNeedsApproach=true;
            if (!bHasRange || Step.RangeCentimeters<AcceptanceRange) AcceptanceRange=Step.RangeCentimeters;
            bHasRange=true;
        }
    }
    // Navigation must not declare arrival merely because the body is
    // inside a radius the actual launch socket has not yet reached.
    if (bNeedsLineOfSight || (bHasRange && FVector::DistSquared(Root,Target)<=FMath::Square(AcceptanceRange)))
        AcceptanceRange=0.f;
    return true;
}
bool UOGWorldAbilityExecutionComponent::BeginNativeAction(const FOGResolvedCombatAction& Request,bool FromAI,
    FString& Error,const FOGPlayerBattleChoiceReview* Review)
{
    Error.Reset();
    if (bStartingNativeAction) { Error=TEXT("A native World start is already resolving."); return false; }
    if (!ResolveRuntime(Error)) return false;
    if (Core->IsNativeCombatHandoffPending())
    { Error=Core->NativeCombatHandoffStatus; if (Error.IsEmpty()) Error=TEXT("The committed encounter awaits interaction handoff."); return false; }
    if (Core->bSubmittingNativeAction)
    { Error=TEXT("The canonical encounter is still committing its previous action."); return false; }
    const auto* Battle=Core->GetOwnedLuminousTurnBattle();
    const auto OriginalBattle=Battle->GetState().BattleId;
    if (Review && (FromAI || !Review->bWorld || !Review->Matches(*Battle,GetOwner(),Request,true)))
    { Error=TEXT("The displayed World action changed before it started."); return false; }
    const TWeakObjectPtr<AActor> OriginalBody(GetOwner());
    const auto OriginalCore=Core;
    const auto* OriginalBinding=GetOwner()->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
    if (!OriginalBinding || !OriginalBinding->IsCurrentPhysicalBodyFor(OriginalBattle,Request.SourceUnitId) ||
        Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::World || !HasStartControl(Request.SourceUnitId,FromAI))
    { Error=TEXT("World command does not belong to this current connected actor."); return false; }
    const auto* OriginalPawn=Cast<APawn>(GetOwner());
    auto* Controller=OriginalPawn?OriginalPawn->GetController():nullptr;
    const TWeakObjectPtr<AController> OriginalController(Controller);
    const bool bHadController=Controller!=nullptr;
    if (HasActiveCast() && Battle->GetUnitWorldCast(Request.SourceUnitId)!=ActiveCast)
    {
        // Old local cleanup may publish callbacks that replace the encounter.
        TGuardValue<bool> CleanupGuard(bStartingNativeAction,true);
        EndLocalCast();
        if (!ResolveRuntime(Error)) return false;
        Battle=Core->GetOwnedLuminousTurnBattle();
    }
    // A starting-cast flag is itself an unsettled boundary. Synchronize before
    // raising it or freezing the exact World specification for this request.
    if (!OriginalBody.IsValid() || GetOwner()!=OriginalBody.Get() || Core!=OriginalCore ||
        Battle->GetState().BattleId!=OriginalBattle || Core->bSubmittingNativeAction)
    { Error=TEXT("World command lost its original owning body or encounter during cleanup."); return false; }
    // This is actual command staging: settle an independent field observation
    // before freezing the request or entering its wholly rollback-only preview.
    if (!Core->ObserveOwnedNativeFields(Error) || !ResolveRuntime(Error)) return false;
    Battle=Core->GetOwnedLuminousTurnBattle();
    const auto* ObservedPawn=Cast<APawn>(GetOwner());
    const auto* ObservedController=ObservedPawn?ObservedPawn->GetController():nullptr;
    const auto* ObservedBinding=GetOwner()?GetOwner()->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>():nullptr;
    if (!OriginalBody.IsValid() || GetOwner()!=OriginalBody.Get() || Core!=OriginalCore ||
        Battle->GetState().BattleId!=OriginalBattle || Battle->GetState().Status!=EOGTurnBattleStatus::Running ||
        Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::World || Core->bSubmittingNativeAction ||
        (bHadController && !OriginalController.IsValid()) || ObservedController!=OriginalController.Get() ||
        !ObservedBinding || !ObservedBinding->IsCurrentPhysicalBodyFor(OriginalBattle,Request.SourceUnitId) ||
        !HasStartControl(Request.SourceUnitId,FromAI))
    { Error=TEXT("Field observations replaced this World command's original body, control or encounter."); return false; }
    if (!Core->SynchronizeOwnedEarnedKits(Error) || !ResolveRuntime(Error)) return false;
    TGuardValue<bool> StartGuard(bStartingNativeAction,true);
    Battle=Core->GetOwnedLuminousTurnBattle();
    const auto* Binding=GetOwner()->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
    const auto* Unit=Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Request.SourceUnitId;});
    const auto* CurrentPawn=Cast<APawn>(GetOwner());
    const auto* CurrentController=CurrentPawn?CurrentPawn->GetController():nullptr;
    if (!OriginalBody.IsValid() || GetOwner()!=OriginalBody.Get() || Core!=OriginalCore ||
        (bHadController && !OriginalController.IsValid()) || CurrentController!=OriginalController.Get() ||
        Core->bSubmittingNativeAction || Battle->GetState().Status!=EOGTurnBattleStatus::Running ||
        Battle->GetState().BattleId!=OriginalBattle || !Unit || !Binding ||
        !Binding->IsCurrentPhysicalBodyFor(OriginalBattle,Request.SourceUnitId) ||
        Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::World)
    { Error=TEXT("World command source differs from this actual connected actor."); return false; }
    if (!HasStartControl(Unit->UnitEntityId,FromAI))
    { Error=TEXT("World command does not belong to this local player or canonical AI body."); return false; }
    if (Review && (Review->Cast!=ActiveCast || !Review->Matches(*Battle,GetOwner(),Request,true)))
    { Error=TEXT("Your action changed while preparing the next ability."); return false; }
    const auto* Spec=Battle->FindWorldAbility(*Unit,Request.SkillId);
    if (!Spec) { Error=TEXT("This skill's original World staging is not installed."); return false; }
    const auto FrozenSpec=*Spec;
    const FName Semantic=Battle->ResolveNativeAbilityMotion(*Unit,Request.SkillId);
    const auto Destination=Unit->SkillSet.IsUltimate(Request.SkillId)?EOGActionCancelDestination::Ultimate:EOGActionCancelDestination::Skill;
    for (const auto& Step:FrozenSpec.Steps)
    {
        if (Step.Delivery==EOGWorldAbilityDelivery::MeleeSweep)
        { FName Start,End; if (!TracePart(Step,Start,End,Error)) return false; }
        if (Step.Delivery==EOGWorldAbilityDelivery::Projectile)
        {
            if (!Step.ProjectileMesh.LoadSynchronous())
            { Error=TEXT("The original projectile mesh is unavailable."); return false; }
            if (!Step.StartSocket.IsNone())
            {
                FName Start,End;
                if (!TracePart(Step,Start,End,Error)) return false;
            }
        }
    }
    if (!Semantic.IsNone())
    {
        auto* Motion=WorldMotion(GetOwner());
        if (!Motion || !Motion->CanPlayAction(Semantic,TEXT("Combat"),false,1,NAME_None))
        { Error=TEXT("The original action motion is not connected to this actual rig."); return false; }
    }
    auto Pending=Request; if (!Pending.ActionId.IsValid()) Pending.ActionId=FOGEntityId::NewId();
    FPendingWorldStart Witness;
    Witness.Action=&Pending; Witness.Specification=&FrozenSpec; Witness.Battle=OriginalBattle;
    Witness.ReviewedChoice=Review;
    Witness.Controller=OriginalController; Witness.bHadController=bHadController; Witness.bFromAI=FromAI;
    // A held cast's owner-action-end reactions can perform canonical operations.
    // Evaluate those through the actual rollback-only owner before ending any
    // live action; a detached candidate has no authority for those operations.
    {
        TGuardValue<const FPendingWorldStart*> PreviewProof(PendingStart,&Witness);
        if (HasActiveCast())
        {
            if (!Core->PreviewOwnedWorldAbilityReplacement(*this,Pending,Error)) return false;
        }
        else if (!Battle->CanBeginWorldAbility(Pending,Error)) return false;
    }
    if (Review)
    {
        const auto* Current=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
        if (!Current || Review->Cast!=ActiveCast || !Review->Matches(*Current,GetOwner(),Pending,true))
        { Error=TEXT("Your action changed. The current cast was not interrupted."); return false; }
    }
    auto* Actions=GetOwner()->FindComponentByClass<UOGWorldActionRuntimeComponent>();
    if (Actions && Actions->HasActiveAction())
    {
        if (!Actions->CanCancelTo(Destination)) { Error=TEXT("Current action has no authored cancel window for this command."); return false; }
        Actions->EndAuthoredAction();
        if (HasActiveCast()) { Error=TEXT("The previous World cast could not be cancelled."); return false; }
    }
    else if (HasActiveCast())
    { Error=TEXT("Finish the active World action before starting another."); return false; }
    if (!Core.IsValid()) { Error=TEXT("World cast lost its canonical runtime."); return false; }
    TGuardValue<const FPendingWorldStart*> PendingProof(PendingStart,&Witness);
    if (!Core->BeginOwnedWorldAbility(*this,Pending,Error)) return false;
    // From this point the accepted cast owns publication, even if an
    // interaction handoff outlives the UI that requested the action.
    Witness.ReviewedChoice=nullptr;
    if (Core.IsValid() && Core->IsNativeCombatHandoffPending())
    {
        if (!Core->DeferCommittedWorldStart(*this,Pending.ActionId,Error)) Status=Error;
        else Status=TEXT("World cast is committed; its original runner awaits interaction handoff.");
        return true;
    }
    return AdoptCommittedNativeStart(Witness.Battle,Pending.ActionId,Error);
}
bool UOGWorldAbilityExecutionComponent::AdoptCommittedNativeStart(const FOGEntityId& AcceptedBattleId,
    const FOGEntityId& AcceptedCastId,FString& Error)
{
    if (Core.IsValid() && Core->IsNativeCombatHandoffPending())
    { Error=TEXT("The committed World cast still awaits interaction handoff."); return false; }
    if (HasActiveCast())
    {
        if (BattleId==AcceptedBattleId && ActiveCast==AcceptedCastId) return true;
        Error=TEXT("Another accepted cast already owns this native runner."); return false;
    }
    // The committed event may synchronously release or replace the encounter.
    const auto* AcceptedBattle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    FOGWorldAbilityCastView Accepted;
    if (!AcceptedBattle || AcceptedBattle->GetState().BattleId!=AcceptedBattleId ||
        !AcceptedBattle->ReadWorldCast(AcceptedCastId,Accepted) ||
        !GetOwner() || UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
            GetWorld(),AcceptedBattleId,Accepted.SourceUnitId)!=GetOwner() ||
        !AcceptedBattle->ReadWorldCastRecovery(AcceptedCastId,Root,Specification,Completed,StartedAt))
        return true;
    ActiveCast=AcceptedCastId; BattleId=AcceptedBattleId;
    SpawnedProjectiles.Reset(); PreviousStarts.Reset(); PreviousEnds.Reset();
    if (auto* CurrentActions=GetOwner()->FindComponentByClass<UOGWorldActionRuntimeComponent>())
    {
        auto State=Specification.TraversalAndCancel; State.ActionId=FName(*Root.SkillId.ToString());
        if (!CurrentActions->BeginCanonicalAuthoredAction(State,*Core.Get(),BattleId,ActiveCast))
        { Status=TEXT("World cast lost its authored action state."); CancelActiveCast(); return true; }
    }
    if (!TrackAcceptedMotion(Error))
    {
        // Already committed: cancel through canonical authority, never refund or apply packets locally.
        Status=Error; CancelActiveCast(); return true;
    }
    return true;
}
bool UOGWorldAbilityExecutionComponent::OwnsPendingStart(const FOGTurnBattle& Battle,
    const FOGResolvedCombatAction& Action) const
{
    if (!bStartingNativeAction || !PendingStart || PendingStart->Action!=&Action ||
        PendingStart->Battle!=Battle.GetState().BattleId || !PendingStart->Specification ||
        !HasStartControl(Action.SourceUnitId,PendingStart->bFromAI)) return false;
    // The replacement preview deliberately cancels the old cast in its
    // local candidate. Check skill/body/recipients, not that superseded cast.
    if (PendingStart->ReviewedChoice &&
        !PendingStart->ReviewedChoice->Matches(Battle,GetOwner(),Action,false)) return false;
    const auto* Binding=GetOwner()?GetOwner()->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>():nullptr;
    if (!Binding || !Binding->IsCurrentPhysicalBodyFor(PendingStart->Battle,Action.SourceUnitId)) return false;
    const auto* Pawn=Cast<APawn>(GetOwner());
    const auto* Controller=Pawn?Pawn->GetController():nullptr;
    if ((PendingStart->bHadController && !PendingStart->Controller.IsValid()) ||
        Controller!=PendingStart->Controller.Get()) return false;
    const auto* Unit=Battle.GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Action.SourceUnitId;});
    const auto* Spec=Unit?Battle.FindWorldAbility(*Unit,Action.SkillId):nullptr;
    return Spec && FOGWorldAbilitySpecification::StaticStruct()->CompareScriptStruct(Spec,PendingStart->Specification,0);
}
bool UOGWorldAbilityExecutionComponent::OwnsAcceptedImpact(const FOGEntityId& Battle,
    const FOGResolvedCombatAction& Accepted,int32 Step) const
{
    return BattleId==Battle && ActiveCast==Accepted.ActionId &&
        Root.SourceUnitId==Accepted.SourceUnitId && Root.SkillId==Accepted.SkillId &&
        Specification.Steps.IsValidIndex(Step) && !Completed.Contains(Step) && IsAcceptedBodyCurrent();
}
bool UOGWorldAbilityExecutionComponent::IsAcceptedBodyCurrent() const
{
    const auto* Binding=GetOwner()?GetOwner()->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>():nullptr;
    if (!ActiveCast.IsValid() || !Binding || !Binding->IsCurrentPhysicalBodyFor(BattleId,Root.SourceUnitId)) return false;
    if (!bTracksSourceMotion) return true; // Motionless source staging remains valid.
    if (!SourceMotion.IsValid() || WorldMotion(GetOwner())!=SourceMotion.Get()) return false;
    const auto& Parts=SourceMotion->GetNativeParts();
    if (Parts.Num()!=SourceParts.Num()) return false;
    for (int32 Index=0;Index<SourceParts.Num();++Index)
    {
        const auto& Accepted=SourceParts[Index];
        const auto* Part=Accepted.Part.Get();
        if (!Part || !Part->IsRegistered() || Part->GetOwner()!=GetOwner() ||
            Parts[Index].Get()!=Part || !Accepted.Mesh.IsValid() ||
            Part->GetSkeletalMeshAsset()!=Accepted.Mesh.Get()) return false;
    }
    // Natural finish permits later cosmetic playback on the same physical rig.
    return bSourceMotionFinished ||
        (SourceMotion->GetActiveCombatReceipt()==ActiveCast &&
         SourceMotion->CurrentAction==SourceMotionAction && SourceMotion->CurrentMotionId==SourceMotionId &&
         SourceMotion->GetPlaybackGeneration()==SourcePlaybackGeneration);
}
void UOGWorldAbilityExecutionComponent::ClearSourceMotionTracking()
{
    if (SourceMotion.IsValid())
    {
        SourceMotion->OnNativeMotionFinished.RemoveAll(this);
        RemoveTickPrerequisiteComponent(SourceMotion.Get());
    }
    // Registered parts may already have changed. Release the original prerequisites.
    for (const auto& Accepted:SourceParts)
        if (Accepted.Part.IsValid()) RemoveTickPrerequisiteComponent(Accepted.Part.Get());
    SourceParts.Reset(); SourceMotion.Reset(); SourceMotionAction=SourceMotionId=NAME_None;
    SourcePlaybackGeneration=0; bSourceMotionFinished=false; bTracksSourceMotion=false;
}
bool UOGWorldAbilityExecutionComponent::CaptureSourceRig(UOGSharedMotionControllerComponent& Motion,FString& Error)
{
    TArray<FAcceptedNativePart> Captured;
    for (USkeletalMeshComponent* Part:Motion.GetNativeParts())
    {
        if (!IsValid(Part) || !Part->IsRegistered() || Part->GetOwner()!=GetOwner() || !Part->GetSkeletalMeshAsset())
        { Error=TEXT("Accepted World action requires its actual registered native rig."); return false; }
        FAcceptedNativePart Entry; Entry.Part=Part; Entry.Mesh=Part->GetSkeletalMeshAsset();
        Captured.Add(MoveTemp(Entry));
    }
    if (Captured.IsEmpty())
    { Error=TEXT("Accepted World action has no connected native parts."); return false; }
    SourceMotion=&Motion; SourceParts=MoveTemp(Captured); bTracksSourceMotion=true;
    SourceMotionAction=Motion.CurrentAction; SourceMotionId=Motion.CurrentMotionId;
    SourcePlaybackGeneration=Motion.GetPlaybackGeneration();
    Motion.OnNativeMotionFinished.AddUObject(this,&ThisClass::HandleSourceMotionFinished);
    AddTickPrerequisiteComponent(&Motion);
    for (const auto& Accepted:SourceParts) AddTickPrerequisiteComponent(Accepted.Part.Get());
    return true;
}
bool UOGWorldAbilityExecutionComponent::TrackAcceptedMotion(FString& Error)
{
    ClearSourceMotionTracking();
    auto* Motion=WorldMotion(GetOwner());
    if (Motion && !Motion->CurrentMotionId.IsNone() && Motion->GetActiveCombatReceipt()==ActiveCast &&
        (Specification.MotionSemantic.IsNone() || Motion->CurrentAction==Specification.MotionSemantic))
        return CaptureSourceRig(*Motion,Error);
    const auto* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    const auto* Unit=Battle?Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Root.SourceUnitId;}):nullptr;
    if (!Specification.MotionSemantic.IsNone() ||
        (Unit && !Battle->ResolveNativeAbilityMotion(*Unit,Root.SkillId).IsNone()))
    { Error=TEXT("Accepted World action has no matching source motion and receipt on its actual body."); return false; }
    return true; // Motionless source staging remains valid.
}
void UOGWorldAbilityExecutionComponent::HandleSourceMotionFinished(
    UOGSharedMotionControllerComponent* Source,FName Action,FName MotionId)
{
    // An explicit interruption can broadcast the same generic finishing
    // notification. Only the original clip's actual end releases its lease.
    if (Source && Source==SourceMotion.Get() && Action==SourceMotionAction && MotionId==SourceMotionId &&
        Source->IsDispatchingNaturalCombatPlaybackEnd(ActiveCast,MotionId,TOptional<uint64>(SourcePlaybackGeneration)))
        bSourceMotionFinished=true;
}
bool UOGWorldAbilityExecutionComponent::IsRecoveryPaused() const
{ return Core.IsValid() && (Core->IsNativeEncounterAwaitingWorldRebind() || Core->IsNativeCombatHandoffPending()); }
void UOGWorldAbilityExecutionComponent::CapturePresentationCheckpoint(FOGWorldCastPresentationCheckpoint& Out) const
{
    Out=FOGWorldCastPresentationCheckpoint(); Out.CastId=ActiveCast; Out.SpawnedSteps=SpawnedProjectiles;
    Out.PreviousStarts=PreviousStarts; Out.PreviousEnds=PreviousEnds;
    for (const auto& Ref:Projectiles) if (const auto* Projectile=Ref.Get())
    { FOGNativeProjectileCheckpoint Saved; if (Projectile->CaptureCheckpoint(Saved)) Out.Projectiles.Add(MoveTemp(Saved)); }
}
bool UOGWorldAbilityExecutionComponent::CanRecoverAcceptedCast(const FOGWorldCastPresentationCheckpoint& Saved,FString& Error)
{
    if (!ResolveRuntime(Error)) return false;
    if (ActiveCast.IsValid())
    { if (ActiveCast==Saved.CastId) return true; Error=TEXT("Another native cast already owns this body's playback."); return false; }
    const auto* Battle=Core->GetOwnedLuminousTurnBattle();
    FOGResolvedCombatAction Request; FOGWorldAbilitySpecification Spec; TSet<int32> Steps; int64 Start=0;
    if (!Battle->ReadWorldCastRecovery(Saved.CastId,Request,Spec,Steps,Start) ||
        BodyId(GetOwner(),Battle->GetState().BattleId)!=Request.SourceUnitId)
    { Error=TEXT("Recovered cast does not belong to this actual native body."); return false; }
    const int64 Now=Battle->GetState().WorldElapsedMilliseconds;
    if (Now<Start || Saved.PreviousStarts.Num()!=Saved.PreviousEnds.Num())
    { Error=TEXT("Recovered World cast has mismatched sweep history or a future start."); return false; }
    const int64 ElapsedMilliseconds=Now-Start;
    // The writer records both physical socket endpoints for a sampled melee
    // step together. Hydrating any other history can create a synthetic sweep
    // into the first live frame after recovery.
    for (const auto& Sample:Saved.PreviousStarts)
    {
        const auto* End=Saved.PreviousEnds.Find(Sample.Key);
        if (!End || End->ContainsNaN() || Sample.Value.ContainsNaN() ||
            !Spec.Steps.IsValidIndex(Sample.Key) ||
            Spec.Steps[Sample.Key].Delivery!=EOGWorldAbilityDelivery::MeleeSweep ||
            Spec.Steps[Sample.Key].OpensAtMilliseconds>ElapsedMilliseconds)
        { Error=TEXT("Recovered sweep history is not a finite pair from an opened authored melee step."); return false; }
    }
    for (const auto& Step:Spec.Steps)
    {
        if (Step.Delivery==EOGWorldAbilityDelivery::MeleeSweep)
        { FName A,B; if (!TracePart(Step,A,B,Error)) return false; }
        if (Step.Delivery==EOGWorldAbilityDelivery::Projectile)
        {
            if (!Step.ProjectileMesh.LoadSynchronous())
            { Error=TEXT("Recovered projectile requires its original installed mesh."); return false; }
            if (!Step.StartSocket.IsNone())
            {
                FName SocketStart,SocketEnd;
                if (!TracePart(Step,SocketStart,SocketEnd,Error)) return false;
            }
        }
    }
    TSet<int32> PhysicalSteps;
    for (const auto& Projectile:Saved.Projectiles)
    {
        if (!Spec.Steps.IsValidIndex(Projectile.StepIndex) ||
            Spec.Steps[Projectile.StepIndex].Delivery!=EOGWorldAbilityDelivery::Projectile ||
            !Saved.SpawnedSteps.Contains(Projectile.StepIndex) || PhysicalSteps.Contains(Projectile.StepIndex) ||
            Projectile.Transform.ContainsNaN() || !Projectile.Transform.GetRotation().IsNormalized() ||
            !Projectile.Transform.GetScale3D().Equals(FVector::OneVector) ||
            Projectile.Velocity.ContainsNaN() || Projectile.LaunchOrigin.ContainsNaN() ||
            !FMath::IsFinite(Projectile.RemainingLifeSeconds) || Projectile.RemainingLifeSeconds<=0 ||
            !FMath::IsFinite(Spec.Steps[Projectile.StepIndex].RangeCentimeters) ||
            Spec.Steps[Projectile.StepIndex].RangeCentimeters<=0.f ||
            FVector::DistSquared(Projectile.LaunchOrigin,Projectile.Transform.GetLocation())>
                FMath::Square(Spec.Steps[Projectile.StepIndex].RangeCentimeters) ||
            !FMath::IsFinite(Spec.Steps[Projectile.StepIndex].ProjectileSpeed) ||
            Spec.Steps[Projectile.StepIndex].ProjectileSpeed<=0.f ||
            Projectile.Velocity.SizeSquared()>FMath::Square(Spec.Steps[Projectile.StepIndex].ProjectileSpeed*1.01f))
        { Error=TEXT("Recovered projectile has an inconsistent original cast/step, launch range or physical state."); return false; }
        const auto& Trajectory=Spec.Steps[Projectile.StepIndex].ProjectileTrajectory;
        const bool bGuided=Trajectory.Guidance==EOGWorldProjectileGuidance::TrackAcceptedTarget;
        const auto Target=bGuided && Request.TargetUnitIds.IsValidIndex(Trajectory.AcceptedTargetIndex)
            ? Request.TargetUnitIds[Trajectory.AcceptedTargetIndex] : FOGEntityId();
        if ((bGuided && !Target.IsValid()) || Projectile.GuidanceTargetId!=Target ||
            (Projectile.bGuidanceHolding && Trajectory.OnTargetUnavailable!=EOGWorldProjectileTargetLoss::HoldPosition))
        { Error=TEXT("Recovered flight does not retain its original accepted guidance target and behavior."); return false; }
        PhysicalSteps.Add(Projectile.StepIndex);
    }
    for (int32 Index:Saved.SpawnedSteps)
        if (!Spec.Steps.IsValidIndex(Index) || Spec.Steps[Index].Delivery!=EOGWorldAbilityDelivery::Projectile ||
            Spec.Steps[Index].OpensAtMilliseconds>ElapsedMilliseconds)
        { Error=TEXT("Recovered projectile step had not opened for its accepted original ability."); return false; }
    const auto* Unit=Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Request.SourceUnitId;});
    const FName Motion=Unit?Battle->ResolveNativeAbilityMotion(*Unit,Request.SkillId):NAME_None;
    auto* Controller=WorldMotion(GetOwner());
    if (!Motion.IsNone() && (!Controller || !Controller->CanPlayAction(Motion,TEXT("Combat"),false,1,NAME_None)))
    { Error=TEXT("Recovered cast waits for its original native motion and rig."); return false; }
    return true;
}
bool UOGWorldAbilityExecutionComponent::ResumePreparedRecoveredCast(const FOGEntityId& Cast,FString& Error)
{
    const auto* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    FOGWorldAbilityCastView View;
    if (Cast!=ActiveCast || !IsAcceptedBodyCurrent() || !Battle || Battle->GetState().BattleId!=BattleId ||
        !Battle->ReadWorldCast(Cast,View) || View.SourceUnitId!=Root.SourceUnitId ||
        Battle->GetState().WorldElapsedMilliseconds<StartedAt)
    { Error=TEXT("Prepared recovery no longer owns its original native cast and body."); return false; }
    if (auto* Actions=GetOwner()->FindComponentByClass<UOGWorldActionRuntimeComponent>())
    {
        auto State=Specification.TraversalAndCancel; State.ActionId=FName(*Root.SkillId.ToString());
        if (!Actions->BeginCanonicalAuthoredAction(State,*Core.Get(),BattleId,ActiveCast))
        { Error=TEXT("Recovered World cast could not restore its authored action state."); return false; }
    }
    if (SourceMotion.IsValid() && !SourceMotion->SetExternalPacing(1.f))
    { Error=TEXT("Recovered World cast could not resume its accepted native motion."); return false; }
    return true;
}
void UOGWorldAbilityExecutionComponent::PausePreparedRecoveredCast()
{
    if (SourceMotion.IsValid() && IsAcceptedBodyCurrent()) SourceMotion->SetExternalPacing(0.f);
}
bool UOGWorldAbilityExecutionComponent::RecoverAcceptedCast(const FOGWorldCastPresentationCheckpoint& Saved,FString& Error)
{
    if (!CanRecoverAcceptedCast(Saved,Error)) return false;
    if (ActiveCast==Saved.CastId)
        return IsRecoveryPaused()?IsAcceptedBodyCurrent():ResumePreparedRecoveredCast(Saved.CastId,Error);
    const auto* Battle=Core->GetOwnedLuminousTurnBattle();
    if (!Battle->ReadWorldCastRecovery(Saved.CastId,Root,Specification,Completed,StartedAt)) return false;
    const auto RecoveredBattle=Battle->GetState().BattleId;
    const auto RecoveredSource=Root.SourceUnitId;
    const int64 Now=Battle->GetState().WorldElapsedMilliseconds;
    const auto* Unit=Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==RecoveredSource;});
    const FName Semantic=Unit?Battle->ResolveNativeAbilityMotion(*Unit,Root.SkillId):NAME_None;
    if (Now<StartedAt) { Error=TEXT("Recovered World cast starts after the canonical clock."); return false; }
    const int64 ElapsedMilliseconds=Now-StartedAt;
    const float Elapsed=static_cast<float>(ElapsedMilliseconds/1000.0);
    BattleId=RecoveredBattle; ActiveCast=Saved.CastId; SpawnedProjectiles=Saved.SpawnedSteps;
    PreviousStarts=Saved.PreviousStarts; PreviousEnds=Saved.PreviousEnds;
    const auto StillRecovering=[&]()
    {
        const auto* Current=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
        return ActiveCast==Saved.CastId && BattleId==RecoveredBattle && Current &&
            Current->GetState().BattleId==RecoveredBattle && GetOwner() &&
            UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),RecoveredBattle,RecoveredSource)==GetOwner();
    };
    const auto Failed=[&]()
    {
        if (ActiveCast==Saved.CastId && BattleId==RecoveredBattle) EndLocalCast();
        if (Error.IsEmpty()) Error=TEXT("Recovered World cast lost its exact native source during preparation.");
        return false;
    };
    for (const auto& State:Saved.Projectiles)
    {
        if (Completed.Contains(State.StepIndex)) continue; // Contact already committed; never recreate its hit.
        const auto Step=Specification.Steps[State.StepIndex];
        // Never respawn a physical projectile after its original contact
        // window. Its pending canonical step can still settle as a miss.
        if (ElapsedMilliseconds>Step.ClosesAtMilliseconds) continue;
        auto BoundedState=State;
        const float RemainingContactSeconds=FMath::Max(.001f,
            static_cast<float>(Step.ClosesAtMilliseconds-ElapsedMilliseconds)/1000.f);
        BoundedState.RemainingLifeSeconds=FMath::Min(State.RemainingLifeSeconds,RemainingContactSeconds);
        FActorSpawnParameters Params; Params.Owner=GetOwner(); Params.SpawnCollisionHandlingOverride=ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        auto* Projectile=GetWorld()->SpawnActor<AOGNativeWorldProjectile>(AOGNativeWorldProjectile::StaticClass(),State.Transform,Params);
        FVector Direction=State.Velocity.GetSafeNormal(); if (Direction.IsNearlyZero()) Direction=State.Transform.GetRotation().GetForwardVector();
        if (!IsValid(Projectile) || !StillRecovering() ||
            !Projectile->InitializeAcceptedStep(this,ActiveCast,State.StepIndex,Step,Direction,Error) ||
            !Projectile->RestoreCheckpoint(BoundedState,Error))
        {
            if (IsValid(Projectile)) Projectile->Destroy();
            return Failed();
        }
        Projectiles.Add(Projectile);
    }
    if (!StillRecovering()) return Failed();
    if (!Semantic.IsNone())
    {
        auto* Motion=WorldMotion(GetOwner());
        if (!Motion || !Motion->StartImmediateCombatAction(Semantic,BattleId,ActiveCast) ||
            !StillRecovering() || !Motion->RestorePlaybackPhase(Elapsed) ||
            !Motion->SetExternalPacing(IsRecoveryPaused()?0.f:1.f)) return Failed();
    }
    if (!StillRecovering() || !TrackAcceptedMotion(Error)) return Failed();
    // Traversal/cancel state is activated as part of the final group handoff.
    Status=TEXT("Accepted World cast recovered without repeating costs or committed contacts.");
    return true;
}
void UOGWorldAbilityExecutionComponent::QueryContacts(const FOGWorldAbilityStep& Step,int32 Index,TArray<FOGWorldPhysicalContact>& Out)
{
    Out.Reset(); if (!Core.IsValid() || !GetWorld() || !GetOwner()) return;
    const auto* Battle=Core->GetOwnedLuminousTurnBattle(); if (!Battle) return;
    const FVector Origin=GetOwner()->GetActorLocation();
    if (Step.Delivery==EOGWorldAbilityDelivery::Direct)
    {
        for (const auto& Unit:Battle->GetState().Units)
        {
            auto* Actor=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),BattleId,Unit.UnitEntityId);
            // Direct contact targets an embodied living participant, not
            // merely one eligible to take its own turn. Stun, binding and
            // other action denial must not grant immunity to authored hits.
            if (!Actor || Unit.Presence!=EOGCombatPresence::Active ||
                !Unit.IsAlive()) continue;
            if (Actor!=GetOwner() && (Step.RangeCentimeters<=0 || FVector::DistSquared(Origin,Actor->GetActorLocation())>FMath::Square(Step.RangeCentimeters))) continue;
            if (Step.bRequireLineOfSight && Actor!=GetOwner() && !VisibleBetween(GetWorld(),GetOwner(),Actor,Origin,Actor->GetActorLocation(),Step.VisibilityChannel)) continue;
            AddPhysicalContact(Out,Unit.UnitEntityId,Actor);
        }
    }
    else
    {
        TArray<FHitResult> Hits; FCollisionQueryParams Query(SCENE_QUERY_STAT(NativeWorldAbilityContact),false,GetOwner());
        if (Step.Delivery==EOGWorldAbilityDelivery::Sphere)
        {
            FVector Center=Origin;
            if (!Root.TargetUnitIds.IsEmpty())
            {
                // Never retarget a source-authored cast to arbitrary nearby
                // actors when the original selected target streamed away.
                auto* Target=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
                    GetWorld(),BattleId,Root.TargetUnitIds[0]);
                if (!Target ||
                    FVector::DistSquared(Origin,Target->GetActorLocation())>
                        FMath::Square(Step.RangeCentimeters))
                    return;
                Center=Target->GetActorLocation();
            }
            // AoE is a genuine stationary overlap of the actual native
            // collision shapes. A zero-length sweep can miss initial
            // overlaps on several Chaos collision configurations.
            TArray<FOverlapResult> Overlaps;
            GetWorld()->OverlapMultiByChannel(
                Overlaps,Center,FQuat::Identity,Step.TraceChannel,
                FCollisionShape::MakeSphere(Step.RadiusCentimeters),Query);
            for (const FOverlapResult& Contact:Overlaps)
            {
                AActor* Actor=Contact.GetActor();
                const FOGEntityId Id=BodyId(Actor,BattleId);
                if (!Id.IsValid())continue;
                if (Step.bRequireLineOfSight &&
                    !VisibleBetween(GetWorld(),GetOwner(),Actor,Origin,
                                    Actor->GetActorLocation(),Step.VisibilityChannel))
                    continue;
                AddPhysicalContact(Out,Id,Actor);
            }
        }
        else if (Step.Delivery==EOGWorldAbilityDelivery::MeleeSweep)
        {
            FString Error; FName A,B; auto* Part=TracePart(Step,A,B,Error); if (!Part) { Status=Error; return; }
            const FVector Start=Part->GetSocketLocation(A),End=Part->GetSocketLocation(B);
            GetWorld()->SweepMultiByChannel(Hits,Start,End,FQuat::Identity,Step.TraceChannel,FCollisionShape::MakeSphere(Step.RadiusCentimeters),Query);
            if (const auto* Previous=PreviousStarts.Find(Index))
            {
                TArray<FHitResult> Swept;
                GetWorld()->SweepMultiByChannel(Swept,*Previous,Start,FQuat::Identity,Step.TraceChannel,FCollisionShape::MakeSphere(Step.RadiusCentimeters),Query);
                Hits.Append(Swept);
            }
            if (const auto* Previous=PreviousEnds.Find(Index))
            {
                TArray<FHitResult> Swept;
                GetWorld()->SweepMultiByChannel(Swept,*Previous,End,FQuat::Identity,Step.TraceChannel,FCollisionShape::MakeSphere(Step.RadiusCentimeters),Query);
                Hits.Append(Swept);
            }
            PreviousStarts.Add(Index,Start); PreviousEnds.Add(Index,End);
        }
        Hits.Sort([&](const FHitResult& A,const FHitResult& B){return FVector::DistSquared(Origin,A.ImpactPoint)<FVector::DistSquared(Origin,B.ImpactPoint);});
        for (const auto& Hit:Hits)
        {
            auto* Actor=Hit.GetActor(); const auto Id=BodyId(Actor,BattleId); if (!Id.IsValid()) continue;
            if (Step.bRequireLineOfSight && !VisibleBetween(GetWorld(),GetOwner(),Actor,Origin,Hit.ImpactPoint,Step.VisibilityChannel)) continue;
            AddPhysicalContact(Out,Id,Actor);
        }
    }
    FString Error;
    if (!KeepEligiblePhysicalContacts(*Battle,Root,Out,Error)) { Out.Reset(); Status=Error; }
}
bool UOGWorldAbilityExecutionComponent::CommitContacts(int32 Step,const TArray<FOGWorldPhysicalContact>& Contacts,FString& Error)
{
    if (!Core.IsValid() || !ActiveCast.IsValid() || Completed.Contains(Step)) return false;
    const auto ExpectedCast=ActiveCast,ExpectedBattle=BattleId;
    if (!Core->ApplyOwnedWorldAbilityStep(*this,ExpectedCast,Step,Contacts,Error)) return false;
    // The durable commit can notify listeners before returning. Do not mark
    // the same step index complete on a different runner receipt.
    if (ActiveCast==ExpectedCast && BattleId==ExpectedBattle) Completed.Add(Step);
    return true;
}
bool UOGWorldAbilityExecutionComponent::CommitProjectileContact(const AOGNativeWorldProjectile* Projectile,
    const FOGEntityId& Cast,int32 Step,AActor* Contact,const FVector& ContactPoint,FString& Error)
{
    if (Cast!=ActiveCast || Completed.Contains(Step) || !Specification.Steps.IsValidIndex(Step)) return false;
    if (!IsAcceptedBodyCurrent())
    { CancelActiveCast(); return false; }
    // Only the exact native projectile issued (or rehydrated) by this runner
    // can deliver its assigned accepted cast/step through this private edge.
    if (!IsValid(Projectile) || Projectile->Source.Get()!=this || Projectile->CastId!=Cast ||
        Projectile->StepIndex!=Step || Specification.Steps[Step].Delivery!=EOGWorldAbilityDelivery::Projectile ||
        !SpawnedProjectiles.Contains(Step) ||
        !Projectiles.ContainsByPredicate([Projectile](const auto& P){return P.Get()==Projectile;}))
    { Error=TEXT("Projectile contact does not own its issued physical cast step."); return false; }
    // A physical projectile collision does not bypass the same canonical
    // recipient/skill rules used by direct, sphere and melee World contacts.
    // A wall, friendly actor or invalid target consumes the actual impact,
    // but must never become an unauthorized damage recipient.
    TArray<FOGWorldPhysicalContact> PhysicalContacts;
    const FOGEntityId Id=BodyId(Contact,BattleId);
    const auto& AcceptedStep=Specification.Steps[Step];
    if (Id.IsValid() && (!AcceptedStep.bRequireLineOfSight ||
        VisibleBetween(GetWorld(),GetOwner(),Contact,Projectile->LaunchOrigin,ContactPoint,
            AcceptedStep.VisibilityChannel,Projectile)))
        AddPhysicalContact(PhysicalContacts,Id,Contact);
    const FOGTurnBattle* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle || Battle->GetState().BattleId!=BattleId ||
        !KeepEligiblePhysicalContacts(*Battle,Root,PhysicalContacts,Error))
    {
        if (Error.IsEmpty())
            Error=TEXT("The projectile's original encounter or canonical targets changed.");
        Status=Error;
        return false;
    }
    const bool Accepted=CommitContacts(Step,PhysicalContacts,Error);
    if (!Accepted) Status=Error;
    return Accepted;
}
void UOGWorldAbilityExecutionComponent::TickComponent(float Delta,ELevelTick Tick,FActorComponentTickFunction* Function)
{
    Super::TickComponent(Delta,Tick,Function); if (!ActiveCast.IsValid() || !Core.IsValid()) return;
    FString Error;
    if (!IsAcceptedBodyCurrent())
    { CancelActiveCast(); return; }
    if (IsRecoveryPaused()) return;
    const auto TickCast=ActiveCast,TickBattle=BattleId;
    const auto OwnsTick=[&]()
    { return Core.IsValid() && ActiveCast==TickCast && BattleId==TickBattle && IsAcceptedBodyCurrent() && !IsRecoveryPaused(); };
    if (!Core->AdvanceOwnedWorldCombatTime(Error)) { if (OwnsTick()) Status=Error; return; }
    if (!OwnsTick()) return;
    const auto* Battle=Core->GetOwnedLuminousTurnBattle(); FOGWorldAbilityCastView View;
    if (!Battle || Battle->GetState().BattleId!=BattleId || !Battle->ReadWorldCast(ActiveCast,View))
    {
        const auto* Unit=Battle?Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Root.SourceUnitId;}):nullptr;
        EndLocalCast(Battle && Battle->GetState().BattleId==BattleId && Unit && Unit->CanAct() &&
            Completed.Num()==Specification.Steps.Num() &&
            Battle->GetState().WorldElapsedMilliseconds>=StartedAt+Specification.DurationMilliseconds);
        return;
    }
    // Catch-up is bounded per clock advance. Keep the existing cast, but
    // don't sample new physical geometry at an intermediate gameplay time.
    if (Core->WorldCombatFractionalMilliseconds>=1.0) return;
    const int64 Elapsed=Battle->GetState().WorldElapsedMilliseconds-StartedAt;
    for (int32 Index=0;Index<Specification.Steps.Num() && OwnsTick();++Index)
    {
        if (Completed.Contains(Index)) continue;
        const auto Step=Specification.Steps[Index]; if (Elapsed<Step.OpensAtMilliseconds) continue;
        if (Step.Delivery==EOGWorldAbilityDelivery::Projectile &&
            Step.ProjectileLifecycle.Lifetime==EOGWorldProjectileLifetime::Independent && SpawnedProjectiles.Contains(Index))
        { Completed.Add(Index); continue; }
        if ((Step.ClosesAtMilliseconds>Step.OpensAtMilliseconds && Elapsed>Step.ClosesAtMilliseconds) ||
            Elapsed>Specification.DurationMilliseconds)
        { if (!CommitContacts(Index,{},Error) && OwnsTick()) Status=Error; continue; }
        if (Step.Delivery==EOGWorldAbilityDelivery::Projectile)
        {
            if (SpawnedProjectiles.Contains(Index)) continue;
            // Source-authored projectile socket is authoritative whenever
            // declared; spawning at the pawn origin could immediately hit
            // the ground or pass through the character's real geometry.
            FVector LaunchPosition; FString SocketError;
            if (!ResolveProjectileLaunchOrigin(Step,LaunchPosition,SocketError))
            {
                Status=SocketError;
                if (Step.ProjectileLifecycle.Lifetime!=EOGWorldProjectileLifetime::Independent)
                    CommitContacts(Index,{},Error);
                continue;
            }
            FVector Direction=GetOwner()->GetActorForwardVector();
            const int32 TargetIndex=Step.ProjectileTrajectory.Guidance==EOGWorldProjectileGuidance::TrackAcceptedTarget?
                Step.ProjectileTrajectory.AcceptedTargetIndex:0;
            if (Root.TargetUnitIds.IsValidIndex(TargetIndex))
                if (auto* Target=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),BattleId,Root.TargetUnitIds[TargetIndex]))
                    Direction=(Target->GetActorLocation()-LaunchPosition).GetSafeNormal();
            if (Step.ProjectileLifecycle.Lifetime==EOGWorldProjectileLifetime::Independent)
            {
                auto* Deliveries=GetWorld()->GetSubsystem<UOGNativeWorldProjectileSubsystem>();
                const bool Launched=Deliveries && Deliveries->Launch(*this,TickCast,Index,LaunchPosition,Direction,Error);
                if (ActiveCast==TickCast && BattleId==TickBattle)
                {
                    if (Launched) { SpawnedProjectiles.Add(Index); Completed.Add(Index); }
                    else if (OwnsTick()) Status=Error.IsEmpty()?TEXT("The independent native delivery is awaiting its actual source."):Error;
                }
                continue;
            }
            FActorSpawnParameters Params; Params.Owner=GetOwner(); Params.SpawnCollisionHandlingOverride=ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
            auto* Projectile=GetWorld()->SpawnActor<AOGNativeWorldProjectile>(AOGNativeWorldProjectile::StaticClass(),
                LaunchPosition,Direction.Rotation(),Params);
            const bool bLaunched=IsValid(Projectile) && OwnsTick() &&
                Projectile->InitializeAcceptedStep(this,TickCast,Index,Step,Direction,Error);
            if (!OwnsTick()) { if (IsValid(Projectile)) Projectile->Destroy(); return; }
            if (!bLaunched)
            {
                if (IsValid(Projectile)) Projectile->Destroy();
                if (!OwnsTick()) return;
                Status=Error; CommitContacts(Index,{},Error);
            }
            else
            {
                Projectile->SetAcceptedRemainingLife(FMath::Max(.001f,
                    static_cast<float>(Step.ClosesAtMilliseconds-Elapsed)/1000.f));
                Projectiles.Add(Projectile);
            }
            if (OwnsTick()) SpawnedProjectiles.Add(Index);
            continue;
        }
        TArray<FOGWorldPhysicalContact> Targets; QueryContacts(Step,Index,Targets);
        if (OwnsTick() && (!Targets.IsEmpty() || Step.Delivery==EOGWorldAbilityDelivery::Direct || Step.ClosesAtMilliseconds==Step.OpensAtMilliseconds))
            if (!CommitContacts(Index,Targets,Error) && OwnsTick()) Status=Error;
    }
}
void UOGWorldAbilityExecutionComponent::CancelCastForBody(
    const FOGEntityId& Battle,const FOGEntityId& Unit,const FOGEntityId& ExpectedCast)
{
    if (Battle.IsValid() && Unit.IsValid() && ExpectedCast.IsValid() &&
        BattleId==Battle && Root.SourceUnitId==Unit && ActiveCast==ExpectedCast)
        CancelActiveCast();
}

void UOGWorldAbilityExecutionComponent::CancelActiveCast()
{
    if (bEndingLocal || !ActiveCast.IsValid()) return;
    const auto EndingCast=ActiveCast, EndingBattle=BattleId, EndingUnit=Root.SourceUnitId;
    FString Error;
    const bool bCancelled=!Core.IsValid() || Core->CancelOwnedWorldAbility(EndingCast,Error);
    // Canonical cancellation can invoke callbacks. An old request can never
    // release a different runner installed during that notification.
    if (ActiveCast!=EndingCast || BattleId!=EndingBattle || Root.SourceUnitId!=EndingUnit) return;
    if (!bCancelled) Status=Error;
    EndLocalCast();
}
void UOGWorldAbilityExecutionComponent::EndLocalCast(bool CompletedNormally)
{
    TGuardValue<bool> Ending(bEndingLocal,true);
    const auto EndingCast=ActiveCast,EndingBattle=BattleId;
    TWeakObjectPtr<UOGSharedMotionControllerComponent> EndingMotion=WorldMotion(GetOwner());
    const bool CompleteLoop=CompletedNormally && EndingMotion.IsValid() && EndingMotion->IsLoopingAction();
    ClearSourceMotionTracking();
    ActiveCast=FOGEntityId(); Completed.Reset(); SpawnedProjectiles.Reset();
    auto EndingProjectiles=MoveTemp(Projectiles);
    Projectiles.Reset(); PreviousStarts.Reset(); PreviousEnds.Reset();
    for (auto& Projectile:EndingProjectiles) if (Projectile.IsValid()) Projectile->Destroy();
    if (auto* Actions=GetOwner()?GetOwner()->FindComponentByClass<UOGWorldActionRuntimeComponent>():nullptr)
        Actions->EndCanonicalAuthoredActionIfOwned(EndingBattle,EndingCast);
    // Completion listeners may start a new cast. All old local state is released before publishing the final cue.
    if (EndingMotion.IsValid())
    {
        if (CompleteLoop) EndingMotion->CompleteCombatAction(EndingBattle,EndingCast);
        else if (!CompletedNormally) EndingMotion->CancelCombatAction(EndingBattle,EndingCast);
    }
}
void UOGWorldAbilityExecutionComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    CancelActiveCast();
    if (auto* Actions=GetOwner()?GetOwner()->FindComponentByClass<UOGWorldActionRuntimeComponent>():nullptr)
        Actions->OnAuthoredActionEnded.RemoveAll(this);
    Super::EndPlay(Reason);
}
