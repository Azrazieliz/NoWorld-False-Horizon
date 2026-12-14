#include "Interaction/OGInteractionStagingVolume.h"

#include "Components/PrimitiveComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"

namespace
{
bool NativeStagingBody(const UPrimitiveComponent* Part)
{
    if (!IsValid(Part) || !Part->IsRegistered() || !Part->IsPhysicsStateCreated()) return false;
    const auto Mode=Part->GetCollisionEnabled();
    if (Mode!=ECollisionEnabled::QueryAndPhysics && Mode!=ECollisionEnabled::QueryOnly &&
        Mode!=ECollisionEnabled::QueryAndProbe) return false;
    return (Part->GetOwner() && Part==Part->GetOwner()->GetRootComponent()) ||
        Part->GetCollisionResponseToChannel(ECC_WorldStatic)==ECR_Block ||
        Part->GetCollisionResponseToChannel(ECC_WorldDynamic)==ECR_Block ||
        Part->GetCollisionResponseToChannel(ECC_Pawn)==ECR_Block;
}

bool BlocksWorldContact(const UPrimitiveComponent& Part,const UPrimitiveComponent* Other)
{
    return IsValid(Other) && Other->IsRegistered() && Other->GetOwner()!=Part.GetOwner() &&
        Part.GetCollisionResponseToChannel(Other->GetCollisionObjectType())==ECR_Block &&
        Other->GetCollisionResponseToChannel(Part.GetCollisionObjectType())==ECR_Block;
}
}

bool FOGInteractionStagingVolume::FPart::Resolve(UWorld& World,const FTransform& Placement,FTransform& Desired) const
{
    const auto* Native=Component.Get();
    if (!NativeStagingBody(Native) || Native->GetWorld()!=&World || Native->GetCollisionObjectType()!=Channel ||
        !(Native->GetCollisionResponseToChannels()==Responses) || !Placement.IsValid() ||
        Placement.GetScale3D().GetMin()<=SMALL_NUMBER) return false;
    Desired=Relative*Placement;
    return Desired.IsValid() && Desired.GetScale3D().Equals(Native->GetComponentScale());
}

bool FOGInteractionStagingVolume::Capture(AActor& Actor,UWorld& World,FString& Error)
{
    Parts.Reset(); Support=INDEX_NONE; Radius=0;
    auto* Root=Actor.GetRootComponent();
    if (!IsValid(Root) || !Root->IsRegistered() || Root->Mobility!=EComponentMobility::Movable ||
        Actor.IsActorBeingDestroyed() || Actor.GetWorld()!=&World || !Actor.GetActorTransform().IsValid() ||
        Actor.GetActorScale3D().GetMin()<=SMALL_NUMBER || Root->GetAttachParent() ||
        (Cast<UPrimitiveComponent>(Root) && CastChecked<UPrimitiveComponent>(Root)->IsSimulatingPhysics()))
    { Error=TEXT("This actor does not own a movable, independently staged physical root."); return false; }
    TArray<UPrimitiveComponent*> Bodies;
    Actor.GetComponents(Bodies);
    double Best=-1;
    for (auto* Native:Bodies)
    {
        if (!NativeStagingBody(Native)) continue;
        if (Native!=Root && !Native->IsAttachedTo(Root)) continue;
        const auto& Bounds=Native->Bounds;
        if (!Bounds.Origin.IsFinite() || !Bounds.BoxExtent.IsFinite() || !FMath::IsFinite(Bounds.SphereRadius) ||
            Bounds.SphereRadius<=0 || !Native->GetComponentTransform().IsValid() || Native->GetCollisionObjectType()>=ECC_MAX)
        { Error=TEXT("A native interaction body has an invalid collision frame."); return false; }
        auto& Part=Parts.AddDefaulted_GetRef();
        Part.Component=Native; Part.Channel=Native->GetCollisionObjectType();
        Part.Responses=Native->GetCollisionResponseToChannels();
        Part.Relative=Native->GetComponentTransform().GetRelativeTransform(Actor.GetActorTransform());
        const double Offset=FVector::Dist2D(Bounds.Origin,Actor.GetActorLocation());
        double Width=Bounds.BoxExtent.Size2D();
        if (const auto* Capsule=Cast<UCapsuleComponent>(Native))
            Width=Capsule->GetScaledCapsuleRadius()+
                (Capsule->GetScaledCapsuleHalfHeight()-Capsule->GetScaledCapsuleRadius())*Capsule->GetUpVector().Size2D();
        Radius=FMath::Max(Radius,Offset+Width);
        if (Native->GetCollisionResponseToChannel(ECC_WorldStatic)!=ECR_Block &&
            Native->GetCollisionResponseToChannel(ECC_WorldDynamic)!=ECR_Block) continue;
        // A body's movement primitive is authoritative. Where a scene root
        // owns independent native contact parts, use its lowest actual extent.
        const double Bottom=Actor.GetActorLocation().Z-Bounds.Origin.Z+Bounds.BoxExtent.Z;
        if (Native==Root || (Support==INDEX_NONE || (Parts[Support].Component.Get()!=Root &&
            (Bottom>Best || (Bottom==Best && Native->GetFName().LexicalLess(Parts[Support].Component->GetFName()))))))
        { Support=Parts.Num()-1; Best=Bottom; }
    }
    if (Parts.IsEmpty() || !FMath::IsFinite(Radius) || Radius<=0)
    { Error=TEXT("Staging requires the actual body's live collision shapes; no substitute body is used."); return false; }
    return true;
}

