#include "Animation/OGNativeClimbExit.h"

#include "Animation/OGSharedMotionControllerComponent.h"
#include "Animation/AnimSequence.h"
#include "Animation/OGSharedRootMotion.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Combat/OGDiagnosticCombatComponent.h"
#include "Combat/OGWorldActionRuntime.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Controller.h"
#include "World/OGStartingRegionPresentation.h"

namespace
{
bool RepeatClimbProbe(const AOGWorldPrototypeCharacter& Character,const FHitResult& Saved)
{
    if (!Saved.IsValidBlockingHit() || !IsValid(Saved.GetComponent()) || !Saved.GetComponent()->IsRegistered() ||
        Saved.GetComponent()->GetWorld()!=Character.GetWorld() || !Saved.TraceStart.IsFinite() ||
        !Saved.TraceEnd.IsFinite() || Saved.TraceStart.Equals(Saved.TraceEnd)) return false;
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(OGRepeatClimbProbe),false,&Character);
    FHitResult Hit;
    return Character.GetWorld()->LineTraceSingleByChannel(Hit,Saved.TraceStart,Saved.TraceEnd,ECC_Visibility,Query) &&
        Hit.IsValidBlockingHit() && Hit.GetComponent()==Saved.GetComponent() && Hit.Item==Saved.Item &&
        Hit.ImpactPoint.Equals(Saved.ImpactPoint) && Hit.ImpactNormal.Equals(Saved.ImpactNormal);
}
}

bool FOGNativeClimbExit::Current() const
{
    const auto* Body=Owner.Get();
    const auto* T=Permission.Get();
    const auto* View=Appearance.Get();
    const auto* Driver=Motion.Get();
    if (bCancelled || !Body || Body->IsActorBeingDestroyed() || !Body->HasAuthority() || !Body->GetWorld() ||
        Body->ActiveClimbExit.Get()!=this || !Player.IsValid() || Body->GetController()!=Player.Get() ||
        !Body->IsLocallyControlled() || !Body->IsFoundationWorldInputAllowed() || Body->CurrentCarrier.IsValid() ||
        !Body->GetActorTransform().Equals(Expected) ||
        (Body->DiagnosticCombat && Body->DiagnosticCombat->IsWorldDefeated()) ||
        (Body->ActionRuntime && Body->ActionRuntime->HasActiveAction()) ||
        !T || Body->GetTraversalCapabilities()!=T || T->GetTraversalMode()!=EOGTraversalMode::Climbing ||
        !(T->ClimbExit==Policy) || !View || !View->IsRegistered() || View->GetOwner()!=Body ||
        !View->IsOwnedManifestationBound() || View->PublicationSerial!=Publication || View->bInstalling ||
        View->bRefreshing || View->bRefreshRequested ||
        View->GetMotionController()!=Driver || !Driver || !Driver->IsRegistered() || Driver->GetOwner()!=Body ||
        Driver->GetNativeRigRevision()!=Rig || Driver->bPermitAuthoritativeRootMotion ||
        Driver->bAppearanceRetired || Driver->IsSceneTimeLocked() || Driver->ActiveCombatReceipt.IsValid() ||
        Driver->FinishingCombatReceipt.IsValid() || !Driver->CombatQueue.IsEmpty() ||
        Body->CurrentClimbSurfaceActor.Get()!=Wall.GetActor() || Body->CurrentClimbSurfaceComponent.Get()!=Wall.GetComponent())
        return false;
    const auto* Capsule=Body->GetCapsuleComponent();
    const auto* Movement=Body->GetCharacterMovement();
    return Capsule && Root.Get()==Capsule && Capsule->GetScaledCapsuleRadius()==Radius &&
        Capsule->GetScaledCapsuleHalfHeight()==HalfHeight && Movement && Movement->UpdatedComponent==Capsule &&
        Movement->MovementMode==MOVE_Flying && Movement->Velocity.IsNearlyZero();
}

