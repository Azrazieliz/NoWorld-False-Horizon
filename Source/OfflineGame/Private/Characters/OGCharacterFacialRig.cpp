#include "Characters/OGCharacterAppearanceComponent.h"

#include "Animation/OGSharedMotionControllerComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/Actor.h"

namespace
{
bool ObservedFaceTarget(const USceneComponent* Component,const UWorld* World,FName Socket)
{
    if (!IsValid(Component) || !Component->IsRegistered() || Component->GetWorld()!=World ||
        !IsValid(Component->GetOwner()) || Component->GetOwner()->IsHidden() ||
        Component->GetOwner()->IsActorBeingDestroyed() || Component->bHiddenInGame ||
        !Component->GetVisibleFlag() || Socket.IsNone() || !Component->DoesSocketExist(Socket)) return false;
    const auto Transform=Component->GetSocketTransform(Socket,RTS_World);
    return Transform.IsValid() && Transform.GetLocation().IsFinite();
}
}

void UOGCharacterAppearanceComponent::InvalidateExpressionFrames(bool bClearPerformances)
{
    // Cooked evaluators can still hold immutable frames. Their cancellation
    // witness is independent of the body IK and gameplay action clocks.
    if (FacialLifetime) *FacialLifetime=true;
    FacialLifetime.Reset();
    if (bClearPerformances) Performances.Reset();
}

float UOGCharacterAppearanceComponent::ExpressionWeight(FName Semantic) const
{
    float Weight=SemanticWeights.FindRef(Semantic);
    for (const auto& Row:Performances)
        if (Row.Owner.IsValid()) Weight+=Row.Weights.FindRef(Semantic);
    return FMath::Clamp(Weight,0.f,1.f);
}

bool UOGCharacterAppearanceComponent::CanPrepareExpressionPerformance(const UOGSharedMotionControllerComponent& Motion,
    const TArray<FName>& Semantics,bool bUsesGaze,FString& Error) const
{
    if (!IsInGameThread() || bInstalling || !IsRegistered() || !Motion.IsRegistered() ||
        GetMotionController()!=&Motion || Motion.GetNativeParts()!=ActiveParts || !ActiveDefinitionLease ||
        !ActiveDefinitionLease->ValidateResidency(Error) || (bUsesGaze && ActiveWardrobeContract.GazeJoints.IsEmpty()))
    { if (Error.IsEmpty()) Error=TEXT("The required expression or gaze has no actual compatible rendered body."); return false; }
    for (const auto Semantic:Semantics)
        if (Semantic.IsNone() || !ActiveWardrobeContract.Expressions.ContainsByPredicate([&](const auto& Entry)
            {return Entry.Semantic==Semantic;}))
        { Error=TEXT("This body lacks an original semantic expression mapping."); return false; }
    return true;
}

