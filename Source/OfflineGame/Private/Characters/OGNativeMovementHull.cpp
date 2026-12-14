#include "OGNativeMovementHull.h"

#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SphereComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/ScopedMovementUpdate.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/MovementComponent.h"
#include "PhysicsEngine/BodyInstance.h"

namespace OGNativeHull
{
bool Reject(FString& Error,const TCHAR* Why) { Error=Why; return false; }

bool ConfiguredForQueries(UShapeComponent& Shape)
{
    // A withdrawn World actor may be temporarily suppressed while the new
    // body is staged. The underlying shape still needs actual query authority.
    const auto* Instance=Shape.GetBodyInstance();
    if (!Instance) return false;
    const auto Type=Instance->GetCollisionEnabled(false);
    return Type==ECollisionEnabled::QueryOnly || Type==ECollisionEnabled::QueryAndPhysics ||
        Type==ECollisionEnabled::QueryAndProbe;
}

bool DimensionsValid(EOGCharacterMovementShape Kind,const FVector& Size)
{
    if (Size.ContainsNaN() || !FMath::IsFinite(static_cast<float>(Size.X)) ||
        !FMath::IsFinite(static_cast<float>(Size.Y)) || !FMath::IsFinite(static_cast<float>(Size.Z))) return false;
    switch (Kind)
    {
        case EOGCharacterMovementShape::Inherit: return Size.IsZero();
        case EOGCharacterMovementShape::Capsule: return Size.X>SMALL_NUMBER && Size.Y>=Size.X && Size.Z==0;
        case EOGCharacterMovementShape::Sphere: return Size.X>SMALL_NUMBER && Size.Y==0 && Size.Z==0;
        case EOGCharacterMovementShape::Box: return Size.GetMin()>SMALL_NUMBER;
        default: return false;
    }
}

EOGCharacterMovementShape Read(const UShapeComponent& Shape,FVector& Dimensions)
{
    if (const auto* Capsule=Cast<UCapsuleComponent>(&Shape))
    {
        Dimensions=FVector(Capsule->GetUnscaledCapsuleRadius(),Capsule->GetUnscaledCapsuleHalfHeight(),0);
        return EOGCharacterMovementShape::Capsule;
    }
    if (const auto* Sphere=Cast<USphereComponent>(&Shape))
    {
        Dimensions=FVector(Sphere->GetUnscaledSphereRadius(),0,0);
        return EOGCharacterMovementShape::Sphere;
    }
    if (const auto* Box=Cast<UBoxComponent>(&Shape))
    {
        Dimensions=Box->GetUnscaledBoxExtent();
        return EOGCharacterMovementShape::Box;
    }
    Dimensions=FVector::ZeroVector;
    return EOGCharacterMovementShape::Inherit;
}

void ApplySize(UShapeComponent& Shape,const FVector& Size)
{
    if (auto* Capsule=Cast<UCapsuleComponent>(&Shape))
        Capsule->SetCapsuleSize(static_cast<float>(Size.X),static_cast<float>(Size.Y),true);
    else if (auto* Sphere=Cast<USphereComponent>(&Shape)) Sphere->SetSphereRadius(static_cast<float>(Size.X),true);
    else if (auto* Box=Cast<UBoxComponent>(&Shape)) Box->SetBoxExtent(Size,true);
}

bool BuildQuery(const UShapeComponent& Shape,const FVector& Dimensions,FCollisionShape& Out,double& Half)
{
    // Use this component's actual scale policy. Sphere and capsule do not
    // expand along non-uniform axes in the same way as a box.
    if (const auto* Capsule=Cast<UCapsuleComponent>(&Shape))
    {
        const double Scale=Capsule->GetScaledCapsuleRadius()/Capsule->GetUnscaledCapsuleRadius();
        const float Radius=static_cast<float>(Dimensions.X*Scale);
        const float Height=static_cast<float>(Dimensions.Y*Scale);
        if (!FMath::IsFinite(Radius) || Radius<=SMALL_NUMBER || !FMath::IsFinite(Height) || Height<Radius) return false;
        Half=Height; Out=FCollisionShape::MakeCapsule(Radius,Height); return true;
    }
    if (const auto* Sphere=Cast<USphereComponent>(&Shape))
    {
        const float Radius=static_cast<float>(Dimensions.X*Sphere->GetScaledSphereRadius()/Sphere->GetUnscaledSphereRadius());
        if (!FMath::IsFinite(Radius) || Radius<=SMALL_NUMBER) return false;
        Half=Radius; Out=FCollisionShape::MakeSphere(Radius); return true;
    }
    if (Cast<UBoxComponent>(&Shape))
    {
        const FVector Extent=Dimensions*Shape.GetComponentScale().GetAbs();
        if (!DimensionsValid(EOGCharacterMovementShape::Box,Extent)) return false;
        Half=Extent.Z; Out=FCollisionShape::MakeBox(Extent); return true;
    }
    return false;
}

bool FindMovement(AActor& Owner,UShapeComponent& Root,UMovementComponent*& Out,FString& Error)
{
    Out=nullptr;
    TArray<UMovementComponent*> All;
    Owner.GetComponents(All);
    for (auto* Candidate:All)
    {
        if (!IsValid(Candidate) || !Candidate->IsRegistered() || Candidate->UpdatedComponent!=&Root) continue;
        if (Out) return Reject(Error,TEXT("Two movement components claim the same root."));
        Out=Candidate;
    }
    if (auto* Character=Cast<ACharacter>(&Owner))
    {
        if (Character->GetCapsuleComponent()!=&Root || !Out || Out!=Character->GetCharacterMovement())
            return Reject(Error,TEXT("Character movement must retain its actual native capsule."));
    }
    return true;
}
}

