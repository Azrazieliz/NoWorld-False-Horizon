#include "OGCharacterVersionCandidate.h"
#include "Characters/OGNativeAttachment.h"

#include "Animation/OGSharedPoseAdaptation.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "GameFramework/Actor.h"

namespace
{
bool IsTransferSupport(const USceneComponent* Component,const UWorld* World,FName Socket)
{
    return IsValid(Component) && Component->IsRegistered() && Component->GetWorld()==World &&
        IsValid(Component->GetOwner()) && !Component->GetOwner()->IsActorBeingDestroyed() &&
        (Socket.IsNone() || OGNativeAttachment::Live(Component,Socket));
}
}

bool UOGCharacterAppearanceComponent::FVersionCandidate::FPhase::Capture(
    UOGSharedMotionControllerComponent* InMotion,FString& Error)
{
    if (!IsValid(InMotion) || !InMotion->IsIndependentAppearanceBoundary())
    { Error=TEXT("The existing action must reach an independent presentation boundary."); return false; }
    Motion=InMotion;
    Playback=InMotion->GetPlaybackGeneration();
    Rig=InMotion->GetNativeRigRevision();
    Action=InMotion->CurrentAction;
    SourceClip=InMotion->CurrentSourceClipId;
    Elapsed=InMotion->GetSourcePlaybackSeconds();
    Pace=InMotion->GetExternalPacing();
    bPlaying=InMotion->IsPlayingAction();
    return Matches(InMotion,Error);
}

bool UOGCharacterAppearanceComponent::FVersionCandidate::FPhase::Matches(
    const UOGSharedMotionControllerComponent* InMotion,FString& Error) const
{
    if (!IsValid(InMotion) || InMotion!=Motion.Get() || !InMotion->IsIndependentAppearanceBoundary() ||
        InMotion->GetPlaybackGeneration()!=Playback || InMotion->GetNativeRigRevision()!=Rig ||
        InMotion->IsPlayingAction()!=bPlaying || InMotion->CurrentAction!=Action ||
        InMotion->CurrentSourceClipId!=SourceClip || !FMath::IsFinite(Elapsed) || Elapsed<0 ||
        InMotion->GetSourcePlaybackSeconds()!=Elapsed || !FMath::IsFinite(Pace) ||
        Pace<0 || InMotion->GetExternalPacing()!=Pace)
    { Error=TEXT("The exact source clock, controller or movement authority changed during preparation."); return false; }
    for (const auto& Lease:InMotion->ActiveMotionLeases)
        if (!Lease || !Lease->ValidateResidency(Error)) return false;
    return true;
}

bool UOGCharacterAppearanceComponent::FVersionCandidate::PrepareMotion(
    const UOGCharacterAppearanceComponent& Previous,UOGSharedPoseAdaptationDefinition* Pose,FString& Error)
{
    if (bMotionPrepared || !IsIntact(Previous,Error) || !Before.Capture(Previous.GetMotionController(),Error)) return false;
    TargetPose=Pose;
    const auto* Visual=Target->ResolveRenderedWardrobe(Requested,bSafe,Error);
    if (!Visual) return false;
    TArray<UOGSharedPoseAdaptationReceiver*> Receivers;
    Previous.GetOwner()->GetComponents(Receivers);
    for (auto* Active:Receivers)
    {
        if (!IsValid(Active) || !Active->bActive || Active->Controller.Get()!=Before.Motion.Get()) continue;
        if (PreviousPose.IsValid() || Active->BoundContext.EntityId!=Previous.OwnedBinding.Manifestation)
        { Error=TEXT("The old body does not own one exact pose receiver."); return false; }
        PreviousPose=Active;
        if (Active->HasPerformedAnchor())
        { Error=TEXT("Release the current interaction reach before changing this body."); return false; }
        if (!Pose) continue;
        for (const auto& Pair:Active->Anchors)
        {
            if (Pair.Value.bPerformed) continue;
            // Different capability sets can remove an anchor. Never retain a
            // stale target or silently retarget a held object to a nearby hand.
            if (!Pose->Chains.ContainsByPredicate([&](const auto& C)
                {return C.Key==Pair.Key && C.Target==EOGSharedPoseTarget::PhysicalAnchor;})) continue;
            auto* Original=Pair.Value.Component.Get();
            if (!IsTransferSupport(Original,Previous.GetWorld(),Pair.Value.Socket)) continue;
            auto* Destination=TransferAnchor(Previous,Original,*Visual,Pair.Value.Socket);
            if (!IsTransferSupport(Destination,Previous.GetWorld(),Pair.Value.Socket))
            { Error=TEXT("The replacement lacks a unique support for an existing physical anchor."); return false; }
            Anchors.Add({Original,Destination,Pair.Key,Pair.Value.Socket});
        }
    }
    if (Pose)
    {
        // The real receiver is not activated until after commit. Reserve
        // independent drivers now, including for different masks on equal rigs.
        Controller->bUseIdenticalTopologyLeaderPose=false;
        Controller->bGroupPartsByReferencePose=false;
    }
    if (!Controller.IsValid() || !Before.Matches(Previous.GetMotionController(),Error)) return false;
    if (Controller->StagePresentationContinuity(*Before.Motion.Get(),bResumed,Continuity))
        Continuity=bResumed?TEXT("Original motion and source phase retained."):TEXT("No active presentation to transfer.");
    // Incompatible non-authoritative performances are explicit interruptions.
    // A changed source, partial start or ownership loss is never a clean end.
    if (!After.Capture(Controller.Get(),Error) || After.bPlaying!=bResumed ||
        (bResumed && (!Before.bPlaying || Before.SourceClip!=After.SourceClip || Before.Action!=After.Action ||
            Before.Pace!=After.Pace)))
    { Error=TEXT("The hidden controller did not acquire the exact independent source."); return false; }
    bMotionPrepared=true;
    return IsIntact(Previous,Error);
}

