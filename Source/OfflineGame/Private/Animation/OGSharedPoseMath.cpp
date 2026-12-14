#include "Animation/OGSharedPoseAdaptation.h"

namespace
{
bool ValidTransform(const FTransform& Transform)
{ return Transform.IsValid() && Transform.GetScale3D().GetMin()>SMALL_NUMBER; }
bool LimitedChain(const TArray<int32>& Parents,const TArray<int32>& Chain,const FVector& Target,
    const TOptional<FVector>& ContactNormal,const FOGSharedPoseChain& Source,const TArray<FTransform>* Reference,
    const TArray<int32>* LimitBones,TArray<FTransform>& InOut,FString& Error)
{
    if (!Reference || Reference->Num()!=InOut.Num() || !LimitBones || LimitBones->Num()!=Source.JointLimits.Num())
    { Error=TEXT("Anatomical constraints require the actual rest pose and exact source-to-native joint correspondence."); return false; }
    TMap<int32,int32> Limits;
    for (int32 I=0;I<LimitBones->Num();++I)
    {
        const int32 Bone=(*LimitBones)[I];
        if (!Chain.Contains(Bone) || Limits.Contains(Bone) || !Reference->IsValidIndex(Bone) || !ValidTransform((*Reference)[Bone]))
        { Error=TEXT("A source joint limit does not belong to this actual physical chain."); return false; }
        Limits.Add(Bone,I);
    }
    auto Candidate=InOut;
    const auto Constrain=[&](int32 Bone,FQuat& Rotation)
    {
        const int32* Index=Limits.Find(Bone);
        return !Index || FOGSharedPoseMath::ConstrainRotation((*Reference)[Bone].GetRotation(),Source.JointLimits[*Index],Rotation,Error);
    };
    for (int32 Bone:*LimitBones)
    {
        FQuat Rotation=Candidate[Bone].GetRotation(); if (!Constrain(Bone,Rotation)) return false;
        Candidate[Bone].SetRotation(Rotation);
    }
    TArray<FTransform> Components;
    if (!FOGSharedPoseMath::ComponentPose(Parents,Candidate,Components,Error)) return false;
    // Constrained CCD changes rotations only. Actual segment translations and
    // scales remain intact; limited joints cannot be bypassed by stretching.
    for (int32 Iteration=0;Iteration<Source.MaximumIterations;++Iteration)
    {
        if (FVector::DistSquared(Components[Chain.Last()].GetTranslation(),Target)<=FMath::Square(static_cast<double>(Source.ToleranceCentimeters))) break;
        for (int32 I=Chain.Num()-2;I>=0;--I)
        {
            const int32 Bone=Chain[I],Parent=Parents[Bone];
            const FVector Pivot=Components[Bone].GetTranslation();
            const FVector Before=(Components[Chain.Last()].GetTranslation()-Pivot).GetSafeNormal();
            const FVector After=(Target-Pivot).GetSafeNormal();
            if (Before.IsNearlyZero() || After.IsNearlyZero()) continue;
            const FQuat WorldRotation=FQuat::FindBetweenNormals(Before,After)*Components[Bone].GetRotation();
            FQuat Local=Parent==INDEX_NONE?WorldRotation:Components[Parent].GetRotation().Inverse()*WorldRotation;
            Local.Normalize(); if (!Constrain(Bone,Local)) return false;
            Candidate[Bone].SetRotation(Local);
            if (!FOGSharedPoseMath::ComponentPose(Parents,Candidate,Components,Error)) return false;
        }
    }
    if (Source.bAlignTipToContactNormal && ContactNormal.IsSet())
    {
        const int32 Bone=Chain.Last(),Parent=Parents[Bone];
        const FQuat Current=Components[Bone].GetRotation();
        const FQuat Rotation=FQuat::FindBetweenNormals(Current.RotateVector(Source.TipNormalAxis).GetSafeNormal(),ContactNormal.GetValue())*Current;
        FQuat Local=Parent==INDEX_NONE?Rotation:Components[Parent].GetRotation().Inverse()*Rotation;
        Local.Normalize(); if (!Constrain(Bone,Local)) return false;
        Candidate[Bone].SetRotation(Local);
    }
    for (int32 Bone:Chain)
    {
        FQuat Rotation=FQuat::Slerp(InOut[Bone].GetRotation(),Candidate[Bone].GetRotation(),Source.Weight).GetNormalized();
        // The authored range remains a hard physical boundary after weighting.
        if (!Constrain(Bone,Rotation)) return false;
        Candidate[Bone].SetRotation(Rotation);
        if (!ValidTransform(Candidate[Bone])) { Error=TEXT("The constrained joint cannot be represented in the native rig."); return false; }
    }
    InOut=MoveTemp(Candidate); return true;
}
}
bool FOGSharedPoseMath::ComponentPose(const TArray<int32>& Parents,const TArray<FTransform>& Local,
    TArray<FTransform>& Out,FString& Error)
{
    Out.Reset();
    if (Parents.Num()!=Local.Num() || Local.IsEmpty())
    { Error=TEXT("Pose composition requires the actual complete rig hierarchy."); return false; }
    Out.Reserve(Local.Num());
    for (int32 I=0;I<Local.Num();++I)
    {
        const int32 Parent=Parents[I];
        if (!ValidTransform(Local[I]) || (Parent!=INDEX_NONE && (Parent<0 || Parent>=I)))
        { Error=TEXT("Pose composition has a nonfinite transform, degenerate scale or non-parent-first hierarchy."); Out.Reset(); return false; }
        const FTransform Component=Parent==INDEX_NONE?Local[I]:Local[I]*Out[Parent];
        if (!ValidTransform(Component)) { Error=TEXT("Rig-space composition is not representable."); Out.Reset(); return false; }
        Out.Add(Component);
    }
    return true;
}
bool FOGSharedPoseMath::Blend(const TArray<FTransform>& Reference,const TArray<FTransform>& Layer,
    const TArray<float>& Mask,EOGSharedPoseBlend Mode,float Weight,TArray<FTransform>& InOut,FString& Error)
{
    if (Reference.Num()!=InOut.Num() || Layer.Num()!=InOut.Num() || Mask.Num()!=InOut.Num() ||
        !FMath::IsFinite(Weight) || Weight<0 || Weight>1 ||
        (Mode!=EOGSharedPoseBlend::Override && Mode!=EOGSharedPoseBlend::AdditiveToReference))
    { Error=TEXT("A source pose layer needs its exact rig, mask, blend semantics and finite weight."); return false; }
    auto Candidate=InOut;
    for (int32 I=0;I<InOut.Num();++I)
    {
        if (!FMath::IsFinite(Mask[I]) || Mask[I]<0 || Mask[I]>1 || !ValidTransform(Reference[I]) ||
            !ValidTransform(Layer[I]) || !ValidTransform(InOut[I]))
        { Error=TEXT("Pose layering received an invalid original, target or authored mask."); return false; }
        const float Alpha=Mask[I]*Weight; if (Alpha<=0) continue;
        if (Mode==EOGSharedPoseBlend::Override) Candidate[I].Blend(InOut[I],Layer[I],Alpha);
        else
        {
            const FQuat Delta=(Layer[I].GetRotation()*Reference[I].GetRotation().Inverse()).GetNormalized();
            Candidate[I].SetRotation((FQuat::Slerp(FQuat::Identity,Delta,Alpha)*InOut[I].GetRotation()).GetNormalized());
            Candidate[I].SetTranslation(InOut[I].GetTranslation()+(Layer[I].GetTranslation()-Reference[I].GetTranslation())*Alpha);
            const FVector Ratio=Layer[I].GetScale3D()/Reference[I].GetScale3D();
            Candidate[I].SetScale3D(InOut[I].GetScale3D()*FMath::Lerp(FVector::OneVector,Ratio,Alpha));
        }
        Candidate[I].NormalizeRotation();
        if (!ValidTransform(Candidate[I])) { Error=TEXT("Layered pose is not representable in the actual native rig."); return false; }
    }
    InOut=MoveTemp(Candidate); return true;
}
bool FOGSharedPoseMath::SolveChain(const TArray<int32>& Parents,const TArray<int32>& Chain,const FVector& InTarget,
    const TOptional<FVector>& ContactNormal,const FOGSharedPoseChain& Source,TArray<FTransform>& InOut,FString& Error,
    const TArray<FTransform>* Reference,const TArray<int32>* LimitBones)
{
    if (Chain.Num()<2 || InTarget.ContainsNaN() || Source.MaximumIterations<=0 ||
        !FMath::IsFinite(Source.ToleranceCentimeters) || Source.ToleranceCentimeters<=0 ||
        !FMath::IsFinite(Source.Weight) || Source.Weight<0 || Source.Weight>1 ||
        !FMath::IsFinite(Source.MaximumAdjustmentCentimeters) || Source.MaximumAdjustmentCentimeters<0 ||
        (Source.bAlignTipToContactNormal && (Source.TipNormalAxis.ContainsNaN() || !Source.TipNormalAxis.IsNormalized())) ||
        (ContactNormal.IsSet() && (ContactNormal.GetValue().ContainsNaN() || !ContactNormal.GetValue().IsNormalized())))
    { Error=TEXT("Pose adaptation requires its authored finite solver terms and real physical target."); return false; }
    TArray<FTransform> Components;
    if (!ComponentPose(Parents,InOut,Components,Error)) return false;
    TSet<int32> Seen; TArray<FVector> Positions; TArray<double> Lengths; double Total=0;
    for (int32 I=0;I<Chain.Num();++I)
    {
        const int32 Bone=Chain[I];
        if (!Components.IsValidIndex(Bone) || Seen.Contains(Bone) || (I>0 && Parents[Bone]!=Chain[I-1]))
        { Error=TEXT("Inverse kinematics requires the source's contiguous actual bone chain."); return false; }
        Seen.Add(Bone); Positions.Add(Components[Bone].GetTranslation());
        if (I>0)
        {
            const double Length=FVector::Distance(Positions[I-1],Positions[I]);
            if (!FMath::IsFinite(Length) || Length<=SMALL_NUMBER)
            { Error=TEXT("An actual pose chain contains a degenerate physical segment."); return false; }
            Lengths.Add(Length); Total+=Length;
        }
    }
    if (Source.Weight<=0) return true;
    const FVector Target=Source.MaximumAdjustmentCentimeters>0
        ?Positions.Last()+(InTarget-Positions.Last()).GetClampedToMaxSize(Source.MaximumAdjustmentCentimeters):InTarget;
    if (!Source.JointLimits.IsEmpty()) return LimitedChain(Parents,Chain,Target,ContactNormal,Source,Reference,LimitBones,InOut,Error);
    const FVector Root=Positions[0]; const double Distance=FVector::Distance(Root,Target);
    if (!FMath::IsFinite(Distance)) { Error=TEXT("The authored effector target is outside the native spatial representation."); return false; }
    if (Distance>=Total)
    {
        const FVector Direction=(Target-Root).GetSafeNormal();
        for (int32 I=1;I<Positions.Num();++I) Positions[I]=Positions[I-1]+Direction*Lengths[I-1];
    }
    else
    {
        for (int32 Iteration=0;Iteration<Source.MaximumIterations;++Iteration)
        {
            if (FVector::DistSquared(Positions.Last(),Target)<=FMath::Square(static_cast<double>(Source.ToleranceCentimeters))) break;
            Positions.Last()=Target;
            for (int32 I=Positions.Num()-2;I>=0;--I)
            {
                FVector Direction=(Positions[I]-Positions[I+1]).GetSafeNormal();
                if (Direction.IsNearlyZero()) Direction=(Components[Chain[I]].GetTranslation()-Components[Chain[I+1]].GetTranslation()).GetSafeNormal();
                Positions[I]=Positions[I+1]+Direction*Lengths[I];
            }
            Positions[0]=Root;
            for (int32 I=1;I<Positions.Num();++I)
            {
                FVector Direction=(Positions[I]-Positions[I-1]).GetSafeNormal();
                if (Direction.IsNearlyZero()) Direction=(Components[Chain[I]].GetTranslation()-Components[Chain[I-1]].GetTranslation()).GetSafeNormal();
                Positions[I]=Positions[I-1]+Direction*Lengths[I-1];
            }
        }
    }
    auto Solved=Components;
    for (int32 I=0;I<Chain.Num();++I)
    {
        const int32 Bone=Chain[I]; FQuat Rotation=Components[Bone].GetRotation();
        if (I+1<Chain.Num())
        {
            const FVector Before=(Components[Chain[I+1]].GetTranslation()-Components[Bone].GetTranslation()).GetSafeNormal();
            const FVector After=(Positions[I+1]-Positions[I]).GetSafeNormal();
            if (!Before.IsNearlyZero() && !After.IsNearlyZero()) Rotation=FQuat::FindBetweenNormals(Before,After)*Rotation;
        }
        else if (Source.bAlignTipToContactNormal && ContactNormal.IsSet())
        {
            const FVector Before=Rotation.RotateVector(Source.TipNormalAxis).GetSafeNormal();
            Rotation=FQuat::FindBetweenNormals(Before,ContactNormal.GetValue())*Rotation;
        }
        Solved[Bone]=FTransform(Rotation.GetNormalized(),Positions[I],Components[Bone].GetScale3D());
    }
    auto Candidate=InOut;
    for (const int32 Bone:Chain)
    {
        const int32 Parent=Parents[Bone];
        const FTransform Local=Parent==INDEX_NONE?Solved[Bone]:Solved[Bone].GetRelativeTransform(Solved[Parent]);
        Candidate[Bone].Blend(InOut[Bone],Local,Source.Weight); Candidate[Bone].NormalizeRotation();
        if (!ValidTransform(Candidate[Bone])) { Error=TEXT("Adapted pose cannot be represented without invalidating the native skeleton."); return false; }
    }
    // The final effector can remain short of the target at an authored work
    // budget or physical reach limit. This is presentation, never a contact receipt.
    InOut=MoveTemp(Candidate); return true;
}

