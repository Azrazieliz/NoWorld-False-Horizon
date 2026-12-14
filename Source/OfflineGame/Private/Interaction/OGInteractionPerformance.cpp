#include "Interaction/OGSystemicInteractionRuntime.h"
#include "Components/SceneComponent.h"
#include "GameFramework/Actor.h"
#include "Engine/World.h"

bool FOGSystemicInteractionRuntime::PrepareOriginalPerformance(const FOGInteractionActionNode& Node,FString& Error)
{
    if (!ValidatePerformedStaging(Node,Error)) return false;
    if (!Presentation) return true;
    if (Entry.bPrivacyPresentation || !Presentation->SupportsNativePerformance())
        return Presentation->PrepareActionPresentation(Node,Participants,Entry.bPrivacyPresentation,Error);
    TArray<FOGSharedMotionSelection> Chosen;
    if (!Presentation->SelectNativeSources(Node,Participants,Chosen,Error) || Chosen.Num()!=Participants.Num())
    { if (Error.IsEmpty()) Error=TEXT("The selected source set lost one of its original participants."); return false; }
    auto Candidate=Participants;
    for (int32 I=0;I<Participants.Num();++I)
    {
        const auto& Before=Participants[I].OriginalMotion;
        if (!Before.IsEmpty() && !(Before==Chosen[I]))
        { Error=TEXT("An original performed track cannot be replaced within an action occurrence."); return false; }
        Candidate[I].OriginalMotion=MoveTemp(Chosen[I]);
    }
    if (!Presentation->PrepareActionPresentation(Node,Candidate,false,Error)) return false;
    for (int32 I=0;I<Participants.Num();++I)
        Participants[I].OriginalMotion=MoveTemp(Candidate[I].OriginalMotion);
    return true;
}

bool FOGSystemicInteractionRuntime::ValidatePerformedStaging(const FOGInteractionActionNode& Node,FString& Error) const
{
    if (!Node.UsesNativePerformance() || Entry.World.IsExplicitlyNull()) return true;
    if (!Entry.World.IsValid() || (!Entry.bPrivacyPresentation && (!Presentation || !Presentation->SupportsNativePerformance())))
    { Error=TEXT("The original interaction needs its live World performance receiver."); return false; }
    for (const auto& Reach:Node.Constraints)
    {
        if (!Reach.bEnvironment) continue;
        const auto* State=Participants.FindByPredicate([&](const auto& P){return P.Binding.Role==Reach.ParticipantRole;});
        auto* Anchor=State?State->StagingAnchor.Get():nullptr;
        auto* Target=Reach.ResolveEnvironment(Anchor,Node.EnvironmentAnchorTag);
        if (!Target || Target->GetWorld()!=Entry.World.Get() ||
            !Target->GetSocketTransform(Reach.TargetSocket,RTS_World).IsValid())
        { Error=TEXT("The original staging environment is no longer available."); return false; }
    }
    return true;
}

USceneComponent* FOGInteractionConstraint::ResolveEnvironment(AActor* Anchor,FName AnchorTag) const
{
    if (!bEnvironment || !IsValid(Anchor) || Anchor->IsActorBeingDestroyed() || AnchorTag.IsNone() ||
        !Anchor->ActorHasTag(TEXT("OGInteractionAnchor")) || !Anchor->ActorHasTag(AnchorTag) ||
        TargetPart.IsNone() || TargetSocket.IsNone()) return nullptr;
    TArray<USceneComponent*> Components;
    Anchor->GetComponents(Components);
    USceneComponent* Selected=nullptr;
    for (auto* Part:Components)
    {
        if (!IsValid(Part) || !Part->IsRegistered() || !Part->ComponentHasTag(TargetPart)) continue;
        if (Selected || Part->GetOwner()!=Anchor || !Part->DoesSocketExist(TargetSocket)) return nullptr;
        Selected=Part;
    }
    return Selected;
}

bool FOGInteractionActionNode::ValidateNativePerformance(const TSet<FName>& Roles,bool Installed,FString& Error) const
{
    const auto HasSource=[&](FName Role)
    {
        if (Role.IsNone() || !Roles.Contains(Role)) return false;
        if (!SharedSceneAction.IsNone() && !RequiredRoles.Contains(Role)) return false;
        return AnimationBindings.ContainsByPredicate([&](const auto& B)
        {
            return B.Role==Role && (SharedSceneAction.IsNone()
                ? !B.SharedGameplayAction.IsNone() && !B.SharedGameplayContext.IsNone()
                : !B.SharedSceneRole.IsNone());
        });
    };
    TMap<FName,TSet<FName>> Effectors,Layers;
    for (const auto& C:Constraints)
    {
        if (!C.IsNative() && !Installed) continue; // existing external adapter
        if (!HasSource(C.ParticipantRole) || C.Effector.IsNone() || C.TargetPart.IsNone() ||
            C.TargetSocket.IsNone() || !C.TargetOffset.IsFinite() ||
            (C.bEnvironment ? !C.TargetRole.IsNone() || EnvironmentAnchorTag.IsNone() :
                !Roles.Contains(C.TargetRole) || C.TargetRole.IsNone()) ||
            Effectors.FindOrAdd(C.ParticipantRole).Contains(C.Effector))
        { Error=TEXT("A native reach needs a unique performing chain and exact participant or environment socket."); return false; }
        Effectors.FindOrAdd(C.ParticipantRole).Add(C.Effector);
    }
    const auto Timed=[&](const TArray<FOGSharedMorphKey>& Keys)
    {
        double Prior=-1;
        for (const auto& Point:Keys)
        {
            if (!FMath::IsFinite(Point.TimeSeconds) || Point.TimeSeconds<0 || Point.TimeSeconds<=Prior ||
                Point.TimeSeconds>DurationSeconds || !FMath::IsFinite(Point.Weight) ||
                Point.Weight<0 || Point.Weight>1) return false;
            Prior=Point.TimeSeconds;
        }
        return !Keys.IsEmpty();
    };
    for (const auto& Face:FaceLayers)
    {
        if (!HasSource(Face.ParticipantRole) || Face.Layer.IsNone() ||
            Layers.FindOrAdd(Face.ParticipantRole).Contains(Face.Layer) ||
            (Face.Expressions.IsEmpty() && Face.Gaze.IsEmpty()) ||
            (Face.Gaze.IsEmpty()
                ? !Face.LookAtRole.IsNone() || !Face.LookAtPart.IsNone() || !Face.LookAtSocket.IsNone()
                : !Roles.Contains(Face.LookAtRole) || Face.LookAtRole==Face.ParticipantRole ||
                  Face.LookAtPart.IsNone() || Face.LookAtSocket.IsNone() || !Timed(Face.Gaze)))
        { Error=TEXT("A face layer needs one original performing role, timed channels and a distinct actual gaze target."); return false; }
        Layers.FindOrAdd(Face.ParticipantRole).Add(Face.Layer);
        TSet<FName> Names;
        for (const auto& Curve:Face.Expressions)
        {
            if (Curve.Semantic.IsNone() || Names.Contains(Curve.Semantic) || !Timed(Curve.Keys))
            { Error=TEXT("Each semantic face layer must have distinct, ordered source expression channels."); return false; }
            Names.Add(Curve.Semantic);
        }
    }
    return true;
}