bool FOGCharacterMovementHull::Validate(FString& Error) const
{
    if (!OGNativeHull::DimensionsValid(Shape,Dimensions) ||
        (Shape==EOGCharacterMovementShape::Inherit &&
            (bKeepGroundSupport || !CompatibleMovementModes.IsEmpty() || !CompatibleCustomModes.IsEmpty())))
        return OGNativeHull::Reject(Error,TEXT("A movement body needs exact positive shape dimensions or an unmodified inherited component."));
    TSet<uint8> Seen,Custom;
    for (const auto Entry:CompatibleMovementModes)
    {
        const uint8 Value=static_cast<uint8>(Entry.GetValue());
        if (Value>=MOVE_MAX || Seen.Contains(Value))
            return OGNativeHull::Reject(Error,TEXT("Movement admission modes must be distinct actual native modes."));
        Seen.Add(Value);
    }
    for (const uint8 Value:CompatibleCustomModes)
    {
        if (!Seen.Contains(MOVE_Custom) || Custom.Contains(Value))
            return OGNativeHull::Reject(Error,TEXT("Custom movement modes require a unique admitted custom family."));
        Custom.Add(Value);
    }
    return true;
}

bool FOGCharacterMovementHull::Matches(const FOGCharacterMovementHull& Other) const
{
    return Other.Shape==Shape && Other.Dimensions==Dimensions && Other.bKeepGroundSupport==bKeepGroundSupport &&
        Other.CompatibleMovementModes==CompatibleMovementModes && Other.CompatibleCustomModes==CompatibleCustomModes;
}

