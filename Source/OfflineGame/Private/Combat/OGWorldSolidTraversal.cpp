#include "Combat/OGWorldAbilityDefinition.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SphereComponent.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "Combat/OGWorldSolidTraversal.h"
#include "Combat/OGSolidTraversalMath.h"

namespace
{
// Geometrical tolerance only, in native cm; never a gameplay thickness allowance.
constexpr double GeometryTolerance=0.01;
bool ExactChord(const FOGWorldSolidTraversal& G,const FVector& Start,double Radius,double& Near,double& Far)
{
    const FQuat Rotation=G.ComponentTransform.GetRotation();
    const FVector P=Rotation.UnrotateVector(Start-G.ComponentTransform.GetLocation());
    const FVector D=Rotation.UnrotateVector(G.Direction);
    OGSolidTraversalMath::V3 Core{};
    double Round=Radius;
    switch (G.Shape)
    {
    case EOGWorldProjectileShape::Sphere: Round+=G.Extent.X; break;
    case EOGWorldProjectileShape::Capsule: Core[2]=G.Extent.Z-G.Extent.X; Round+=G.Extent.X; break;
    case EOGWorldProjectileShape::Box: Core={G.Extent.X,G.Extent.Y,G.Extent.Z}; break;
    default: return false;
    }
    return OGSolidTraversalMath::Chord({P.X,P.Y,P.Z},{D.X,D.Y,D.Z},Core,Round,Near,Far) &&
        FMath::Abs(Near)<=GeometryTolerance && Far>0;
}
bool ReadPrimitive(const UPrimitiveComponent& Component,FOGWorldSolidTraversal& G)
{
    if (!Component.IsRegistered() || !Component.IsQueryCollisionEnabled()) return false;
    G.ComponentPath=Component.GetPathName(); G.ComponentClassPath=Component.GetClass()->GetPathName();
    G.ComponentTransform=Component.GetComponentTransform();
    // Only the engine's exact simple shape classes are admitted. A mesh,
    // instance, skeletal body or custom compound cannot be ignored as a whole.
    if (Component.GetClass()==USphereComponent::StaticClass())
    {
        G.Shape=EOGWorldProjectileShape::Sphere;
        G.Extent=FVector(CastChecked<USphereComponent>(&Component)->GetScaledSphereRadius(),0,0);
    }
    else if (Component.GetClass()==UBoxComponent::StaticClass())
    {
        G.Shape=EOGWorldProjectileShape::Box;
        G.Extent=CastChecked<UBoxComponent>(&Component)->GetScaledBoxExtent();
    }
    else if (Component.GetClass()==UCapsuleComponent::StaticClass())
    {
        G.Shape=EOGWorldProjectileShape::Capsule;
        const auto* Capsule=CastChecked<UCapsuleComponent>(&Component);
        G.Extent=FVector(Capsule->GetScaledCapsuleRadius(),0,Capsule->GetScaledCapsuleHalfHeight());
    }
    else return false;
    return true;
}
}

