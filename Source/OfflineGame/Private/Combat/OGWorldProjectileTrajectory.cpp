#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGNativeCombatSpatialQuery.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SphereComponent.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/ProjectileMovementComponent.h"

namespace
{
// Earliest positive solution of |offset + targetVelocity * t| = speed * t.
// This predicts a point, never a contact or a successful mechanical outcome.
double InterceptTime(const FVector& Offset,const FVector& Velocity,double Speed,double Horizon)
{
    const double A=Velocity.SizeSquared()-Speed*Speed;
    const double B=2.0*FVector::DotProduct(Offset,Velocity);
    const double C=Offset.SizeSquared();
    double T=0;
    const double Scale=FMath::Max(1.0,Velocity.SizeSquared()+Speed*Speed);
    if (FMath::Abs(A)<=UE_DOUBLE_SMALL_NUMBER*Scale)
    {
        if (B<0) T=-C/B;
    }
    else
    {
        const double Discriminant=B*B-4.0*A*C;
        if (Discriminant>=0 && FMath::IsFinite(Discriminant))
        {
            // Stable quadratic evaluation avoids cancelling a large B against
            // its nearly equal square root at extreme native spatial scales.
            const double Q=-0.5*(B+(B>=0?1.0:-1.0)*FMath::Sqrt(Discriminant));
            const double First=Q/A;
            const double Second=Q!=0?C/Q:0;
            if (First>0) T=First;
            if (Second>0 && (T<=0 || Second<T)) T=Second;
        }
    }
    return FMath::IsFinite(T)?FMath::Clamp(T,0.0,Horizon):0.0;
}
}

bool AOGNativeWorldProjectile::ConfigureTrajectory(const FOGWorldAbilityStep& Spec,
    const FOGResolvedCombatAction& Accepted,const FOGEntityId& Battle,FString& Error)
{
    if (!Spec.ProjectileTrajectory.Validate(Spec.RadiusCentimeters,Error) || !Battle.IsValid()) return false;
    Trajectory=Spec.ProjectileTrajectory; GuidanceBattleId=Battle; GuidanceBinding.Reset();
    GuidanceVisibilityChannel=Spec.VisibilityChannel.GetValue(); GuidanceTargetId=FOGEntityId();
    if (Trajectory.Guidance==EOGWorldProjectileGuidance::TrackAcceptedTarget)
    {
        if (!Accepted.TargetUnitIds.IsValidIndex(Trajectory.AcceptedTargetIndex) ||
            !Accepted.TargetUnitIds[Trajectory.AcceptedTargetIndex].IsValid())
        { Error=TEXT("Guided delivery requires its source-authored target from the original accepted action."); return false; }
        GuidanceTargetId=Accepted.TargetUnitIds[Trajectory.AcceptedTargetIndex];
    }
    UShapeComponent* Selected=SphereCollision.Get();
    if (Trajectory.Shape==EOGWorldProjectileShape::Box) Selected=BoxCollision.Get();
    if (Trajectory.Shape==EOGWorldProjectileShape::Capsule) Selected=CapsuleCollision.Get();
    if (Selected!=Collision.Get())
    {
        const FTransform Original=GetActorTransform();
        Selected->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
        SetRootComponent(Selected); Collision=Selected; Collision->SetWorldTransform(Original);
        UShapeComponent* Shapes[]{SphereCollision.Get(),BoxCollision.Get(),CapsuleCollision.Get()};
        for (auto* Shape:Shapes) if (Shape!=Selected)
        {
            Shape->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Shape->AttachToComponent(Selected,FAttachmentTransformRules::SnapToTargetNotIncludingScale);
            Shape->SetRelativeScale3D(FVector::OneVector);
        }
        Visual->AttachToComponent(Selected,FAttachmentTransformRules::KeepRelativeTransform);
        Movement->SetUpdatedComponent(Selected);
    }
    SphereCollision->SetSphereRadius(Spec.RadiusCentimeters);
    if (Trajectory.Shape==EOGWorldProjectileShape::Box) BoxCollision->SetBoxExtent(Trajectory.BoxHalfExtents);
    if (Trajectory.Shape==EOGWorldProjectileShape::Capsule)
        CapsuleCollision->SetCapsuleSize(Spec.RadiusCentimeters,Trajectory.CapsuleHalfHeight);
    IndependentCollisionRadius=Spec.RadiusCentimeters;
    if (bIndependent || GuidanceTargetId.IsValid())
    {
        // Unreal's movement component can normally require its own tick before
        // the owner. Guidance and independent custody update before movement.
        Movement->bTickBeforeOwner=false;
        RemoveTickPrerequisiteComponent(Movement.Get());
        Movement->AddTickPrerequisiteActor(this);
    }
    bGuidanceHolding=false;
    return true;
}

