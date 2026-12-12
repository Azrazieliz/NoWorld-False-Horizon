#include "Animation/OGSharedCookedMotionAnimInstance.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Animation/AnimSingleNodeInstanceProxy.h"
#include "Animation/AnimNodeBase.h"
#include "Components/SkeletalMeshComponent.h"

namespace
{
class FOGCookedMotionProxy final : public FAnimSingleNodeInstanceProxy
{
public:
    explicit FOGCookedMotionProxy(UAnimInstance* Instance):FAnimSingleNodeInstanceProxy(Instance) {}
    virtual void PreUpdate(UAnimInstance* Instance,float Delta) override
    {
        FAnimSingleNodeInstanceProxy::PreUpdate(Instance,Delta);
        Frame={}; Error.Reset();
        auto* Motion=Cast<UOGSharedCookedMotionAnimInstance>(Instance);
        if (Motion && !Motion->CaptureAdaptation(Frame,Error)) Frame={};
    }
    virtual bool Evaluate(FPoseContext& Output) override
    {
        const bool Evaluated=FAnimSingleNodeInstanceProxy::Evaluate(Output);
        if (!Evaluated || !Frame.IsAvailable()) { Secondary={}; return Evaluated; }
        auto Pose=Frame.Reference; TArray<bool> Present; Present.Init(false,Pose.Num());
        const FBoneContainer& Required=Output.Pose.GetBoneContainer();
        for (FCompactPoseBoneIndex Bone:Output.Pose.ForEachBoneIndex())
        {
            const int32 Index=Required.MakeMeshPoseIndex(Bone).GetInt();
            if (!Pose.IsValidIndex(Index)) { Error=TEXT("The evaluated cooked source no longer matches its captured native rig."); return true; }
            Pose[Index]=Output.Pose[Bone]; Present[Index]=true;
        }
        for (const auto& Chain:Frame.Chains) for (int32 Bone:Chain.Bones)
            if (!Present.IsValidIndex(Bone) || !Present[Bone])
            {
                Secondary={};
                Error=TEXT("The current native LOD omits an authored physical chain; the original sequence pose is retained.");
                return true;
            }
        if (!FOGSharedPoseMath::ApplyFrame(Frame,Pose,Error,&Secondary) || !Frame.IsAvailable()) return true;
        for (FCompactPoseBoneIndex Bone:Output.Pose.ForEachBoneIndex())
            Output.Pose[Bone]=Pose[Required.MakeMeshPoseIndex(Bone).GetInt()];
        // The base evaluator's curves and custom attributes are deliberately
        // untouched. Physical contacts and canonical action results belong to
        // the existing source clock and native gameplay executors.
        return true;
    }
    FString Error;
private:
    FOGSharedPoseFrame Frame;
    FOGSharedSecondaryState Secondary;
};
}

UOGSharedCookedMotionAnimInstance::UOGSharedCookedMotionAnimInstance(const FObjectInitializer& Initializer):Super(Initializer)
{
    // The existing controller alone applies permitted source root deltas via
    // actual Character movement sweeps. A custom native instance must not let
    // Character movement consume the same root delta a second time.
    SetRootMotionMode(ERootMotionMode::IgnoreRootMotion);
}
void UOGSharedCookedMotionAnimInstance::BindSharedMotion(UOGSharedMotionControllerComponent* Motion,uint64 Generation)
{
    check(IsInGameThread()); Controller=Motion; SourceGeneration=Generation;
}
bool UOGSharedCookedMotionAnimInstance::OwnsSharedMotion(const UOGSharedMotionControllerComponent* Motion,uint64 Generation) const
{ return Controller.Get()==Motion && SourceGeneration==Generation; }
bool UOGSharedCookedMotionAnimInstance::CaptureAdaptation(FOGSharedPoseFrame& Out,FString& Error)
{
    Out={}; auto* Motion=Controller.Get(); auto* Part=GetSkelMeshComponent();
    if (!Motion || !Part || !Motion->IsPlayingAction() || Motion->GetPlaybackGeneration()!=SourceGeneration ||
        Part->GetAnimInstance()!=this) return true;
    // Engine access waits for an earlier evaluation if necessary. Only this
    // game-thread snapshot and genuine native queries enter the worker frame.
    return UOGSharedPoseAdaptationReceiver::CaptureNativeFrame(*Motion,*Part,Part->GetBoneSpaceTransforms(),Out,Error);
}
void UOGSharedCookedMotionAnimInstance::NativePostEvaluateAnimation()
{
    AdaptationStatus=GetProxyOnGameThread<FOGCookedMotionProxy>().Error;
    Super::NativePostEvaluateAnimation();
}
FAnimInstanceProxy* UOGSharedCookedMotionAnimInstance::CreateAnimInstanceProxy() { return new FOGCookedMotionProxy(this); }
void UOGSharedCookedMotionAnimInstance::DestroyAnimInstanceProxy(FAnimInstanceProxy* Proxy) { delete Proxy; }