bool FOGNativeClimbExit::Reprobe() const
{
    if (!Current() || !Permission->CanCommandCurrentMode()) return false;
    auto* Body=Owner.Get();
    if (!Body || !RepeatClimbProbe(*Body,Wall) || !RepeatClimbProbe(*Body,Floor)) return false;
    UObject* Climbable=Wall.GetComponent();
    if (!Climbable->GetClass()->ImplementsInterface(UOGClimbableSurface::StaticClass()))
        Climbable=Wall.GetActor();
    return IsValid(Climbable) && Climbable->GetClass()->ImplementsInterface(UOGClimbableSurface::StaticClass()) &&
        IOGClimbableSurface::Execute_CanClimb(Climbable,Body,Wall.ImpactPoint,Wall.ImpactNormal) && Current();
}

bool FOGNativeClimbExit::LandingFits(const FVector& Center) const
{
    auto* Body=Owner.Get();
    if (!Body || !Body->GetCharacterMovement() || !Center.IsFinite() ||
        FVector::Dist(Center,LandingCenter)>Policy.MaximumLandingErrorCm ||
        !Body->HasClearCapsuleAt(Center) || !Body->IsWithinDeclaredPlayableBoundary(Center)) return false;
    FFindFloorResult Support;
    Body->GetCharacterMovement()->FindFloor(Center,Support,false,nullptr);
    return Support.IsWalkableFloor() && Support.HitResult.GetComponent()==Floor.GetComponent() &&
        Support.HitResult.Item==Floor.Item && Support.HitResult.IsValidBlockingHit();
}

bool FOGNativeClimbExit::Start(AOGWorldPrototypeCharacter& Body,const FHitResult& Lower,const FHitResult& Top,
    const FVector& Lift,const FVector& Landing)
{
    if (bArmed || bCancelled || !Body.GetCapsuleComponent() || !Body.GetTraversalCapabilities() ||
        !Lift.IsFinite() || !Landing.IsFinite() || !IsValid(Lower.GetComponent()) || !IsValid(Top.GetComponent())) return false;
    Owner=&Body;
    Player=Body.GetController();
    Permission=Body.GetTraversalCapabilities();
    Policy=Permission->ClimbExit;
    Root=Body.GetCapsuleComponent();
    Radius=Body.GetCapsuleComponent()->GetScaledCapsuleRadius();
    HalfHeight=Body.GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    if (Policy.Action.IsNone() || Policy.SourceClipId.IsNone() || !FMath::IsFinite(Policy.MaximumLandingErrorCm) ||
        !FMath::IsFinite(Policy.MaximumPathDeviationCm) || Policy.MaximumLandingErrorCm<0.f ||
        Policy.MaximumPathDeviationCm<0.f || Policy.MaximumLandingErrorCm>Radius || Policy.MaximumPathDeviationCm>Radius)
        return false;
    Wall=Lower;
    Floor=Top;
    Expected=Body.GetActorTransform();
    StartCenter=Expected.GetLocation();
    LiftCenter=Lift;
    LandingCenter=Landing;
    TInlineComponentArray<UOGCharacterAppearanceComponent*> Views;
    Body.GetComponents(Views);
    for (auto* Candidate:Views)
    {
        if (!IsValid(Candidate) || !Candidate->IsRegistered() || !Candidate->IsOwnedManifestationBound()) continue;
        if (Appearance.IsValid()) return false;
        Appearance=Candidate;
    }
    if (!Appearance.IsValid()) return false;
    Motion=Appearance->GetMotionController();
    if (!Motion.IsValid()) return false;
    Publication=Appearance->PublicationSerial;
    Rig=Motion->GetNativeRigRevision();
    Generation=Motion->GetPlaybackGeneration();
    if (!Reprobe() || !Motion->IsIndependentAppearanceBoundary() ||
        (Motion->IsPlayingAction() && Motion->CurrentContext!=TEXT("Traversal"))) return false;
    return Motion->PlayResolvedAction(Policy.Action,TEXT("Traversal"),false,1,NAME_None,Policy.SourceClipId,
        false,nullptr,0.f,nullptr,Body.ActiveClimbExit);
}

