#include "Interaction/OGFoundationInteractionHost.h"
#include "Characters/OGNativeAttachment.h"

#include "Animation/OGSharedMotionControllerComponent.h"
#include "Animation/OGSharedMotionSceneComponent.h"
#include "Animation/OGSharedPoseAdaptation.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/Actor.h"

namespace
{
float PerformedWeight(const TArray<FOGSharedMorphKey>& Keys,double Time)
{
    if (Keys.IsEmpty() || Time<Keys[0].TimeSeconds) return 0.f;
    if (Time>=Keys.Last().TimeSeconds) return Keys.Last().Weight;
    int32 Lower=0,Upper=Keys.Num()-1;
    while (Upper-Lower>1)
    {
        const int32 Mid=Lower+(Upper-Lower)/2;
        if (Keys[Mid].TimeSeconds<=Time) Lower=Mid;
        else Upper=Mid;
    }
    const double Span=static_cast<double>(Keys[Upper].TimeSeconds)-Keys[Lower].TimeSeconds;
    return FMath::Lerp(Keys[Lower].Weight,Keys[Upper].Weight,static_cast<float>((Time-Keys[Lower].TimeSeconds)/Span));
}
}

bool UOGFoundationInteractionHost::SelectNativeSources(const FOGInteractionActionNode& Node,
    const TArray<FOGInteractionParticipantState>& Participants,TArray<FOGSharedMotionSelection>& Out,FString& Error) const
{
    Out.Reset();
    const bool Shared=!Node.SharedSceneAction.IsNone();
    TArray<FOGSharedMotionParticipant> Roles;
    TArray<int32> Indices;
    TArray<FOGSharedMotionSelection> Selected;
    Selected.SetNum(Participants.Num());
    for (int32 I=0;I<Participants.Num();++I)
    {
        const auto& P=Participants[I];
        const FOGInteractionAnimationBinding* Binding=nullptr;
        if (!Node.ResolveAnimationBinding(P,Binding,Error)) return false;
        const bool Active=Shared?Node.RequiredRoles.Contains(P.Binding.Role):
            Binding && !Binding->SharedGameplayAction.IsNone();
        if (!Active)
        {
            if (!P.OriginalMotion.IsEmpty())
            { Error=TEXT("A retained original track no longer belongs to this role."); return false; }
            continue;
        }
        auto* Actual=FindBoundActor(P.Binding.Character.EntityId);
        auto* Motion=FindMotionController(Actual);
        if (!Binding || !IsValid(Actual) || Actual!=P.Binding.Actor.Get() || !IsValid(Motion) ||
            Motion->GetOwner()!=Actual || !Motion->IsRegistered() || Actual->GetWorld()!=GetWorld())
        { Error=TEXT("Original motion selection requires the exact participating body."); return false; }
        auto Required=P.OriginalMotion;
        if (P.bRetargetOriginal)
        {
            FOGSharedMotionSelection Compatible;
            if (!P.VerifiedVersionTransition.IsValid() || !Required.IsSet() ||
                !Motion->SelectPerformance(Shared?Node.SharedSceneAction:Binding->SharedGameplayAction,
                    Shared?Node.SharedSceneContext:Binding->SharedGameplayContext,false,Shared?Node.RequiredRoles.Num():1,
                    Shared?Binding->SharedSceneRole:NAME_None,Required.Clip,true,Compatible) ||
                (!(Required==Compatible) && !Required.SameMeasuredTake(Compatible)))
            { Error=TEXT("The current body cannot reproduce the original admitted source take."); return false; }
            Required=MoveTemp(Compatible);
        }
        if (Shared)
        {
            auto& Role=Roles.AddDefaulted_GetRef(); Role.Controller=Motion; Role.SourceRole=Binding->SharedSceneRole;
            Role.Selection=Required; Indices.Add(I);
        }
        else
        {
            Selected[I]=Required;
            if (!Motion->SelectStagedPerformance(Binding->SharedGameplayAction,Binding->SharedGameplayContext,
                false,1,NAME_None,Selected[I]))
            { Error=TEXT("The original individual performance cannot be reopened on this body."); return false; }
        }
    }
    if (Shared)
    {
        if (Roles.Num()!=Node.RequiredRoles.Num() || !GetOwner())
        { Error=TEXT("An original scene needs all of its actual active roles."); return false; }
        TStrongObjectPtr<UOGSharedMotionSceneComponent> Candidate(NewObject<UOGSharedMotionSceneComponent>(GetOwner()));
        Candidate->Participants=MoveTemp(Roles);
        TArray<FOGSharedMotionSelection> Takes;
        if (!Candidate->SelectStagedScene(Node.SharedSceneAction,Node.SharedSceneContext,false,Takes,Error) ||
            Takes.Num()!=Indices.Num()) return false;
        for (int32 I=0;I<Indices.Num();++I) Selected[Indices[I]]=MoveTemp(Takes[I]);
    }
    Out=MoveTemp(Selected);
    return true;
}