bool FOGInteractionStagingVolume::FitSupport(UWorld& World,const FTransform& Candidate,
    const FComponentQueryParams& Query,double& Delta) const
{
    if (!Parts.IsValidIndex(Support)) return false;
    const auto& Probe=Parts[Support];
    FTransform Target;
    if (!Probe.Resolve(World,Candidate,Target)) return false;
    auto* Native=Probe.Component.Get();
    const auto* Character=Cast<ACharacter>(Native->GetOwner());
    const auto* Movement=Character?Character->GetCharacterMovement():nullptr;
    const auto Origin=Target.GetTranslation();
    const double Height=Native->Bounds.SphereRadius;
    const double Step=Movement?FMath::Max(0.f,Movement->MaxStepHeight):0.;
    const auto End=Origin-FVector::UpVector*FMath::Max(1500.,2*Height+Step);
    // Prefer a sweep beginning at the proposed body centre. Only an initial
    // penetration can require a second, elevated probe; never place a body
    // from a ray through a wall or from an old remembered floor height.
    for (int32 Pass=0;Pass<2;++Pass)
    {
        const auto Start=Pass==0?Origin:Origin+FVector::UpVector*(Height+Step);
        if (!Start.IsFinite() || !End.IsFinite()) return false;
        TArray<FHitResult> Hits;
        World.ComponentSweepMultiByChannel(Hits,Native,Start,End,Target.GetRotation(),Probe.Channel,Query);
        const FHitResult* Nearest=nullptr;
        for (const auto& Hit:Hits)
        {
            if (!Hit.bBlockingHit || !BlocksWorldContact(*Native,Hit.GetComponent())) continue;
            if (!Nearest || Hit.Time<Nearest->Time) Nearest=&Hit;
        }
        if (!Nearest) return false;
        if (Nearest->bStartPenetrating) continue;
        if (!FMath::IsFinite(Nearest->Time) || Nearest->Time<0 || Nearest->Time>1 ||
            !Nearest->ImpactNormal.IsNormalized() || Nearest->ImpactNormal.Z<=0 ||
            (Movement && !Movement->IsWalkable(*Nearest))) return false;
        const double Skin=Movement?0.5*(UCharacterMovementComponent::MIN_FLOOR_DIST+
            UCharacterMovementComponent::MAX_FLOOR_DIST):0.;
        Delta=FMath::Lerp(Start.Z,End.Z,static_cast<double>(Nearest->Time))-Origin.Z+Skin;
        return FMath::IsFinite(Delta);
    }
    return false;
}

bool FOGInteractionStagingVolume::Clear(UWorld& World,const FTransform& Candidate,
    const FComponentQueryParams& Query,bool Sweep,const UPrimitiveComponent* MovingSupport) const
{
    if (Parts.IsEmpty()) return false;
    for (const auto& Part:Parts)
    {
        FTransform Target;
        if (!Part.Resolve(World,Candidate,Target)) return false;
        auto* Native=Part.Component.Get();
        if (Sweep && !Native->GetComponentLocation().Equals(Target.GetLocation()))
        {
            // The moving frame has already advanced in the World. Its new
            // location is not an obstacle along its own relative transport.
            // Final native overlaps below still include this exact support.
            auto Transport=Query;
            if (MovingSupport) Transport.AddIgnoredComponent(MovingSupport);
            TArray<FHitResult> Hits;
            World.ComponentSweepMultiByChannel(Hits,Native,Native->GetComponentLocation(),Target.GetLocation(),
                Target.GetRotation(),Part.Channel,Transport);
            for (const auto& Hit:Hits)
                if (Hit.bBlockingHit && BlocksWorldContact(*Native,Hit.GetComponent())) return false;
        }
        TArray<FOverlapResult> Overlaps;
        Native->ComponentOverlapMulti(Overlaps,&World,Target.GetLocation(),Target.GetRotation(),Part.Channel,
            Query,FCollisionObjectQueryParams());
        for (const auto& Result:Overlaps)
            if (Result.bBlockingHit && BlocksWorldContact(*Native,Result.GetComponent())) return false;
    }
    return true;
}
