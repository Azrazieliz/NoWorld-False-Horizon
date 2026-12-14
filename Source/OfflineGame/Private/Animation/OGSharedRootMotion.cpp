#include "OGSharedRootMotion.h"
#include "OGNativeClimbExit.h"

#include "Animation/OGSharedMotionControllerComponent.h"
#include "Animation/OGSharedCookedMotionAnimInstance.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimationAsset.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"

bool OGSharedRoot::Ready(const ACharacter* Owner,const USkeletalMeshComponent* Driver,const UAnimSequence* Sequence)
{
    if (!IsValid(Owner) || Owner->IsActorBeingDestroyed() || !Owner->HasAuthority() || !Owner->GetActorEnableCollision() ||
        !IsValid(Driver) || !Driver->IsRegistered() || Driver->GetOwner()!=Owner || Driver->GetWorld()!=Owner->GetWorld() ||
        !IsValid(Sequence) || !Sequence->HasRootMotion() || !FMath::IsFinite(Sequence->GetPlayLength()) ||
        Sequence->GetPlayLength()<=0.f || !Sequence->GetSkeleton() || !Driver->GetSkeletalMeshAsset() ||
        Driver->GetSkeletalMeshAsset()->GetSkeleton()!=Sequence->GetSkeleton() ||
        !Driver->GetComponentTransform().IsValid() || !Owner->GetActorTransform().IsValid()) return false;
    const auto Rate=Sequence->GetSamplingFrameRate();
    const auto* Root=Owner->GetCapsuleComponent();
    const auto* Movement=Owner->GetCharacterMovement();
    return Rate.Numerator>0 && Rate.Denominator>0 && IsValid(Root) && Root->IsRegistered() &&
        Root==Owner->GetRootComponent() && Root->IsQueryCollisionEnabled() && !Root->IsSimulatingPhysics() &&
        IsValid(Movement) && Movement->IsRegistered() && Movement->IsActive() && Movement->UpdatedComponent==Root &&
        Movement->MovementMode!=MOVE_None && Movement->MaxSimulationIterations>0 &&
        FMath::IsFinite(Movement->MaxSimulationTimeStep) && Movement->MaxSimulationTimeStep>0.f;
}

bool OGSharedRoot::Target(ACharacter* Owner,USkeletalMeshComponent* Driver,UAnimSequence* Sequence,
    double Begin,double End,FTransform& Out)
{
    if (!Ready(Owner,Driver,Sequence) || !FMath::IsFinite(Begin) || !FMath::IsFinite(End) ||
        Begin<0. || End<=Begin || End>Sequence->GetPlayLength()) return false;
    const FAnimExtractContext Extraction(Begin,true);
    const FTransform Local=Sequence->ExtractRootMotionFromRange(Begin,End,Extraction);
    if (!Local.IsValid()) return false;
    // UE accounts for the actual component-to-actor offset, including a
    // nested rig's visual axes and pivot. Relative yaw alone is insufficient.
    const FTransform Delta=Driver->ConvertLocalRootMotionToWorld(Local);
    if (!Delta.IsValid()) return false;
    Out=Owner->GetActorTransform();
    Out.SetLocation(Out.GetLocation()+Delta.GetTranslation());
    Out.SetRotation((Delta.GetRotation()*Out.GetRotation()).GetNormalized());
    return Out.IsValid();
}