bool FOGNativeClimbExit::Prepare(UOGSharedMotionControllerComponent& Controller,const FOGSharedMotionEntry& Entry,
    USkeletalMeshComponent* Driver,UAnimSequence* Sequence)
{
    FString Error;
    if (bArmed || Motion.Get()!=&Controller || Generation!=Controller.GetPlaybackGeneration() ||
        !Controller.IsIndependentAppearanceBoundary() || Entry.GameplayAction!=Policy.Action ||
        Entry.SourceClipId!=Policy.SourceClipId || !Entry.bUsesRootMotion || Entry.bLoop ||
        Entry.bContainsMatureContent || Entry.RequiredParticipants!=1 || !Entry.AuthoredSceneId.IsNone() ||
        !Entry.SceneRole.IsNone() || Entry.ContactSeconds>=0.f || !Entry.ContactNotify.IsNone() ||
        Entry.bNaturalCompletionContact || !Reprobe() || !Appearance->ValidateCurrentBinding(Error)) return false;
    // Measure the proposed original once. No scaled travel or destination
    // correction: an incompatible original cannot make this climb succeed.
    FTransform Endpoint;
    return IsValid(Sequence) && OGSharedRoot::Target(Owner.Get(),Driver,Sequence,0.,Sequence->GetPlayLength(),Endpoint) &&
        Allows(Endpoint) && LandingFits(Endpoint.GetLocation()) && Current() &&
        Generation==Controller.GetPlaybackGeneration() && Controller.IsIndependentAppearanceBoundary();
}

void FOGNativeClimbExit::Arm(uint64 Playback)
{
    Generation=Playback;
    bArmed=true;
}

bool FOGNativeClimbExit::Owns(const UOGSharedMotionControllerComponent& Controller) const
{
    return bArmed && !bCancelled && Motion.Get()==&Controller && Controller.ClimbExit.Get()==this &&
        Controller.GetPlaybackGeneration()==Generation && Controller.bApplyingRootMotion &&
        Controller.IsPlayingAction() && Controller.CurrentAction==Policy.Action &&
        Controller.CurrentSourceClipId==Policy.SourceClipId && Controller.CurrentContext==TEXT("Traversal");
}

bool FOGNativeClimbExit::CanAdvance(const UOGSharedMotionControllerComponent& Controller) const
{
    return Owns(Controller) && Reprobe() && Owns(Controller);
}

bool FOGNativeClimbExit::Allows(const FTransform& Destination) const
{
    if (!Current() || !Destination.IsValid() || !Destination.GetRotation().GetUpVector().Equals(FVector::UpVector) ||
        !Destination.GetScale3D().Equals(Expected.GetScale3D())) return false;
    const auto Center=Destination.GetLocation();
    const double Deviation=FMath::Min(FMath::PointDistToSegment(Center,StartCenter,LiftCenter),
        FMath::PointDistToSegment(Center,LiftCenter,LandingCenter));
    return Deviation<=Policy.MaximumPathDeviationCm && Owner->IsWithinDeclaredPlayableBoundary(Center);
}

bool FOGNativeClimbExit::DidMove(const FTransform& Destination)
{
    Expected=Destination;
    return Current();
}

bool FOGNativeClimbExit::CanLand(const UOGSharedMotionControllerComponent& Controller) const
{
    FString Error;
    return CanAdvance(Controller) && Appearance->ValidateCurrentBinding(Error) &&
        LandingFits(Expected.GetLocation()) && Current() && Owns(Controller);
}

bool FOGNativeClimbExit::Land()
{
    if (!Current() || !LandingFits(Expected.GetLocation())) return false;
    auto* Body=Owner.Get();
    Body->ActiveClimbExit.Reset();
    Body->EndClimb();
    auto* Movement=Body->GetCharacterMovement();
    if (!Movement || Movement->MovementMode!=MOVE_Falling || !Body->GetActorTransform().Equals(Expected) ||
        !Permission.IsValid() || Permission->GetTraversalMode()!=EOGTraversalMode::Ground ||
        !LandingFits(Body->GetActorLocation())) return false;
    Movement->SetMovementMode(MOVE_Walking);
    return Movement->IsMovingOnGround();
}

void FOGNativeClimbExit::Cancel()
{
    auto* Driver=Motion.Get();
    const bool bStop=Driver && Owns(*Driver);
    bCancelled=true;
    if (bStop) Driver->StopAction();
}

