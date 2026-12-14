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
    TMap<FName,TSet<FName>> BalancedActions;
    for (const auto& Group:BalanceGroups)
    {
        if (Group.Key.IsNone() || Keys.Contains(Group.Key) || Group.ComponentTag.IsNone() || Group.Driver.IsNone() ||
            !Names(Group.PrimaryActions,false) || !Names(Group.RequiredCapabilities,true) ||
            !Names(Group.SupportChains,false) || Group.MinimumSupports<1 || Group.MinimumSupports>Group.SupportChains.Num() ||
            Group.MassBodies.IsEmpty() || !Unit(Group.MinimumSupportUpDot) || Group.MinimumSupportUpDot<=0 ||
            !Nonnegative(Group.MaximumPlanarCentimeters) || !Nonnegative(Group.MaximumVerticalCentimeters) ||
            (Group.MaximumPlanarCentimeters==0 && Group.MaximumVerticalCentimeters==0) ||
            !Nonnegative(Group.MaximumCentimetersPerSecond) || Group.MaximumCentimetersPerSecond<=0 ||
            !Nonnegative(Group.MaximumProbeDriftCentimeters) || Group.ClearanceChannel.GetValue()>=ECC_MAX ||
            Group.MaximumLOD<INDEX_NONE)
        { Error=TEXT("Balance needs real supporting chains, mass sources, explicit body, bounded adjustment and clearance."); return false; }
        Keys.Add(Group.Key);
        auto& Assigned=BalancedActions.FindOrAdd(Group.ComponentTag);
        for (const auto Action:Group.PrimaryActions)
        {
            if (Assigned.Contains(Action))
            { Error=TEXT("A physical body must have only one balance owner for an action."); return false; }
            Assigned.Add(Action);
        }
        TSet<FName> Bodies;
        for (const auto& Body:Group.MassBodies)
        {
            if (Body.Bone.IsNone() || Bodies.Contains(Body.Bone) || !Nonnegative(Body.ClearanceRadiusCentimeters) ||
                Body.ClearanceRadiusCentimeters<=0 || !FMath::IsFinite(Body.ClearanceRadiusCentimeters+Group.MaximumProbeDriftCentimeters))
            { Error=TEXT("Each unique mass source must declare a finite volume for measuring clearance."); return false; }
            Bodies.Add(Body.Bone);
        }
        for (const auto Key:Group.SupportChains)
        {
            const auto* Support=Chains.FindByPredicate([&](const auto& Chain){return Chain.Key==Key;});
            if (!Support || Support->Target!=EOGSharedPoseTarget::GroundContact || Support->Weight<=0 ||
                (!Support->ComponentTag.IsNone() && Support->ComponentTag!=Group.ComponentTag) ||
                !Support->ContactWindows.ContainsByPredicate([](const auto& W){return W.bPlantOnSupport;}) ||
                Group.PrimaryActions.ContainsByPredicate([&](const auto Action){return !Support->PrimaryActions.Contains(Action);}))
            { Error=TEXT("A balance support must select a measured planting window on an applicable ground chain."); return false; }
        }
    }
    return true;
}