bool UOGSharedMotionControllerComponent::AdvanceAuthoredRootMotion(float DeltaSeconds,float& AcceptedSourceTime)
{
    auto* Character=Cast<ACharacter>(GetOwner());
    auto* Driver=PlayingDriverParts.IsEmpty()?nullptr:PlayingDriverParts[0].Get();
    auto* Sequence=CurrentSequence.Get();
    const auto Grant=ClimbExit;
    if (!bApplyingRootMotion || (!Grant && !bPermitAuthoritativeRootMotion) || bSceneTimeLocked || !bPlaying ||
        !OGSharedRoot::Ready(Character,Driver,Sequence) || !FMath::IsFinite(DeltaSeconds) || DeltaSeconds<0.f ||
        !FMath::IsFinite(PlaybackRate) || PlaybackRate<=0.f || !FMath::IsFinite(ExternalPacing) || ExternalPacing<0.f ||
        SequenceSeconds!=Sequence->GetPlayLength()) return false;
    const uint64 Generation=PlaybackGeneration;
    if (Grant && (!Grant->CanAdvance(*this) || PlaybackGeneration!=Generation)) return false;
    const double Length=SequenceSeconds;
    const double Speed=double(PlaybackRate)*ExternalPacing;
    const double Hz=Sequence->GetSamplingFrameRate().AsDecimal();
    auto* Movement=Character->GetCharacterMovement();
    const int32 Budget=Movement->MaxSimulationIterations;
    const auto StillCurrent=[&]()
    {
        if (PlaybackGeneration!=Generation || !bPlaying || !bApplyingRootMotion ||
            (Grant?!Grant->Owns(*this):!bPermitAuthoritativeRootMotion) ||
            bAppearanceRetired || CurrentSequence.Get()!=Sequence || PlayingDriverParts.IsEmpty() ||
            PlayingDriverParts[0].Get()!=Driver || !OGSharedRoot::Ready(Character,Driver,Sequence) ||
            Movement!=Character->GetCharacterMovement()) return false;
        auto* Node=Cast<UOGSharedCookedMotionAnimInstance>(Driver->GetAnimInstance());
        return Node && Node->OwnsSharedMotion(this,Generation) && Node->GetCurrentAsset()==Sequence;
    };
    if (!StillCurrent()) return false;
    RootPendingSeconds+=double(DeltaSeconds)*Speed;
    if (!FMath::IsFinite(RootPendingSeconds)) return false;
    // Split both at measured source samples and loop boundaries, not one
    // chord for an entire curved stride. A hitch can cost another frame:
    // pending time is retained, never skipped or reported as completed.
    for (int32 Step=0;Speed>0. && Step<Budget && RootPendingSeconds>0.;++Step)
    {
        if (!bLooping && RootSourceClock>=Length) break;
        const double Cycle=bLooping?FMath::FloorToDouble(RootSourceClock/Length):0.;
        const double Base=Cycle*Length;
        const double Begin=RootSourceClock-Base;
        double Sample=FMath::FloorToDouble(Begin*Hz)+1.;
        if (Sample/Hz<=Begin) Sample+=1.;
        const double RequestedEnd=Begin+RootPendingSeconds;
        double End=FMath::Min(FMath::Min(Length,Sample/Hz),
            FMath::Min(RequestedEnd,Begin+double(Movement->MaxSimulationTimeStep)*Speed));
        if (bHasContact && Cycle>LastContactCycle && SourceContactSeconds>Begin && SourceContactSeconds<End)
            End=SourceContactSeconds;
        const double Next=Base+End;
        if (!FMath::IsFinite(Next) || Next<=RootSourceClock) return false;
        FTransform Destination;
        if (!OGSharedRoot::Target(Character,Driver,Sequence,Begin,End,Destination) || !StillCurrent()) return false;
        if (Grant && (!Grant->Allows(Destination) || !StillCurrent())) return false;
        FHitResult Hit;
        const auto Displacement=Destination.GetLocation()-Character->GetActorLocation();
        if (!Displacement.IsZero() || !Destination.GetRotation().Equals(Character->GetActorQuat()))
            Movement->MoveUpdatedComponent(Displacement,Destination.GetRotation(),true,&Hit);
        if (!StillCurrent() || Hit.bBlockingHit || Hit.bStartPenetrating ||
            !Character->GetActorTransform().Equals(Destination) || (Grant && !Grant->DidMove(Destination))) return false;
        RootPendingSeconds=End==RequestedEnd?0.:FMath::Max(0.,RootPendingSeconds-(End-Begin));
        RootSourceClock=Next;
        // Give the event consumer its opportunity to cancel or replace us
        // before crossing the next cycle in this same game-thread tick.
        if (bHasContact && SourceContactSeconds>=0.f && SourceContactSeconds<=Length &&
            End>=SourceContactSeconds && Cycle>LastContactCycle) break;
    }
    AcceptedSourceTime=static_cast<float>(RootSourceClock);
    if (!FMath::IsFinite(AcceptedSourceTime) || (bLooping && RootSourceClock/Length>=MAX_int32)) return false;
    const double LocalPhase=bLooping?FMath::Fmod(RootSourceClock,Length)/Length:
        FMath::Clamp(RootSourceClock/Length,0.,1.);
    for (int32 I=0;I<PlayingDriverParts.Num();++I)
    {
        auto* Part=PlayingDriverParts[I].Get();
        auto* Node=IsValid(Part)?Cast<UOGSharedCookedMotionAnimInstance>(Part->GetAnimInstance()):nullptr;
        if (!Node || !Node->OwnsSharedMotion(this,Generation) || !PlayingSequenceLengths.IsValidIndex(I) ||
            !PlayingSequences.IsValidIndex(I) || Node->GetCurrentAsset()!=PlayingSequences[I].Get()) return false;
        Node->SetPosition(static_cast<float>(PlayingSequenceLengths[I]*LocalPhase),false);
        if (!StillCurrent()) return false;
    }
    return true;
}