bool FOGSharedPoseMath::ConstrainRotation(const FQuat& Reference,const FOGSharedPoseJointLimit& Limit,FQuat& InOut,FString& Error)
{
    if (Reference.ContainsNaN() || !Reference.IsNormalized() || InOut.ContainsNaN() || !InOut.IsNormalized() ||
        Limit.TwistAxis.ContainsNaN() || !Limit.TwistAxis.IsNormalized() ||
        !FMath::IsFinite(Limit.MaximumSwingDegrees) || Limit.MaximumSwingDegrees<0 || Limit.MaximumSwingDegrees>180 ||
        !FMath::IsFinite(Limit.MinimumTwistDegrees) || !FMath::IsFinite(Limit.MaximumTwistDegrees) ||
        Limit.MinimumTwistDegrees<-180 || Limit.MaximumTwistDegrees>180 || Limit.MinimumTwistDegrees>Limit.MaximumTwistDegrees)
    { Error=TEXT("Joint projection needs a finite actual reference orientation, axis and authored angular interval."); return false; }
    FQuat Delta=(Reference.Inverse()*InOut).GetNormalized();
    if (Delta.W<0) Delta=FQuat(-Delta.X,-Delta.Y,-Delta.Z,-Delta.W);
    const double Projection=FVector::DotProduct(FVector(Delta.X,Delta.Y,Delta.Z),Limit.TwistAxis);
    FQuat Twist(Limit.TwistAxis.X*Projection,Limit.TwistAxis.Y*Projection,Limit.TwistAxis.Z*Projection,Delta.W);
    if (Twist.SizeSquared()<=SMALL_NUMBER) Twist=FQuat::Identity; else Twist.Normalize();
    FQuat Swing=(Delta*Twist.Inverse()).GetNormalized();
    if (Swing.W<0) Swing=FQuat(-Swing.X,-Swing.Y,-Swing.Z,-Swing.W);
    const double SwingAngle=2.0*FMath::Atan2(FVector(Swing.X,Swing.Y,Swing.Z).Size(),Swing.W);
    const double SwingLimit=FMath::DegreesToRadians(static_cast<double>(Limit.MaximumSwingDegrees));
    if (SwingAngle>SwingLimit && SwingAngle>0) Swing=FQuat::Slerp(FQuat::Identity,Swing,SwingLimit/SwingAngle).GetNormalized();
    const double TwistAngle=FMath::UnwindRadians(2.0*FMath::Atan2(
        FVector::DotProduct(FVector(Twist.X,Twist.Y,Twist.Z),Limit.TwistAxis),Twist.W));
    const double Bounded=FMath::Clamp(TwistAngle,FMath::DegreesToRadians(static_cast<double>(Limit.MinimumTwistDegrees)),
        FMath::DegreesToRadians(static_cast<double>(Limit.MaximumTwistDegrees)));
    InOut=(Reference*Swing*FQuat(Limit.TwistAxis,Bounded)).GetNormalized(); return !InOut.ContainsNaN();
}

