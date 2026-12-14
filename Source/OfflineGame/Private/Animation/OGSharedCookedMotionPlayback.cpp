#include "Animation/OGSharedMotionControllerComponent.h"
#include "Animation/OGSharedCookedMotionAnimInstance.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimationAsset.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"

bool UOGSharedMotionControllerComponent::StartCookedPart(USkeletalMeshComponent* Part,UAnimSequence* Sequence,float Rate)
{
    if (!IsValid(Part) || !Sequence || !bPlaying || !FMath::IsFinite(Rate) || Rate<=0 ||
        CookedRestores.ContainsByPredicate([&](const auto& R){return R.Part.Get()==Part;})) return false;
    FCookedPartRestore Saved; Saved.Part=Part; Saved.Mesh=Part->GetSkeletalMeshAsset();
    Saved.Generation=PlaybackGeneration; Saved.Mode=static_cast<uint8>(Part->GetAnimationMode());
    Saved.PreviousClass=TStrongObjectPtr<UClass>(Part->GetAnimClass()); Saved.Leader=Part->LeaderPoseComponent.Get();
    if (auto* Previous=Cast<UAnimSingleNodeInstance>(Part->GetAnimInstance()))
    {
        Saved.PreviousAsset=TStrongObjectPtr<UAnimationAsset>(Previous->GetCurrentAsset());
        Saved.Rate=Previous->GetPlayRate(); Saved.Position=Previous->GetCurrentTime();
        Saved.bLoop=Previous->IsLooping(); Saved.bWasPlaying=Previous->IsPlaying();
    }
    const uint64 Expected=PlaybackGeneration; const int32 Index=CookedRestores.Add(MoveTemp(Saved));
    Part->SetLeaderPoseComponent(nullptr);
    if (Expected!=PlaybackGeneration) return false;
    Part->SetAnimInstanceClass(UOGSharedCookedMotionAnimInstance::StaticClass());
    if (Expected!=PlaybackGeneration) return false;
    auto* Instance=Cast<UOGSharedCookedMotionAnimInstance>(Part->GetAnimInstance());
    CookedRestores[Index].Instance=Instance;
    if (!Instance) return false;
    Instance->BindSharedMotion(this,Expected);
    Instance->SetAnimationAsset(Sequence,bLooping,Rate);
    if (Expected!=PlaybackGeneration) return false;
    // Root-driven animation is sampled by the accepted movement clock. Do
    // not let the single-node instance run ahead of collision or consume a
    // second copy of elapsed time while a low-FPS backlog drains.
    Instance->SetPlaying(!bApplyingRootMotion);
    return Part->GetAnimInstance()==Instance && Instance->GetCurrentAsset()==Sequence &&
        Instance->OwnsSharedMotion(this,Expected) && Part->GetSkeletalMeshAsset()==CookedRestores[Index].Mesh.Get();
}
void UOGSharedMotionControllerComponent::AttachCookedFollower(USkeletalMeshComponent* Part,USkeletalMeshComponent* Leader)
{
    if (!Part || !Leader || Part==Leader) return;
    FCookedFollowerRestore Saved; Saved.Part=Part; Saved.Mesh=Part->GetSkeletalMeshAsset();
    Saved.Previous=Part->LeaderPoseComponent.Get(); Saved.Assigned=Leader;
    CookedFollowers.Add(MoveTemp(Saved)); Part->SetLeaderPoseComponent(Leader);
}
void UOGSharedMotionControllerComponent::RestoreCookedPose()
{
    // Drop ownership before native calls so a synchronous new presentation
    // cannot be removed by the old action's cleanup.
    auto Followers=MoveTemp(CookedFollowers); auto Restores=MoveTemp(CookedRestores);
    for (auto& Saved:Followers)
    {
        auto* Part=Saved.Part.Get();
        if (Part && Part->GetSkeletalMeshAsset()==Saved.Mesh.Get() && Part->LeaderPoseComponent.Get()==Saved.Assigned.Get())
            Part->SetLeaderPoseComponent(Saved.Previous.Get());
    }
    for (auto& Saved:Restores)
    {
        auto* Part=Saved.Part.Get(); auto* Instance=Saved.Instance.Get();
        if (!Part || (Instance ? Part->GetAnimInstance()!=Instance || !Instance->OwnsSharedMotion(this,Saved.Generation)
            : Part->GetAnimInstance()!=nullptr || Part->GetAnimClass()!=UOGSharedCookedMotionAnimInstance::StaticClass())) continue;
        const bool RestoreLeader=Part->LeaderPoseComponent.Get()==nullptr;
        if (Instance)
        {
            Instance->BindSharedMotion(nullptr,0); Instance->SetPlaying(false);
            Instance->SetAnimationAsset(nullptr,false,1.f);
        }
        if (Part->GetSkeletalMeshAsset()!=Saved.Mesh.Get())
        {
            // A newer real body owns its rig. Never reinstate old-skeleton
            // animation, outfit state or attachment on that replacement.
            Part->SetAnimationMode(EAnimationMode::AnimationSingleNode); Part->Stop(); continue;
        }
        if (static_cast<EAnimationMode::Type>(Saved.Mode)==EAnimationMode::AnimationSingleNode)
            Part->SetAnimationMode(EAnimationMode::AnimationSingleNode);
        else
        {
            Part->SetAnimInstanceClass(Saved.PreviousClass.Get());
            Part->SetAnimationMode(static_cast<EAnimationMode::Type>(Saved.Mode));
        }
        if (auto* Previous=Cast<UAnimSingleNodeInstance>(Part->GetAnimInstance()))
        {
            Previous->SetAnimationAsset(Saved.PreviousAsset.Get(),Saved.bLoop,Saved.Rate);
            Previous->SetPosition(Saved.Position,false); Previous->SetPlaying(Saved.bWasPlaying);
        }
        if (RestoreLeader && Part->LeaderPoseComponent.Get()==nullptr) Part->SetLeaderPoseComponent(Saved.Leader.Get());
    }
}