bool FOGWorldSolidTraversal::Solve()
{
    if (ComponentPath.IsEmpty() || ComponentClassPath.IsEmpty() || MaterialPath.IsEmpty() ||
        ComponentTransform.ContainsNaN() || !ComponentTransform.GetRotation().IsNormalized() ||
        !Extent.IsFinite() || !Entry.IsFinite() || !CenterEntry.IsFinite() || !Direction.IsNormalized() ||
        !FMath::IsFinite(ProjectileRadius) || ProjectileRadius<=0) return false;
    if ((Shape==EOGWorldProjectileShape::Sphere && (Extent.X<=0 || Extent.Y!=0 || Extent.Z!=0)) ||
        (Shape==EOGWorldProjectileShape::Box && (Extent.X<=0 || Extent.Y<=0 || Extent.Z<=0)) ||
        (Shape==EOGWorldProjectileShape::Capsule && (Extent.X<=0 || Extent.Y!=0 || Extent.Z<Extent.X))) return false;
    if (FMath::Abs((CenterEntry-Entry).Size()-ProjectileRadius)>GeometryTolerance) return false;
    double Near=0,Far=0,CenterNear=0,CenterFar=0;
    if (!ExactChord(*this,Entry,0,Near,Far) || !ExactChord(*this,CenterEntry,ProjectileRadius,CenterNear,CenterFar)) return false;
    Thickness=Far-Near;
    MaterialEntry=Entry+Near*Direction; Exit=Entry+Far*Direction;
    CenterExit=CenterEntry+CenterFar*Direction;
    return FMath::IsFinite(Thickness) && Thickness>0 && MaterialEntry.IsFinite() && Exit.IsFinite() && CenterExit.IsFinite();
}
bool FOGWorldSolidTraversal::Validate() const
{
    auto Expected=*this;
    return Expected.Solve() && Expected.Thickness==Thickness && Expected.MaterialEntry==MaterialEntry && Expected.Exit==Exit &&
        Expected.CenterExit==CenterExit;
}
bool FOGWorldSolidTraversal::ContainsCenter(const FVector& Center) const
{
    if (!Center.IsFinite()) return false;
    const double T=FVector::DotProduct(Center-CenterEntry,Direction);
    const double End=FVector::DotProduct(CenterExit-CenterEntry,Direction);
    return T>=-GeometryTolerance && T<=End+GeometryTolerance &&
        (Center-CenterEntry-T*Direction).Size()<=GeometryTolerance;
}
bool FOGWorldBodyPassRule::TraversalCost(const FOGWorldSolidTraversal& Geometry,int32& Out) const
{
    Out=0;
    if (!Geometry.Validate() || Geometry.MaterialPath!=PhysicalMaterial.ToSoftObjectPath().ToString() ||
        (MaximumThicknessCentimeters>0 && Geometry.Thickness>MaximumThicknessCentimeters) ||
        !FMath::IsFinite(CapacityCostPerCentimeter) || CapacityCostPerCentimeter<0 || CapacityCost<=0) return false;
    const double Extra=FMath::CeilToDouble(Geometry.Thickness*CapacityCostPerCentimeter);
    if (!FMath::IsFinite(Extra) || Extra>MAX_int32-CapacityCost) return false;
    Out=CapacityCost+static_cast<int32>(Extra); return true;
}
bool OGWorldSolidTraversal::Witness(const FHitResult& Hit,const FVector& Velocity,double Radius,FOGWorldSolidTraversal& Out)
{
    const auto* Component=Hit.GetComponent();
    if (!Component || !Hit.bBlockingHit || Hit.bStartPenetrating || !Hit.PhysMaterial.IsValid() ||
        !Hit.BoneName.IsNone() || Hit.Item!=INDEX_NONE || !Velocity.IsFinite() || Velocity.IsNearlyZero() ||
        !Hit.ImpactNormal.IsNormalized() || FVector::DotProduct(Velocity,Hit.ImpactNormal)>=0 ||
        !ReadPrimitive(*Component,Out)) return false;
    Out.MaterialPath=Hit.PhysMaterial->GetPathName(); Out.Entry=Hit.ImpactPoint; Out.CenterEntry=Hit.Location;
    Out.Direction=Velocity.GetSafeNormal(); Out.ProjectileRadius=Radius;
    return Out.Solve();
}
UPrimitiveComponent* OGWorldSolidTraversal::Resolve(UWorld* World,const FOGWorldSolidTraversal& Saved)
{
    auto* Component=FindObject<UPrimitiveComponent>(nullptr,*Saved.ComponentPath);
    FOGWorldSolidTraversal Current;
    if (!Component || Component->GetWorld()!=World || !ReadPrimitive(*Component,Current) ||
        Current.ComponentClassPath!=Saved.ComponentClassPath || Current.Shape!=Saved.Shape ||
        Current.Extent!=Saved.Extent || !Current.ComponentTransform.Equals(Saved.ComponentTransform,0.0) ||
        !Saved.Validate()) return nullptr;
    auto* Body=Component->GetBodyInstance();
    const auto* Material=Body?Body->GetSimplePhysicalMaterial():nullptr;
    return Material && Material->GetPathName()==Saved.MaterialPath?Component:nullptr;
}
void AOGNativeWorldProjectile::ClearSolidIgnores()
{
    for (const auto& Part:IgnoredSolidComponents)
        if (Part.IsValid()) Collision->IgnoreComponentWhenMoving(Part.Get(),false);
    IgnoredSolidComponents.Reset();
}
bool AOGNativeWorldProjectile::AdvanceSolidTransit(float Delta,const FOGWorldProjectileView& View,FString& Error)
{
    if (ActiveSolidTransits.IsEmpty()) return true;
    if (!FMath::IsFinite(Delta) || Delta<0 || !Movement || !Collision)
    { Error=TEXT("Solid transit requires a valid native movement step."); return false; }
    ClearSolidIgnores();
    const FVector Start=GetActorLocation();
    const FVector Velocity=Movement->Velocity;
    double Travel=Velocity.Size()*Delta;
    if (!FMath::IsFinite(Travel) || Velocity.IsNearlyZero()) { Error=TEXT("Solid transit lost its accepted velocity."); return false; }
    TArray<int64> Cleared;
    for (const int64 Order:ActiveSolidTransits)
    {
        const auto* Pass=View.BodyPasses.FindByPredicate([&](const auto& P){return P.Observation==Order;});
        const auto* G=Pass && Pass->bHasSolidTraversal?&Pass->SolidTraversal:nullptr;
        auto* Part=G?OGWorldSolidTraversal::Resolve(GetWorld(),*G):nullptr;
        if (!Part || !G->ContainsCenter(Start) || !Velocity.GetSafeNormal().Equals(G->Direction,UE_KINDA_SMALL_NUMBER) ||
            Part->GetCollisionResponseToChannel(Collision->GetCollisionObjectType())!=ECR_Block ||
            Collision->GetCollisionResponseToChannel(Part->GetCollisionObjectType())!=ECR_Block)
        { ClearSolidIgnores(); Error=TEXT("Solid transit requires its original exact physical primitive, direction and collision responses."); return false; }
        const double Left=FVector::DotProduct(G->CenterExit-Start,G->Direction);
        if (Left<=0) { Cleared.Add(Order); continue; }
        Collision->IgnoreComponentWhenMoving(Part,true);
        IgnoredSolidComponents.AddUnique(Part);
        Travel=FMath::Min(Travel,Left);
    }
    for (int64 Order:Cleared) ActiveSolidTransits.Remove(Order);
    if (ActiveSolidTransits.IsEmpty()) { ClearSolidIgnores(); return true; }
    if (Travel<=0) return true;
    // Keep every other collision live. The nearest actual exit ends this
    // substep; remaining movement resumes only after that ignore is released.
    const FVector Direction=Velocity.GetSafeNormal();
    FHitResult Hit;
    AddActorWorldOffset(Direction*Travel,true,&Hit,ETeleportType::None);
    if (Hit.bBlockingHit || IsActorBeingDestroyed()) return true;
    const FVector End=GetActorLocation();
    if (!End.Equals(Start+Direction*Travel,GeometryTolerance))
    { Error=TEXT("Solid transit did not perform its actual swept movement."); return false; }
    for (const auto& Pass:View.BodyPasses)
        if (Pass.bHasSolidTraversal && ActiveSolidTransits.Contains(Pass.Observation) &&
            FVector::DotProduct(Pass.SolidTraversal.CenterExit-End,Pass.SolidTraversal.Direction)<=UE_DOUBLE_SMALL_NUMBER)
            ActiveSolidTransits.Remove(Pass.Observation);
    ClearSolidIgnores();
    return true;
}