bool FOGSharedPoseMath::AdvanceSecondaryTip(const FOGSharedPoseFrame& Frame,const FOGSharedPoseChain& Source,const FVector& Effector,
    const FOGSharedSecondaryState& Previous,FOGSharedSecondaryState& Next,FVector& Target,FString& Error)
{
    if ( !Effector.IsFinite() || !FMath::IsFinite(Frame.GravityZ) || !FMath::IsFinite(Frame.SampleSeconds))
    { Error=TEXT("Secondary motion requires a finite native pose, acceleration, time and evaluator state."); return false; }
    auto& Tip=Next.Tips.Add(Source.Key);
    Tip.Position=Tip.Driver=Effector;
    const auto* Old=Previous.Tips.Find(Source.Key);
    const double Dt=Frame.SampleSeconds-Previous.SampleSeconds;
    if (Old && Previous.Generation==Frame.Generation && Previous.Binding.Pin()==Frame.Cancellation &&
        Dt>=0 && Dt<=Source.SecondaryResetIntervalSeconds &&
        FVector::Dist(Effector,Old->Driver)<=Source.SecondaryResetDistanceCentimeters)
    {
        Tip.Position=Old->Position; Tip.Velocity=Old->Velocity;
        if (Dt>0)
        {
            // Exact critically damped solution for a linearly moving driver.
            // p'' + 2 w p' + w² (p - driver) = gravity, in world centimeters.
            const double W=2.*UE_DOUBLE_PI*Source.SecondaryFrequencyHz;
            const FVector Travel=(Effector-Old->Driver)/Dt;
            const FVector Offset=FVector(0,0,Frame.GravityZ*Source.SecondaryGravityScale)/(W*W)-Travel*(2./W);
            const FVector X=Old->Position-Old->Driver-Offset;
            const FVector V=Old->Velocity-Travel;
            const FVector B=V+X*W;
            const double Decay=FMath::Exp(-W*Dt);
            Tip.Position=Effector+Offset+(X+B*Dt)*Decay;
            Tip.Velocity=Travel+(V-B*(W*Dt))*Decay;
            const FVector Lag=Tip.Position-Effector;
            if (Lag.Size()>Source.MaximumAdjustmentCentimeters)
            {
                const FVector Direction=Lag.GetSafeNormal();
                Tip.Position=Effector+Direction*Source.MaximumAdjustmentCentimeters;
                Tip.Velocity-=Direction*FMath::Max(0.,FVector::DotProduct(Tip.Velocity-Travel,Direction));
            }
        }
    }
    Target=Tip.Position;
    if (!Target.IsFinite() || !Tip.Velocity.IsFinite())
    { Error=TEXT("The secondary tip exceeded the native pose representation."); return false; }
    return true;
}