bool FOGNativeMovementHullChange::Stage(AActor* Owner,const FOGCharacterMovementHull& Wanted,
    const TSharedPtr<FOGNativeMovementHullChange>& Previous,TSharedPtr<FOGNativeMovementHullChange>& Out,FString& Error)
{
    using namespace OGNativeHull;
    Out.Reset();
    if (!Wanted.Validate(Error)) return false;
    if (Wanted.Shape==EOGCharacterMovementShape::Inherit && !Previous) return true;
    auto* Shape=IsValid(Owner)?Cast<UShapeComponent>(Owner->GetRootComponent()):nullptr;
    if (!IsInGameThread() || !IsValid(Shape) || !Shape->IsRegistered() || Shape->GetOwner()!=Owner ||
        Owner->IsActorBeingDestroyed() || !Shape->GetWorld() || Shape->IsSimulatingPhysics() ||
        !ConfiguredForQueries(*Shape))
        return Reject(Error,TEXT("The selected body requires a real queryable kinematic movement hull."));
    auto Plan=MakeShared<FOGNativeMovementHullChange>();
    Plan->Actor=Owner; Plan->Root=Shape; Plan->Requested=Wanted;
    Plan->Kind=Read(*Shape,Plan->Before);
    if (Plan->Kind==EOGCharacterMovementShape::Inherit || !DimensionsValid(Plan->Kind,Plan->Before) ||
        (Wanted.Shape!=EOGCharacterMovementShape::Inherit && Wanted.Shape!=Plan->Kind))
        return Reject(Error,TEXT("This body needs a different native movement-component family."));
    if (Previous && (!Previous->MatchesActive() || Previous->Root.Get()!=Shape))
        return Reject(Error,TEXT("The prior movement hull was removed or superseded."));
    Plan->Original=Previous?Previous->Original:Plan->Before;
    Plan->Target=Wanted.Shape==EOGCharacterMovementShape::Inherit?Plan->Original:Wanted.Dimensions;
    if (Plan->Kind!=EOGCharacterMovementShape::Box)
    {
        // Sphere and capsule APIs store floats. Use the realized dimensions
        // for the pending query, the commit witness and the publication check.
        Plan->Target.X=static_cast<float>(Plan->Target.X);
        Plan->Target.Y=static_cast<float>(Plan->Target.Y);
    }
    Plan->ObjectType=Shape->GetCollisionObjectType();
    Plan->Responses=Shape->GetCollisionResponseToChannels();
    Plan->BeforeTransform=Shape->GetComponentTransform();
    Plan->TargetCenter=Plan->BeforeTransform.GetTranslation();
    UMovementComponent* Authority=nullptr;
    if (!FindMovement(*Owner,*Shape,Authority,Error)) return false;
    Plan->Movement=Authority; Plan->bHasMovement=Authority!=nullptr;
    const bool Keep=Wanted.Shape==EOGCharacterMovementShape::Inherit?Previous->Requested.bKeepGroundSupport:Wanted.bKeepGroundSupport;
    auto* Character=Cast<UCharacterMovementComponent>(Authority);
    if ((Keep || !Wanted.CompatibleMovementModes.IsEmpty()) && !Character)
        return Reject(Error,TEXT("This authored movement requirement needs an actual character movement component."));
    if (Character)
    {
        if (Character->IsCrouching())
            return Reject(Error,TEXT("Finish the crouched movement before replacing the standing body."));
        Plan->Mode=Character->MovementMode.GetValue(); Plan->CustomMode=Character->CustomMovementMode;
        if ((!Wanted.CompatibleMovementModes.IsEmpty() && !Wanted.CompatibleMovementModes.Contains(Plan->Mode)) ||
            (Plan->Mode==MOVE_Custom && !Wanted.CompatibleCustomModes.IsEmpty() &&
                !Wanted.CompatibleCustomModes.Contains(Plan->CustomMode)))
            return Reject(Error,TEXT("The actual movement mode does not admit this body."));
        if (Keep && Character->IsMovingOnGround() && Character->CurrentFloor.IsWalkableFloor())
        {
            const auto& Floor=Character->CurrentFloor.HitResult;
            auto* Ground=Floor.GetComponent();
            if (!Floor.IsValidBlockingHit() || !IsValid(Ground) || !Ground->IsRegistered() ||
                Ground->GetWorld()!=Owner->GetWorld() || Ground->GetOwner()==Owner)
                return Reject(Error,TEXT("The current movement contact has lost its native support."));
            Plan->Support=Ground; Plan->SupportAt=Ground->GetComponentTransform();
            FCollisionShape Query; double OldHalf=0,NewHalf=0;
            if (!BuildQuery(*Shape,Plan->Before,Query,OldHalf) || !BuildQuery(*Shape,Plan->Target,Query,NewHalf))
                return Reject(Error,TEXT("Unable to resolve the actual movement support."));
            Plan->bPreserveSupport=true;
            Plan->TargetCenter+=Shape->GetUpVector()*(NewHalf-OldHalf);
        }
    }
    if (!Plan->ValidateBefore(Error)) return false;
    Out=MoveTemp(Plan);
    return true;
}