bool AOGNativeWorldProjectile::HasOriginalCollisionGeometry() const
{
    if (!Collision || GetRootComponent()!=Collision.Get() || !Collision->GetRelativeScale3D().Equals(FVector::OneVector)) return false;
    switch (Trajectory.Shape)
    {
    case EOGWorldProjectileShape::Sphere:
        return Collision.Get()==SphereCollision.Get() && SphereCollision->GetUnscaledSphereRadius()==IndependentCollisionRadius;
    case EOGWorldProjectileShape::Box:
        return Collision.Get()==BoxCollision.Get() && BoxCollision->GetUnscaledBoxExtent()==Trajectory.BoxHalfExtents;
    case EOGWorldProjectileShape::Capsule:
        return Collision.Get()==CapsuleCollision.Get() && CapsuleCollision->GetUnscaledCapsuleRadius()==IndependentCollisionRadius &&
            CapsuleCollision->GetUnscaledCapsuleHalfHeight()==Trajectory.CapsuleHalfHeight;
    }
    return false;
}

bool AOGNativeWorldProjectile::UpdateGuidance(float DeltaSeconds,FString& Error)
{
    if (bGuidanceSuppressed) { bGuidanceHolding=false; return true; }
    if (Trajectory.Guidance==EOGWorldProjectileGuidance::Ballistic) return true;
    if (!Movement || !GetWorld() || !GuidanceTargetId.IsValid() || !GuidanceBattleId.IsValid() ||
        !FMath::IsFinite(DeltaSeconds) || DeltaSeconds<0 || Movement->Velocity.ContainsNaN())
    { Error=TEXT("Guided flight lost its exact accepted target or finite native motion."); return false; }
    AActor* Target=nullptr;
    if (auto* Binding=GuidanceBinding.Get(); Binding && Binding->IsCurrentPhysicalBodyFor(GuidanceBattleId,GuidanceTargetId))
        Target=Binding->GetOwner();
    if (!Target)
    {
        Target=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),GuidanceBattleId,GuidanceTargetId);
        GuidanceBinding=Target?Target->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>():nullptr;
    }
    bool Available=IsValid(Target) && !Target->GetActorLocation().ContainsNaN();
    if (Available && Trajectory.bRequireCurrentLineOfSight)
    {
        bool Visible=false;
        if (!FOGNativeCombatSpatialQuery::LineOfSight(*GetWorld(),*this,*Target,GetActorLocation(),
            Target->GetActorLocation(),GuidanceVisibilityChannel,false,Visible,Error,GetOwner())) return false;
        Available=Visible;
    }
    FVector TargetVelocity=FVector::ZeroVector;
    if (Available && Trajectory.bPredictTargetVelocity)
    { TargetVelocity=Target->GetVelocity(); Available=!TargetVelocity.ContainsNaN(); }
    bGuidanceHolding=!Available && Trajectory.OnTargetUnavailable==EOGWorldProjectileTargetLoss::HoldPosition;
    Movement->SetComponentTickEnabled(!bGuidanceHolding);
    if (!Available || DeltaSeconds==0) return true;
    const FVector Offset=Target->GetActorLocation()-GetActorLocation();
    const double Lead=Trajectory.bPredictTargetVelocity?
        InterceptTime(Offset,TargetVelocity,Movement->MaxSpeed,Trajectory.MaximumPredictionSeconds):0.0;
    const FVector Desired=(Offset+TargetVelocity*Lead).GetSafeNormal();
    if (Desired.IsNearlyZero()) return true; // Actual collision still owns arrival.
    FVector Current=Movement->Velocity.GetSafeNormal();
    if (Current.IsNearlyZero()) Current=GetActorForwardVector();
    const FQuat Rotation=FQuat::FindBetweenNormals(Current,Desired);
    const double Angle=Rotation.GetAngle();
    const double Allowed=FMath::DegreesToRadians(static_cast<double>(Trajectory.TurnDegreesPerSecond))*DeltaSeconds;
    const FVector Direction=Angle>UE_DOUBLE_SMALL_NUMBER?
        FQuat::Slerp(FQuat::Identity,Rotation,FMath::Clamp(Allowed/Angle,0.0,1.0)).RotateVector(Current):Desired;
    const double Speed=Movement->Velocity.Size();
    if (!FMath::IsFinite(Speed) || Speed>Movement->MaxSpeed*1.01 || Direction.ContainsNaN())
    { Error=TEXT("Guidance cannot alter its authored physical speed or create a nonfinite trajectory."); return false; }
    Movement->Velocity=Direction.GetSafeNormal()*Speed;
    if (bIndependent) IndependentVelocity=Movement->Velocity;
    return true;
}