bool UOGCharacterAppearanceComponent::FVersionCandidate::CheckMotion(
    const UOGCharacterAppearanceComponent& Previous,FString& Error) const
{
    if (!bMotionPrepared) return Controller.IsValid() && !Controller->IsPlayingAction();
    if (!After.Matches(Controller.Get(),Error) || TargetPose.IsStale()) return false;
    // The old action is deliberately retired after the durable commit, not
    // while reviewing or staging the change. Never revive that controller.
    if (Previous.bCanonicalWithheld) return true;
    if (!Before.Matches(Previous.GetMotionController(),Error) || PreviousPose.IsStale()) return false;
    auto* Active=PreviousPose.Get();
    if (Active && (!Active->bActive || Active->HasPerformedAnchor() || Active->Controller!=Before.Motion ||
        Active->BoundContext.EntityId!=Previous.OwnedBinding.Manifestation))
    { Error=TEXT("The live pose authority changed before publication."); return false; }
    const auto* Visual=Target->ResolveRenderedWardrobe(Requested,bSafe,Error);
    if (!Visual) return false;
    if (Active && TargetPose.IsValid())
        for (const auto& Pair:Active->Anchors)
            if (!Pair.Value.bPerformed && IsTransferSupport(Pair.Value.Component.Get(),Previous.GetWorld(),Pair.Value.Socket) &&
                TargetPose->Chains.ContainsByPredicate([&](const auto& C)
                    {return C.Key==Pair.Key && C.Target==EOGSharedPoseTarget::PhysicalAnchor;}) &&
                !Anchors.ContainsByPredicate([&](const auto& Row){return Row.Key==Pair.Key;}))
            { Error=TEXT("A new physical support was acquired while preparing the replacement."); return false; }
    for (const auto& Row:Anchors)
    {
        const auto* Original=Active?Active->Anchors.Find(Row.Key):nullptr;
        if (!Original || Original->Component!=Row.Source || Original->Socket!=Row.Socket ||
            !IsTransferSupport(Row.Source.Get(),Previous.GetWorld(),Row.Socket) ||
            !IsTransferSupport(Row.Target.Get(),Previous.GetWorld(),Row.Socket) ||
            TransferAnchor(Previous,Row.Source.Get(),*Visual,Row.Socket)!=Row.Target.Get())
        { Error=TEXT("The active physical anchor was released or changed during preparation."); return false; }
    }
    return true;
}

bool UOGCharacterAppearanceComponent::FVersionCandidate::PublishMotion(
    UOGCharacterAppearanceComponent& Installed,FString& Error) const
{
    if (!bMotionPrepared || !After.Matches(Installed.GetMotionController(),Error) || TargetPose.IsStale()) return false;
    if (!TargetPose.IsValid()) return Anchors.IsEmpty();
    TArray<UOGSharedPoseAdaptationReceiver*> Receivers;
    Installed.GetOwner()->GetComponents(Receivers);
    UOGSharedPoseAdaptationReceiver* Active=nullptr;
    for (auto* Candidate:Receivers)
    {
        if (!IsValid(Candidate) || !Candidate->bActive || Candidate->Controller.Get()!=Controller.Get()) continue;
        if (Active || Candidate->Prepared.Get()!=TargetPose.Get() ||
            Candidate->BoundContext.EntityId!=Installed.OwnedBinding.Manifestation)
        { Error=TEXT("The new body has an unexpected native pose owner."); return false; }
        Active=Candidate;
    }
    if (!Active) { Error=TEXT("The prepared pose adaptation has not acquired the new controller."); return false; }
    for (const auto& Row:Anchors)
    {
        const auto* Existing=Active->Anchors.Find(Row.Key);
        if (!IsTransferSupport(Row.Target.Get(),Installed.GetWorld(),Row.Socket) ||
            (Existing && (Existing->Component!=Row.Target || Existing->Socket!=Row.Socket)) ||
            !Active->BindPhysicalAnchor(Row.Key,Row.Target.Get(),Row.Socket))
        { Error=TEXT("The replacement could not retain its prepared physical support."); return false; }
    }
    // Real geometry must be measured again by the receiver. Neither a plant,
    // a matching role nor a retained clock proves contact on the new body.
    return true;
}

void UOGCharacterAppearanceComponent::FVersionCandidate::DescribeMotion(FJsonObject& Payload) const
{
    auto Detail=MakeShared<FJsonObject>();
    Detail->SetStringField(TEXT("disposition"),bResumed?TEXT("same_original_phase"):
        Before.bPlaying?TEXT("interrupted"):TEXT("inactive"));
    if (bResumed)
    {
        Detail->SetStringField(TEXT("source_clip"),After.SourceClip.ToString());
        Detail->SetStringField(TEXT("action"),After.Action.ToString());
        Detail->SetNumberField(TEXT("previous_source_seconds"),Before.Elapsed);
        Detail->SetNumberField(TEXT("prepared_source_seconds"),After.Elapsed);
        Detail->SetNumberField(TEXT("pacing"),After.Pace);
    }
    TArray<FString> Keys;
    for (const auto& Row:Anchors) Keys.Add(Row.Key.ToString());
    Keys.Sort();
    TArray<TSharedPtr<FJsonValue>> Bound;
    for (const auto& Key:Keys) Bound.Add(MakeShared<FJsonValueString>(Key));
    Detail->SetArrayField(TEXT("physical_anchor_keys"),MoveTemp(Bound));
    Payload.SetObjectField(TEXT("prepared_motion"),Detail);
}