bool FOGNativeMovementHullChange::ValidateBefore(FString& Error) const
{
    using namespace OGNativeHull;
    auto* Owner=Actor.Get(); auto* Shape=Root.Get();
    UMovementComponent* Authority=nullptr; FVector Size;
    if (bApplied || !Owner || Owner->IsActorBeingDestroyed() || !Shape || Shape!=Owner->GetRootComponent() ||
        !Shape->IsRegistered() || Shape->GetOwner()!=Owner || !Shape->GetWorld() || Shape->IsSimulatingPhysics() ||
        Read(*Shape,Size)!=Kind || Size!=Before || !Shape->GetComponentTransform().Equals(BeforeTransform) ||
        !ConfiguredForQueries(*Shape) || Shape->GetCollisionObjectType()!=ObjectType ||
        !(Shape->GetCollisionResponseToChannels()==Responses) ||
        !FindMovement(*Owner,*Shape,Authority,Error) || Authority!=Movement.Get() || bHasMovement!=(Authority!=nullptr))
        return Reject(Error,TEXT("The prepared movement root, movement authority or collision filter changed."));
    if (const auto* Character=Cast<UCharacterMovementComponent>(Authority))
        if (Character->IsCrouching() || Character->MovementMode!=Mode ||
            (Mode==MOVE_Custom && Character->CustomMovementMode!=CustomMode) ||
            (bPreserveSupport && (!Character->IsMovingOnGround() || !Character->CurrentFloor.IsWalkableFloor() ||
                !Support.IsValid() || !Support->IsRegistered() || Character->CurrentFloor.HitResult.GetComponent()!=Support.Get() ||
                !Support->GetComponentTransform().Equals(SupportAt))))
            return Reject(Error,TEXT("The movement mode or grounded support changed during preparation."));
    FCollisionShape Query; double Half=0;
    if (!BuildQuery(*Shape,Target,Query,Half) || !TargetCenter.IsFinite() || !BeforeTransform.IsValid())
        return Reject(Error,TEXT("The prepared movement hull has invalid native scale or transform."));
    if (Target==Before) return true;
    FCollisionQueryParams Params(SCENE_QUERY_STAT(OGMovementHull),false,Owner);
    if (Shape->GetWorld()->OverlapBlockingTestByChannel(TargetCenter,BeforeTransform.GetRotation(),ObjectType,
        Query,Params,FCollisionResponseParams(Responses)))
        return Reject(Error,TEXT("The changed body would overlap a blocking surface at its actual position."));
    return true;
}

bool FOGNativeMovementHullChange::MatchesActive() const
{
    auto* Owner=Actor.Get(); auto* Shape=Root.Get(); FVector Size;
    if (!bApplied || !Owner || !Shape || !Shape->IsRegistered() || Shape!=Owner->GetRootComponent() ||
        Shape->GetOwner()!=Owner || Shape->IsSimulatingPhysics() || OGNativeHull::Read(*Shape,Size)!=Kind ||
        (bHasMovement && (!Movement.IsValid() || Movement->UpdatedComponent!=Shape))) return false;
    if (Size==Target) return true;
    const auto* Character=Cast<UCharacterMovementComponent>(Movement.Get());
    return Kind==EOGCharacterMovementShape::Capsule && Character && Character->IsCrouching() &&
        Size.X==Target.X && Size.Y<=Target.Y && Size.Y>=Size.X;
}