bool FOGSharedPoseMath::ApplyFrame(const FOGSharedPoseFrame& Frame,TArray<FTransform>& InOut,FString& Error,
    FOGSharedSecondaryState* State)
{
    if (!Frame.IsAvailable()) { if (State) *State={}; return true; }
    FOGSharedSecondaryState Next;
    Next.Generation=Frame.Generation; Next.SampleSeconds=Frame.SampleSeconds; Next.Binding=Frame.Cancellation;
    if (Frame.Parents.Num()!=InOut.Num() || Frame.Reference.Num()!=InOut.Num())
    { Error=TEXT("The adapted native pose no longer matches the captured source rig."); return false; }
    auto Candidate=InOut;
    for (const auto& Layer:Frame.Layers)
    {
        if (!Frame.IsAvailable()) return true;
        if (!Blend(Frame.Reference,Layer.Pose,Layer.Mask,Layer.Blend,Layer.Weight,Candidate,Error)) return false;
    }
    TArray<FTransform> BeforeBalance;
    if (Frame.Balance.IsSet())
    {
        BeforeBalance=Candidate;
        if (!ApplyBalance(Frame,Candidate)) BeforeBalance.Reset();
    }
    const auto Solve=[&]() -> bool
    {
        for (const auto& Chain:Frame.Chains)
        {
            if (!Frame.IsAvailable()) return true;
            const bool Secondary=Chain.Source.Target==EOGSharedPoseTarget::SecondaryMotion;
            if (!Secondary && !Chain.bHasPhysicalTarget)
            {
                if (Chain.Source.Weight<=0) continue;
                if (Chain.LimitBones.Num()!=Chain.Source.JointLimits.Num())
                { Error=TEXT("The anatomical projection lost its exact source joint correspondence."); return false; }
                for (int32 I=0;I<Chain.LimitBones.Num();++I)
                {
                    const int32 Bone=Chain.LimitBones[I];
                    if (!Candidate.IsValidIndex(Bone)) { Error=TEXT("An authored joint is absent from the actual pose."); return false; }
                    FQuat Rotation=Candidate[Bone].GetRotation();
                    if (!ConstrainRotation(Frame.Reference[Bone].GetRotation(),Chain.Source.JointLimits[I],Rotation,Error)) return false;
                    Candidate[Bone].SetRotation(Rotation);
                }
                continue;
            }
            TArray<FTransform> Components;
            if (Chain.Bones.IsEmpty() || !ComponentPose(Frame.Parents,Candidate,Components,Error) ||
                !Components.IsValidIndex(Chain.Bones.Last()) || !Frame.PartToWorld.IsValid() || Frame.PartToWorld.GetScale3D().GetMin()<=SMALL_NUMBER)
            { if (Error.IsEmpty()) Error=TEXT("The captured physical target no longer has its actual effector frame."); return false; }
            if (Chain.Source.bAimOnly)
            {
                const int32 Joint=Chain.Bones.Last();
                if (Chain.Bones.Num()!=1 || Chain.LimitBones.Num()!=1 || Chain.LimitBones[0]!=Joint ||
                    Chain.Source.JointLimits.Num()!=1 || !Chain.Source.LocalAimAxis.IsNormalized() || Chain.Target.ContainsNaN())
                { Error=TEXT("The gaze joint no longer matches its constrained native source."); return false; }
                const FVector Direction=(Chain.Target-Components[Joint].GetTranslation()).GetSafeNormal();
                if (Direction.IsNearlyZero()) continue;
                const FQuat ComponentRotation=Components[Joint].GetRotation();
                const FVector Axis=ComponentRotation.RotateVector(Chain.Source.LocalAimAxis);
                const FQuat Aim=FQuat::FindBetweenNormals(Axis,Direction)*ComponentRotation;
                const int32 Parent=Frame.Parents[Joint];
                const FQuat Local=Parent==INDEX_NONE?Aim:Components[Parent].GetRotation().Inverse()*Aim;
                FQuat Result=FQuat::Slerp(Candidate[Joint].GetRotation(),Local.GetNormalized(),Chain.Source.Weight).GetNormalized();
                if (!ConstrainRotation(Frame.Reference[Joint].GetRotation(),Chain.Source.JointLimits[0],Result,Error)) return false;
                Candidate[Joint].SetRotation(Result);
                continue;
            }
            const FVector Effector=Frame.PartToWorld.TransformPosition(Components[Chain.Bones.Last()].GetTranslation());
            FVector Target=Frame.PartToWorld.TransformPosition(Chain.Target);
            if (Secondary && !Chain.bCapturedSecondaryTarget &&
                (!State || !AdvanceSecondaryTip(Frame,Chain.Source,Effector,*State,Next,Target,Error))) return false;
            const FVector Adjustment=(Target-Effector).GetClampedToMaxSize(Chain.Source.MaximumAdjustmentCentimeters);
            const FVector Bounded=Frame.PartToWorld.InverseTransformPosition(Effector+Adjustment);
            auto LocalSource=Chain.Source; LocalSource.MaximumAdjustmentCentimeters=0;
            if (!SolveChain(Frame.Parents,Chain.Bones,Bounded,Chain.Normal,LocalSource,Candidate,Error,&Frame.Reference,&Chain.LimitBones)) return false;
        }
        return true;
    };
    const bool Solved=Solve();
    if (!BeforeBalance.IsEmpty() && Frame.IsAvailable() && (!Solved || !RetainsBalance(Frame,Candidate)))
    {
        // A shared shift cannot sacrifice an actual planted support. Resolve
        // the unchanged source once without that optional correction. No
        // intermediate secondary state or gameplay contact is published.
        Candidate=MoveTemp(BeforeBalance); Next.Tips.Reset(); Error.Reset();
        if (!Solve()) return false;
    }
    else if (!Solved) return false;
    if (Frame.IsAvailable())
    {
        InOut=MoveTemp(Candidate);
        if (State) *State=MoveTemp(Next);
    }
    return true;
}