bool UOGCharacterAppearanceComponent::ReplaceExpressionPerformance(UObject* SourceOwner,FName Key,
    TMap<FName,float>&& Weights,USceneComponent* Target,FName Socket,float GazeWeight,FString& Error)
{
    const auto* Motion=GetMotionController();
    if (!IsInGameThread() || bInstalling || !IsRegistered() || !IsValid(SourceOwner) ||
        SourceOwner->GetWorld()!=GetWorld() || Key.IsNone() || !IsValid(Motion) || !Motion->IsRegistered() ||
        Motion->GetNativeParts()!=ActiveParts || !ActiveDefinitionLease || !ActiveDefinitionLease->ValidateResidency(Error) ||
        !FMath::IsFinite(GazeWeight) || GazeWeight<0 || GazeWeight>1 ||
        (GazeWeight>0 && (ActiveWardrobeContract.GazeJoints.IsEmpty() || !ObservedFaceTarget(Target,GetWorld(),Socket))))
    { if (Error.IsEmpty()) Error=TEXT("The performance has no current exact native body or observed gaze target."); return false; }
    for (const auto& Pair:Weights)
    {
        const auto* Mapping=ActiveWardrobeContract.Expressions.FindByPredicate([&](const auto& E){return E.Semantic==Pair.Key;});
        if (!Mapping || !FMath::IsFinite(Pair.Value) || Pair.Value<0 || Pair.Value>1 ||
            (Pair.Value>0 && !Mapping->Joints.IsEmpty() && !Motion->IsPlayingAction()))
        { Error=TEXT("An admitted expression has no live native mapping on this body."); return false; }
    }
    if (GazeWeight>0 && !Motion->IsPlayingAction())
    { Error=TEXT("A live source pose is required for skeletal gaze."); return false; }
    // One observer per performance boundary. Independent expression owners
    // may blend, but the same eyes may not silently follow two different aims.
    for (const auto& Row:Performances)
        if (Row.Owner.IsValid() && (Row.Owner.Get()!=SourceOwner || Row.Key!=Key) && Row.GazeWeight>0 &&
            GazeWeight>0 && (Row.Target.Get()!=Target || Row.Socket!=Socket))
        { Error=TEXT("A different performance still owns the coordinated gaze."); return false; }
    const int32 At=Performances.IndexOfByPredicate([&](const auto& Row){return Row.Owner.Get()==SourceOwner && Row.Key==Key;});
    auto& Layer=At==INDEX_NONE?Performances.AddDefaulted_GetRef():Performances[At];
    if (Layer.Target.Get()!=Target || Layer.Socket!=Socket || (Layer.GazeWeight>0 && GazeWeight==0))
        InvalidateExpressionFrames(false);
    Layer.Owner=SourceOwner; Layer.Key=Key; Layer.Weights=MoveTemp(Weights);
    Layer.Target=Target; Layer.Socket=Socket; Layer.GazeWeight=GazeWeight;
    ApplyExpressionWeights();
    if (bExpressionRefreshPending)
    {
        ReleaseExpressionPerformance(SourceOwner,Key);
        Error=TEXT("A performance target disappeared during expression publication.");
        return false;
    }
    SetComponentTickEnabled(true);
    return true;
}

void UOGCharacterAppearanceComponent::ReleaseExpressionPerformance(const UObject* SourceOwner,FName Key)
{
    if (!IsInGameThread() || !SourceOwner || Key.IsNone()) return;
    if (Performances.RemoveAll([&](const auto& Row){return Row.Owner.Get()==SourceOwner && Row.Key==Key;})==0) return;
    InvalidateExpressionFrames(false);
    if (!bInstalling && GetMotionController()) ApplyExpressionWeights();
}

bool UOGCharacterAppearanceComponent::CaptureNativeExpressionPose(UOGSharedMotionControllerComponent& Motion,
    USkeletalMeshComponent& Part,FOGSharedPoseFrame& Out,FString& Error)
{
    Out={};
    if (!IsInGameThread() || !IsValid(Motion.GetOwner()) || Part.GetOwner()!=Motion.GetOwner()) return false;
    TInlineComponentArray<UOGCharacterAppearanceComponent*> Bodies;
    Motion.GetOwner()->GetComponents(Bodies);
    UOGCharacterAppearanceComponent* Body=nullptr;
    for (auto* Entry:Bodies) if (IsValid(Entry) && Entry->GetMotionController()==&Motion)
    {
        if (Body) { Error=TEXT("Multiple native appearances claim the same expression controller."); return false; }
        Body=Entry;
    }
    if (!Body || (Body->SemanticWeights.IsEmpty() && Body->Performances.IsEmpty())) return true;
    return Body->CaptureExpressionPart(Motion,Part,Out,Error);
}

