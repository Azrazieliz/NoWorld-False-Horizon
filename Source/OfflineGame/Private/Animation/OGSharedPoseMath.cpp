#include "Animation/OGSharedPoseAdaptation.h"

namespace
{
bool ValidTransform(const FTransform& Transform)
{ return Transform.IsValid() && Transform.GetScale3D().GetMin()>SMALL_NUMBER; }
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
bool FOGSharedPoseMath::SolveChain(const TArray<int32>& Parents,const TArray<int32>& Chain,const FVector& Target,
    const TOptional<FVector>& ContactNormal,const FOGSharedPoseChain& Source,TArray<FTransform>& InOut,FString& Error)
{
    if (Chain.Num()<2 || Target.ContainsNaN() || Source.MaximumIterations<=0 ||
        !FMath::IsFinite(Source.ToleranceCentimeters) || Source.ToleranceCentimeters<=0 ||
        !FMath::IsFinite(Source.Weight) || Source.Weight<0 || Source.Weight>1 ||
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