void UOGFoundationInteractionHost::ReleaseNativePerformance(UOGSharedMotionControllerComponent* Only)
{
    for (int32 I=PerformedReaches.Num()-1;I>=0;--I)
    {
        const auto Saved=PerformedReaches[I];
        if (Only && Saved.Motion.Get()!=Only) continue;
        PerformedReaches.RemoveAtSwap(I);
        if (auto* Receiver=Saved.Receiver.Get()) Receiver->EndPerformedReach(this,Saved.Key,Saved.Generation);
    }
    TArray<FFaceRestore> Release;
    for (int32 I=PerformedFaces.Num()-1;I>=0;--I)
    {
        if (Only && PerformedFaces[I].Motion.Get()!=Only) continue;
        Release.Add(PerformedFaces[I]); PerformedFaces.RemoveAtSwap(I);
    }
    for (const auto& Saved:Release)
        if (auto* Face=Saved.Body.Get()) Face->ReleaseExpressionPerformance(this,Saved.Key);
}

bool UOGFoundationInteractionHost::UpdateNativePerformance(const FOGInteractionActionNode& Node,
    const TArray<FOGInteractionParticipantState>& Participants,double Time,bool Preflight,FString& Error)
{
    if (Node.FaceLayers.IsEmpty() && Node.Constraints.IsEmpty()) return true;
    const bool AcceptTargets=bAcceptStagedTargets;
    if (!Preflight) bAcceptStagedTargets=false;
    const auto FindRole=[&](FName Role)->const FOGInteractionParticipantState*
    {
        const auto* State=Participants.FindByPredicate([&](const auto& P){return P.Binding.Role==Role;});
        if (!State) return nullptr;
        auto* Physical=State->Binding.Actor.Get();
        if (!Physical || Physical!=FindBoundActor(State->Binding.Character.EntityId) || Physical->IsActorBeingDestroyed() ||
            Physical->IsHidden() || Physical->GetWorld()!=GetWorld()) return nullptr;
        return State;
    };
    const auto Observed=[&](FName Role,FName Part,FName SourceJoint,FName& Socket)->USceneComponent*
    {
        const auto* State=FindRole(Role);
        if (!State) return nullptr;
        auto* Target=FindMotionController(State->Binding.Actor.Get());
        if (!IsValid(Target) || !Target->IsRegistered() || Target->GetOwner()!=State->Binding.Actor.Get()) return nullptr;
        USkeletalMeshComponent* Selected=nullptr;
        for (const auto& Ref:Target->GetNativeParts())
        {
            auto* Mesh=Ref.Get();
            if (!IsValid(Mesh) || !Mesh->ComponentHasTag(Part)) continue;
            if (Selected || Mesh->GetOwner()!=Target->GetOwner() || !Mesh->IsRegistered() ||
                !Mesh->GetVisibleFlag() || Mesh->bHiddenInGame) return nullptr;
            Selected=Mesh;
        }
        if (!Selected) return nullptr;
        Socket=Target->ResolvePartSourceBone(Selected,SourceJoint);
        if (Socket.IsNone() || !OGNativeAttachment::Live(Selected,Socket)) return nullptr;
        const auto Transform=Selected->GetSocketTransform(Socket,RTS_World);
        return Transform.IsValid() && Transform.GetScale3D().GetMin()>SMALL_NUMBER?Selected:nullptr;
    };
    struct FPerformer
    {
        const FOGInteractionParticipantState* State=nullptr;
        UOGSharedMotionControllerComponent* Motion=nullptr;
        FName Action,Source;
        bool Finished=false;
    };
    const auto Resolve=[&](FName Role,FPerformer& Out)
    {
        Out.State=FindRole(Role);
        const FOGInteractionAnimationBinding* Binding=nullptr;
        if (!Out.State || !Node.ResolveAnimationBinding(*Out.State,Binding,Error) || !Binding)
        { if (Error.IsEmpty()) Error=TEXT("The original performing role is not present."); return false; }
        auto* Actor=Out.State->Binding.Actor.Get();
        Out.Motion=FindMotionController(Actor);
        if (!IsValid(Out.Motion) || Out.Motion->GetOwner()!=Actor || !Out.Motion->IsRegistered())
        { Error=TEXT("The current performer lost its actual motion controller."); return false; }
        const bool Scene=!Node.SharedSceneAction.IsNone();
        Out.Action=Scene?Node.SharedSceneAction:Binding->SharedGameplayAction;
        if (Preflight)
        {
            Out.Source=Out.State->OriginalMotion.Clip;
            if (Out.Action.IsNone() || !Out.State->OriginalMotion.IsSet())
            { Error=TEXT("The selected source role cannot drive this physical performance."); return false; }
        }
        else
        {
            const auto* Saved=OwnedMotions.FindByPredicate([&](const auto& M){return M.Motion.Get()==Out.Motion;});
            if (!Saved || !Saved->bOwnsPlayback || Saved->Action!=Out.Action ||
                Saved->Generation!=Out.Motion->GetPlaybackGeneration() ||
                (!Saved->bFinished && (!Out.Motion->IsPlayingAction() || Saved->Source!=Out.Motion->CurrentMotionId ||
                    Out.State->OriginalMotion.Clip!=Out.Motion->CurrentSourceClipId)))
            { Error=TEXT("The original performance was interrupted by a different native action."); return false; }
            Out.Finished=Saved->bFinished;
            Out.Source=Out.Motion->CurrentSourceClipId;
        }
        return true;
    };
    for (const auto& Reach:Node.Constraints)
    {
        if (!Reach.IsNative()) continue;
        FPerformer Actor;
        if (!Resolve(Reach.ParticipantRole,Actor)) return false;
        if (Actor.Finished) continue;
        FName Socket=Reach.TargetSocket;
        auto* Target=Reach.bEnvironment
            ? Reach.ResolveEnvironment(Actor.State->StagingAnchor.Get(),Node.EnvironmentAnchorTag)
            : Observed(Reach.TargetRole,Reach.TargetPart,Reach.TargetSocket,Socket);
        if (!IsValid(Target) || Target->GetWorld()!=GetWorld() || !Target->IsRegistered() ||
            !Target->GetSocketTransform(Socket,RTS_World).IsValid())
        { Error=TEXT("The exact interaction target is not currently observable."); return false; }
        TArray<UOGSharedPoseAdaptationReceiver*> Candidates;
        Actor.Motion->GetOwner()->GetComponents(Candidates);
        UOGSharedPoseAdaptationReceiver* Receiver=nullptr;
        for (auto* Candidate:Candidates)
        {
            if (!IsValid(Candidate) || !Candidate->bActive || Candidate->Controller.Get()!=Actor.Motion) continue;
            if (Receiver) { Error=TEXT("This performer has ambiguous native pose ownership."); return false; }
            Receiver=Candidate;
        }
        if (!Receiver || !Receiver->IsRegistered())
        { Error=TEXT("This source reach requires its native anatomical adaptation."); return false; }
        if (Preflight)
        {
            if (!Receiver->CanPerformReach(this,Reach.Effector,Actor.Action,Actor.Source,Error)) return false;
            continue;
        }
        if (!Receiver->BindPerformedReach(this,Reach.Effector,Target,Socket,Reach.TargetOffset,AcceptTargets,Error))
            return false;
        if (!PerformedReaches.ContainsByPredicate([&](const auto& R)
            {return R.Receiver.Get()==Receiver && R.Key==Reach.Effector && R.Generation==Actor.Motion->GetPlaybackGeneration();}))
        {
            auto& Saved=PerformedReaches.AddDefaulted_GetRef();
            Saved.Motion=Actor.Motion; Saved.Receiver=Receiver; Saved.Key=Reach.Effector;
            Saved.Generation=Actor.Motion->GetPlaybackGeneration();
        }
    }
    for (const auto& Face:Node.FaceLayers)
    {
        FPerformer Actor;
        if (!Resolve(Face.ParticipantRole,Actor)) return false;
        if (Actor.Finished) continue;
        UOGCharacterAppearanceComponent* Body=nullptr;
        TArray<UOGCharacterAppearanceComponent*> Bodies;
        Actor.Motion->GetOwner()->GetComponents(Bodies);
        for (auto* Candidate:Bodies)
        {
            if (!IsValid(Candidate) || Candidate->GetMotionController()!=Actor.Motion) continue;
            if (Body) { Error=TEXT("A semantic face must have one actual rendered body."); return false; }
            Body=Candidate;
        }
        if (!Body) { Error=TEXT("The selected role has no current semantic expression rig."); return false; }
        FName Socket;
        auto* Target=Face.Gaze.IsEmpty()?nullptr:Observed(Face.LookAtRole,Face.LookAtPart,Face.LookAtSocket,Socket);
        if (!Face.Gaze.IsEmpty() && !Target)
        { Error=TEXT("The intended gaze target is no longer present."); return false; }
        if (Preflight)
        {
            TArray<FName> Names;
            for (const auto& Channel:Face.Expressions) Names.Add(Channel.Semantic);
            if (!Body->CanPrepareExpressionPerformance(*Actor.Motion,Names,!Face.Gaze.IsEmpty(),Error)) return false;
            continue;
        }
        TMap<FName,float> Weights;
        for (const auto& Channel:Face.Expressions) Weights.Add(Channel.Semantic,PerformedWeight(Channel.Keys,Time));
        if (!Body->ReplaceExpressionPerformance(this,Face.Layer,MoveTemp(Weights),Target,Socket,
            PerformedWeight(Face.Gaze,Time),Error)) return false;
        if (!PerformedFaces.ContainsByPredicate([&](const auto& F){return F.Body.Get()==Body && F.Key==Face.Layer;}))
        {
            auto& Saved=PerformedFaces.AddDefaulted_GetRef();
            Saved.Motion=Actor.Motion; Saved.Body=Body; Saved.Key=Face.Layer;
        }
    }
    return true;
}