void AOGWorldPrototypeCharacter::StartMeasuredClimbExit(const FHitResult& Support,const FHitResult& Floor,
    const FVector& Lift,const FVector& Landing)
{
    if (ActiveClimbExit || !TraversalCapabilities || !GetCharacterMovement()) return;
    ConsumeMovementInputVector();
    GetCharacterMovement()->StopMovementImmediately();
    bClimbTopBlocked=true;
    CurrentClimbSurfaceActor=Support.GetActor();
    CurrentClimbSurfaceComponent=Support.GetComponent();
    if (!TraversalCapabilities->ClimbExit.Requested())
    {
        // The legacy capability does not depend on an optional performance.
        // Use its already cleared two segments, not an unchecked teleport.
        // An explicitly requested clip can never fall through to this path.
        auto* Movement=GetCharacterMovement();
        const auto CanContinue=[&]()
        {
            return IsValid(this) && !IsActorBeingDestroyed() && HasAuthority() &&
                IsFoundationWorldInputAllowed() && TraversalCapabilities &&
                !TraversalCapabilities->ClimbExit.Requested() && TraversalCapabilities->CanCommandCurrentMode() &&
                TraversalCapabilities->GetTraversalMode()==EOGTraversalMode::Climbing &&
                IsValid(Movement) && Movement==GetCharacterMovement() && Movement->MovementMode==MOVE_Flying &&
                Movement->UpdatedComponent==GetCapsuleComponent() && GetActorEnableCollision() &&
                GetCapsuleComponent() && GetCapsuleComponent()->IsQueryCollisionEnabled() &&
                RepeatClimbProbe(*this,Support) && RepeatClimbProbe(*this,Floor);
        };
        const auto MoveSegment=[&](const FVector& Destination)
        {
            if (!CanContinue() || !IsWithinDeclaredPlayableBoundary(Destination)) return false;
            FHitResult Block;
            Movement->MoveUpdatedComponent(Destination-GetActorLocation(),GetActorQuat(),true,&Block);
            return !Block.bBlockingHit && !Block.bStartPenetrating && CanContinue() && GetActorLocation().Equals(Destination);
        };
        const bool bReached=MoveSegment(Lift) && MoveSegment(Landing);
        FFindFloorResult Actual;
        if (bReached) Movement->FindFloor(GetActorLocation(),Actual,false,nullptr);
        if (IsValid(this) && !IsActorBeingDestroyed() && Movement==GetCharacterMovement() &&
            IsValid(Movement) && Movement->MovementMode==MOVE_Flying && IsFoundationWorldInputAllowed())
        {
            const bool bLanded=bReached && Actual.IsWalkableFloor() &&
                Actual.HitResult.GetComponent()==Floor.GetComponent() && Actual.HitResult.Item==Floor.Item;
            EndClimb();
            if (bLanded && Movement==GetCharacterMovement() && Movement->MovementMode==MOVE_Falling &&
                GetActorLocation().Equals(Landing)) Movement->SetMovementMode(MOVE_Walking);
        }
        return;
    }
    auto Attempt=MakeShared<FOGNativeClimbExit>();
    ActiveClimbExit=Attempt;
    if (!Attempt->Start(*this,Support,Floor,Lift,Landing) && ActiveClimbExit==Attempt)
        InterruptMeasuredClimbExit();
}

void AOGWorldPrototypeCharacter::InterruptMeasuredClimbExit()
{
    auto Previous=MoveTemp(ActiveClimbExit);
    if (Previous) Previous->Cancel();
}

bool AOGWorldPrototypeCharacter::RefreshMeasuredClimbExit()
{
    const auto Active=ActiveClimbExit;
    if (!Active) return false;
    if (!Active->Current() || !Active->Motion.IsValid() || !Active->Owns(*Active->Motion.Get()))
    {
        InterruptMeasuredClimbExit();
        if (GetCharacterMovement() && GetCharacterMovement()->MovementMode==MOVE_Flying &&
            IsFoundationWorldInputAllowed()) EndClimb(); // do not overwrite another movement owner
        return true;
    }
    ConsumeMovementInputVector();
    return true;
}