bool UOGCharacterAppearanceComponent::CaptureExpressionPart(UOGSharedMotionControllerComponent& Motion,
    USkeletalMeshComponent& Part,FOGSharedPoseFrame& Out,FString& Error)
{
    const int32 I=ActiveParts.IndexOfByPredicate([&](const auto& P){return P.Get()==&Part;});
    if (bInstalling || !ActiveWardrobeContract.Parts.IsValidIndex(I) || !Motion.ReferenceRigs.IsValidIndex(I) ||
        !Part.IsRegistered() || Motion.ReferenceRigs[I].Mesh.Get()!=Part.GetSkeletalMeshAsset() ||
        !ActiveDefinitionLease || !ActiveDefinitionLease->ValidateResidency(Error)) return false;
    const auto& Rig=Motion.ReferenceRigs[I];
    const FName Id=ActiveWardrobeContract.Parts[I].PartId;
    FOGSharedPoseFrame Frame;
    Frame.PartToWorld=Part.GetComponentTransform();
    if (!Frame.PartToWorld.IsValid() || Frame.PartToWorld.GetScale3D().GetMin()<=SMALL_NUMBER) return false;
    // Compose every semantic contribution in declared order. Each local
    // rotation is derived relative to this part's own measured rest pose.
    // The existing anatomical solver applies a joint's one limit after mixing.
    for (const auto& Expression:ActiveWardrobeContract.Expressions)
    {
        if (Expression.Joints.IsEmpty()) continue;
        const float Weight=ExpressionWeight(Expression.Semantic);
        if (Weight<=0) continue;
        for (const auto& Joint:Expression.Joints)
        {
            if (Joint.PartId!=Id) continue;
            const auto* Bone=Rig.Bones.Find(Joint.Limit.Bone);
            if (!Bone || *Bone<=0 || !Rig.ReferencePose.IsValidIndex(*Bone))
            { Error=TEXT("An expression lost a required native bone."); return false; }
            if (Frame.Layers.IsEmpty())
            {
                auto& Layer=Frame.Layers.AddDefaulted_GetRef();
                Layer.Pose=Rig.ReferencePose; Layer.Mask.Init(0.f,Layer.Pose.Num());
                Layer.Blend=EOGSharedPoseBlend::AdditiveToReference; Layer.Weight=1.f;
                Frame.Chains.AddDefaulted();
            }
            auto& Layer=Frame.Layers[0];
            auto& Limit=Frame.Chains[0];
            if (Layer.Mask[*Bone]<=0)
            {
                Limit.Bones.Add(*Bone); Limit.LimitBones.Add(*Bone); Limit.Source.JointLimits.Add(Joint.Limit);
                Layer.Mask[*Bone]=1.f;
            }
            auto& Local=Layer.Pose[*Bone];
            const FQuat Delta=FQuat::Slerp(FQuat::Identity,Joint.LocalDelta.GetRotation(),Weight);
            Local.SetRotation((Delta*Local.GetRotation()).GetNormalized());
            Local.AddToTranslation(Joint.LocalDelta.GetTranslation()*Weight);
            if (!Local.IsValid()) return false;
        }
    }

    const FPerformance* Look=nullptr;
    for (const auto& Row:Performances)
        if (Row.Owner.IsValid() && Row.GazeWeight>0 && (!Look || Row.GazeWeight>Look->GazeWeight) &&
            ObservedFaceTarget(Row.Target.Get(),GetWorld(),Row.Socket)) Look=&Row;
    if (Look)
    {
        // Resolve once on the game thread. Workers only see values. All eyes,
        // masks and head joints use one physical focus, with separate bounds.
        const FVector Aim=Frame.PartToWorld.InverseTransformPosition(Look->Target->GetSocketLocation(Look->Socket));
        if (!Aim.IsFinite()) return false;
        TArray<FOGSharedPoseFrame::FChain> Gaze;
        for (const auto& Joint:ActiveWardrobeContract.GazeJoints)
        {
            if (Joint.PartId!=Id) continue;
            const auto* Bone=Rig.Bones.Find(Joint.Limit.Bone);
            if (!Bone || *Bone<=0 || !Rig.ReferencePose.IsValidIndex(*Bone)) return false;
            auto& Chain=Gaze.AddDefaulted_GetRef();
            Chain.Bones.Add(*Bone); Chain.LimitBones.Add(*Bone); Chain.Source.JointLimits.Add(Joint.Limit);
            Chain.Source.bAimOnly=true; Chain.Source.LocalAimAxis=Joint.LocalAimAxis;
            Chain.Source.Weight=Joint.Weight*Look->GazeWeight;
            Chain.Target=Aim; Chain.bHasPhysicalTarget=true;
        }
        Gaze.Sort([](const auto& A,const auto& B){return A.Bones[0]<B.Bones[0];});
        Frame.Chains.Append(MoveTemp(Gaze));
    }
    if (Frame.Chains.IsEmpty()) return true;
    if (!FacialLifetime) FacialLifetime=MakeShared<FThreadSafeBool,ESPMode::ThreadSafe>(false);
    Frame.Parents=Rig.Parents; Frame.Reference=Rig.ReferencePose;
    Frame.SampleSeconds=Motion.GetSourcePlaybackSeconds(); Frame.Generation=Motion.GetPlaybackGeneration();
    Frame.Cancellation=FacialLifetime;
    Out=MoveTemp(Frame);
    return true;
}