bool FOGNativeMovementHullChange::Apply(FString& Error)
{
    if (!ValidateBefore(Error)) return false;
    auto* Shape=Root.Get();
    if (Before==Target) { bApplied=true; return true; }
    {
        FScopedMovementUpdate Scope(Shape,EScopedUpdate::DeferredUpdates);
        OGNativeHull::ApplySize(*Shape,Target);
        if (bPreserveSupport) Shape->SetWorldLocation(TargetCenter,false,nullptr,ETeleportType::TeleportPhysics);
        bApplied=true;
        if (!MatchesActive() || !Shape->GetComponentLocation().Equals(TargetCenter))
        {
            Scope.RevertMove();
            OGNativeHull::ApplySize(*Shape,Before); bApplied=false;
            return OGNativeHull::Reject(Error,TEXT("The movement root refused its prepared dimensions."));
        }
        if (auto* Character=Cast<UCharacterMovementComponent>(Movement.Get())) Character->bForceNextFloorCheck=true;
    }
    if (MatchesActive()) return true;
    Rollback();
    return OGNativeHull::Reject(Error,TEXT("The movement hull changed during overlap publication."));
}

void FOGNativeMovementHullChange::Rollback()
{
    auto* Shape=Root.Get(); FVector Size;
    if (!bApplied || !Shape || !Actor.IsValid() || Actor->GetRootComponent()!=Shape ||
        OGNativeHull::Read(*Shape,Size)!=Kind || Size!=Target || Shape->IsSimulatingPhysics()) return;
    bApplied=false;
    if (Before==Target) return;
    FScopedMovementUpdate Scope(Shape,EScopedUpdate::DeferredUpdates);
    OGNativeHull::ApplySize(*Shape,Before);
    if (bPreserveSupport && Shape->GetComponentLocation().Equals(TargetCenter))
        Shape->SetWorldLocation(BeforeTransform.GetTranslation(),false,nullptr,ETeleportType::TeleportPhysics);
    if (auto* Character=Cast<UCharacterMovementComponent>(Movement.Get())) Character->bForceNextFloorCheck=true;
}

void FOGNativeMovementHullChange::Describe(FJsonObject& Payload) const
{
    auto Proof=MakeShared<FJsonObject>();
    const TCHAR* Name=Kind==EOGCharacterMovementShape::Capsule?TEXT("capsule"):
        (Kind==EOGCharacterMovementShape::Sphere?TEXT("sphere"):TEXT("box"));
    Proof->SetStringField(TEXT("shape"),Name);
    Proof->SetBoolField(TEXT("preserve_actual_support"),bPreserveSupport);
    Proof->SetBoolField(TEXT("movement_bound"),bHasMovement);
    Proof->SetNumberField(TEXT("movement_mode"),static_cast<uint8>(Mode));
    if (Mode==MOVE_Custom) Proof->SetNumberField(TEXT("custom_mode"),CustomMode);
    const auto Set=[&](const TCHAR* Field,const FVector& V)
    {
        auto Values=MakeShared<FJsonObject>();
        Values->SetNumberField(TEXT("x"),V.X); Values->SetNumberField(TEXT("y"),V.Y); Values->SetNumberField(TEXT("z"),V.Z);
        Proof->SetObjectField(Field,Values);
    };
    Set(TEXT("previous_local_cm"),Before); Set(TEXT("target_local_cm"),Target);
    Set(TEXT("native_scale"),BeforeTransform.GetScale3D());
    Set(TEXT("support_adjustment_cm"),TargetCenter-BeforeTransform.GetTranslation());
    Payload.SetObjectField(TEXT("prepared_root_collision"),Proof);
}
