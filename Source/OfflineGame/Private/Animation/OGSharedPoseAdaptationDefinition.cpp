#include "Animation/OGSharedPoseAdaptation.h"

namespace
{
bool Names(const TArray<FName>& Values,bool AllowEmpty)
{
    TSet<FName> Seen;
    for (const auto Name:Values) { if (Name.IsNone() || Seen.Contains(Name)) return false; Seen.Add(Name); }
    return AllowEmpty || !Values.IsEmpty();
}
bool Unit(float Value) { return FMath::IsFinite(Value) && Value>=0 && Value<=1; }
bool Nonnegative(float Value) { return FMath::IsFinite(Value) && Value>=0; }
}
bool UOGSharedPoseAdaptationDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error) || System!=TEXT("pose_adaptation") ||
        OriginalSourceReference.TrimStartAndEnd().IsEmpty() || !Names(CompatibleRigProfiles,false) ||
        (Layers.IsEmpty() && Chains.IsEmpty()))
    { Error=TEXT("Pose adaptation requires its original source, actual compatible rigs and operational layers or physical chains."); return false; }
    TSet<FName> Keys;
    for (const auto& Layer:Layers)
    {
        if (Layer.Key.IsNone() || Keys.Contains(Layer.Key) || Layer.SourceClip.IsNone() ||
            !Names(Layer.PrimaryActions,false) || !Names(Layer.RequiredCapabilities,true) || Layer.Mask.IsEmpty() ||
            !Nonnegative(Layer.SourceOffsetSeconds) || !FMath::IsFinite(Layer.Rate) || Layer.Rate<=0 ||
            !Unit(Layer.Weight) || !Nonnegative(Layer.BlendInSeconds) || !Nonnegative(Layer.BlendOutSeconds) ||
            (Layer.Blend!=EOGSharedPoseBlend::Override && Layer.Blend!=EOGSharedPoseBlend::AdditiveToReference) ||
            (Layer.Time!=EOGSharedPoseTime::SourcePhase && Layer.Time!=EOGSharedPoseTime::SourceSeconds))
        { Error=TEXT("Pose layers require exact source clips, explicit applicability, blend/time semantics and finite masks."); return false; }
        Keys.Add(Layer.Key); TSet<FName> Bones;
        for (const auto& Mask:Layer.Mask)
        {
            if (Mask.Bone.IsNone() || Bones.Contains(Mask.Bone) || !Unit(Mask.Weight))
            { Error=TEXT("Each pose layer mask requires distinct source bones and bounded authored weights."); return false; }
            Bones.Add(Mask.Bone);
        }
    }
    for (const auto& Chain:Chains)
    {
        if (Chain.Key.IsNone() || Keys.Contains(Chain.Key) || !Names(Chain.Bones,false) || (Chain.bAimOnly?Chain.Bones.Num()!=1:Chain.Bones.Num()<2) ||
            !Names(Chain.PrimaryActions,false) || !Names(Chain.RequiredCapabilities,true) ||
            !FMath::IsFinite(Chain.MaximumAdjustmentCentimeters) || !FMath::IsFinite(Chain.ToleranceCentimeters) ||
            (!Chain.bAimOnly && (Chain.MaximumAdjustmentCentimeters<=0 || Chain.MaximumIterations<=0 || Chain.ToleranceCentimeters<=0)) ||
            !Unit(Chain.Weight) || Chain.TraceDirection.ContainsNaN() || Chain.TipNormalAxis.ContainsNaN())
        { Error=TEXT("Physical pose chains require explicit anatomy, applicability, reach adjustment and bounded solver work."); return false; }
        Keys.Add(Chain.Key);
        if (Chain.bAimOnly && (Chain.Target==EOGSharedPoseTarget::GroundContact || Chain.Target==EOGSharedPoseTarget::SecondaryMotion ||
            Chain.bAlignTipToContactNormal || Chain.LocalAimAxis.ContainsNaN() || !Chain.LocalAimAxis.IsNormalized() ||
            Chain.JointLimits.Num()!=1))
        { Error=TEXT("Gaze requires one constrained joint, a native local axis and a physical target."); return false; }
        if (!Nonnegative(Chain.SecondaryCollisionRadiusCentimeters) || Chain.SecondaryMaximumLOD<INDEX_NONE ||
            (Chain.SecondaryCollisionRadiusCentimeters>0 && Chain.TraceChannel.GetValue()>=ECC_MAX) ||
            (Chain.Target!=EOGSharedPoseTarget::SecondaryMotion &&
                (Chain.SecondaryCollisionRadiusCentimeters>0 || Chain.bSecondaryCollideWithOwner || Chain.SecondaryMaximumLOD!=INDEX_NONE)) ||
            (Chain.bSecondaryCollideWithOwner && Chain.SecondaryCollisionRadiusCentimeters<=0))
        { Error=TEXT("Secondary collision and fidelity require an authored secondary chain and valid native query settings."); return false; }
        if (Chain.Target!=EOGSharedPoseTarget::SceneParticipant && !Chain.TargetSceneRole.IsNone())
        { Error=TEXT("Only coordinated targets may name a scene role."); return false; }
        if (Chain.Target==EOGSharedPoseTarget::GroundContact)
        {
            if (!Chain.TraceDirection.IsNormalized() || !Nonnegative(Chain.TraceStartOffsetCentimeters) ||
                !FMath::IsFinite(Chain.TraceDistanceCentimeters) || Chain.TraceDistanceCentimeters<=0 ||
                !Nonnegative(Chain.TraceRadiusCentimeters) || !Nonnegative(Chain.ContactOffsetCentimeters) ||
                Chain.TraceChannel.GetValue()>=ECC_MAX || !Chain.TargetComponentTag.IsNone() || !Chain.TargetSocket.IsNone())
            { Error=TEXT("Ground adaptation requires an actual finite native trace with explicit collision semantics."); return false; }
        }
        else if (Chain.Target==EOGSharedPoseTarget::TaggedComponent)
        {
            if (Chain.TargetComponentTag.IsNone()) { Error=TEXT("Object pose adaptation requires an explicit actual component tag."); return false; }
        }
        else if (Chain.Target==EOGSharedPoseTarget::SceneParticipant)
        {
            if (Chain.TargetSceneRole.IsNone() || Chain.TargetComponentTag.IsNone() || Chain.TargetSocket.IsNone())
            { Error=TEXT("Coordinated pose requires an exact role, tagged native part and socket."); return false; }
        }
        else if (Chain.Target==EOGSharedPoseTarget::SecondaryMotion)
        {
            if (!Nonnegative(Chain.SecondaryFrequencyHz) || Chain.SecondaryFrequencyHz<=0 ||
                !FMath::IsFinite(Chain.SecondaryGravityScale) || !Nonnegative(Chain.SecondaryResetDistanceCentimeters) ||
                Chain.SecondaryResetDistanceCentimeters<=0 || !Nonnegative(Chain.SecondaryResetIntervalSeconds) ||
                Chain.SecondaryResetIntervalSeconds<=0 || Chain.bAlignTipToContactNormal || !Chain.ContactWindows.IsEmpty() ||
                !Chain.TargetComponentTag.IsNone() || !Chain.TargetSocket.IsNone())
            { Error=TEXT("Secondary chains require positive frequency, discontinuity bounds and genuine free tips."); return false; }
        }
        else if (Chain.Target!=EOGSharedPoseTarget::PhysicalAnchor)
        { Error=TEXT("Unsupported physical pose target source."); return false; }
        if (Chain.bAlignTipToContactNormal && !Chain.TipNormalAxis.IsNormalized())
        { Error=TEXT("Contact orientation requires an explicit normalized effector axis."); return false; }
        for (int32 I=0;I<Chain.ContactWindows.Num();++I)
        {
            const auto& W=Chain.ContactWindows[I];
            if (W.SourceClip.IsNone() || !Unit(W.StartPhase) || !Unit(W.EndPhase) || W.EndPhase<=W.StartPhase ||
                !Unit(W.AttackPhase) || !Unit(W.ReleasePhase) || W.AttackPhase+W.ReleasePhase>W.EndPhase-W.StartPhase ||
                (W.bPlantOnSupport && Chain.Target!=EOGSharedPoseTarget::GroundContact))
            { Error=TEXT("Pose contact windows need a source, ordered phases and valid support and fade semantics."); return false; }
            for (int32 J=0;J<I;++J)
            {
                const auto& Earlier=Chain.ContactWindows[J];
                if (Earlier.SourceClip==W.SourceClip && Earlier.StartPhase<W.EndPhase && W.StartPhase<Earlier.EndPhase)
                { Error=TEXT("A physical chain cannot have overlapping windows on the same source."); return false; }
            }
        }
        TSet<FName> Limited;
        for (const auto& Limit:Chain.JointLimits)
        {
            if (Limit.Bone.IsNone() || Limited.Contains(Limit.Bone) || !Chain.Bones.Contains(Limit.Bone) ||
                Limit.TwistAxis.ContainsNaN() || !Limit.TwistAxis.IsNormalized() ||
                !FMath::IsFinite(Limit.MaximumSwingDegrees) || Limit.MaximumSwingDegrees<0 || Limit.MaximumSwingDegrees>180 ||
                !FMath::IsFinite(Limit.MinimumTwistDegrees) || !FMath::IsFinite(Limit.MaximumTwistDegrees) ||
                Limit.MinimumTwistDegrees<-180 || Limit.MaximumTwistDegrees>180 || Limit.MinimumTwistDegrees>Limit.MaximumTwistDegrees)
            { Error=TEXT("Joint limits require actual chain bones, a normalized reference axis and ordered authored angular ranges."); return false; }
            Limited.Add(Limit.Bone);
        }
    }
    return true;
}
