#include "Animation/OGSharedPoseAdaptation.h"

#include "Animation/OGSharedMotionControllerComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"

namespace OGBalance
{
bool Below(const TArray<int32>& Parents,int32 Joint,int32 Driver)
{
    while (Parents.IsValidIndex(Joint))
    {
        if (Joint==Driver) return true;
        if (Parents[Joint]>=Joint) return false;
        Joint=Parents[Joint];
    }
    return false;
}

double Turn(const FVector2D& A,const FVector2D& B,const FVector2D& C)
{ return (B.X-A.X)*(C.Y-A.Y)-(B.Y-A.Y)*(C.X-A.X); }

// Project onto the observed support hull in the gravity plane. A foot or a
// rail yields one point or a segment; neither becomes an invented rectangle.
FVector2D ClosestSupport(TArray<FVector2D> Points,const FVector2D& Centre)
{
    Points.Sort([](const auto& A,const auto& B){return A.X!=B.X?A.X<B.X:A.Y<B.Y;});
    TArray<FVector2D> Boundary;
    for (int32 Pass=0;Pass<2;++Pass)
    {
        const int32 Base=Boundary.Num();
        for (int32 I=0;I<Points.Num();++I)
        {
            const auto& P=Points[Pass==0?I:Points.Num()-1-I];
            if (Boundary.Num()>Base && Boundary.Last()==P) continue;
            while (Boundary.Num()>=Base+2 && Turn(Boundary.Last(1),Boundary.Last(),P)<=0.)
                Boundary.Pop(EAllowShrinking::No);
            Boundary.Add(P);
        }
        if (Boundary.Num()==1) return Boundary[0];
        Boundary.Pop(EAllowShrinking::No);
    }
    bool Inside=Boundary.Num()>=3;
    FVector2D Best=Boundary[0];
    double Distance=(Centre-Best).SizeSquared();
    for (int32 I=0;I<Boundary.Num();++I)
    {
        const auto& A=Boundary[I]; const auto& B=Boundary[(I+1)%Boundary.Num()];
        if (Turn(A,B,Centre)<0) Inside=false;
        const FVector2D Edge=B-A;
        const double Denominator=Edge.SizeSquared();
        if (Denominator<=SMALL_NUMBER) continue;
        const double Alpha=FMath::Clamp(FVector2D::DotProduct(Centre-A,Edge)/Denominator,0.,1.);
        const auto Candidate=A+Edge*Alpha;
        const double D=(Candidate-Centre).SizeSquared();
        if (D<Distance) { Distance=D; Best=Candidate; }
    }
    return Inside?Centre:Best;
}

bool Reach(const FOGSharedPoseFrame& Frame,const TArray<FTransform>& Components,
    const FOGSharedPoseFrame::FChain& Chain,const FVector& Planar,double& Lower,double& Upper,double& Offset)
{
    if (Chain.Bones.Num()<2) return false;
    const auto WorldPoint=[&](int32 Bone)
    {return Frame.PartToWorld.TransformPosition(Components[Bone].GetTranslation());};
    double Length=0;
    for (int32 I=1;I<Chain.Bones.Num();++I)
        Length+=FVector::Dist(WorldPoint(Chain.Bones[I-1]),WorldPoint(Chain.Bones[I]));
    const FVector Target=Frame.PartToWorld.TransformPosition(Chain.Target);
    const FVector ToTarget=Target-(WorldPoint(Chain.Bones[0])+Planar);
    const double Available=Length*Length-ToTarget.SizeSquared2D();
    if (!FMath::IsFinite(Available) || Available<0) return false;
    const double Vertical=FMath::Sqrt(Available);
    Lower=FMath::Max(Lower,ToTarget.Z-Vertical);
    Upper=FMath::Min(Upper,ToTarget.Z+Vertical);
    Offset=Target.Z-WorldPoint(Chain.Bones.Last()).Z;
    return FMath::IsFinite(Offset) && Lower<=Upper;
}

bool CheckMasses(const FOGSharedPoseFrame& Frame,const TArray<FTransform>& Components,const FVector& Shift)
{
    const auto& Body=Frame.Balance.GetValue();
    if (Body.Masses.IsEmpty() || !FMath::IsFinite(Body.MaximumDrift) || Body.MaximumDrift<0) return false;
    for (const auto& Sample:Body.Masses)
    {
        if (!Components.IsValidIndex(Sample.Bone) || !Sample.ProbedWorld.IsFinite() || Sample.Mass<=0 ||
            !FMath::IsFinite(Sample.Mass)) return false;
        const FVector Point=Frame.PartToWorld.TransformPosition(Components[Sample.Bone].TransformPosition(Sample.LocalCenter));
        if (!Point.IsFinite() || FVector::Dist(Point,Sample.ProbedWorld+Shift)>Body.MaximumDrift+UE_DOUBLE_SMALL_NUMBER)
            return false;
    }
    return true;
}
}

bool UOGSharedPoseAdaptationReceiver::BindBalance(const UOGSharedPoseAdaptationDefinition& Definition,
    const UOGSharedMotionControllerComponent& Motion,FPart& Part,TArray<bool>& Used,FString& Error)
{
    auto* Mesh=Part.Component.Get();
    if (!Mesh) return false;
    TSet<FName> ClaimedActions;
    for (int32 I=0;I<Definition.BalanceGroups.Num();++I)
    {
        const auto& Group=Definition.BalanceGroups[I];
        if (!Mesh->ComponentHasTag(Group.ComponentTag)) continue;
        const auto* Driver=Part.Rig.Bones.Find(Motion.ResolvePartSourceBone(Mesh,Group.Driver));
        auto* Physics=Mesh->GetPhysicsAsset();
        if (Used[I] || !Driver || *Driver<=0 || !IsValid(Physics))
        { Error=TEXT("Balance needs one exact tagged native part, a non-root driver and an actual physics asset."); return false; }
        for (const auto Action:Group.PrimaryActions)
        {
            if (ClaimedActions.Contains(Action))
            { Error=TEXT("Two balance groups would move the same native part on one action."); return false; }
            ClaimedActions.Add(Action);
        }
        FPart::FBalanceBinding Binding;
        Binding.Driver=*Driver; Binding.Group=I; Binding.Asset=Physics;
        for (const auto& Body:Group.MassBodies)
        {
            const auto Name=Motion.ResolvePartSourceBone(Mesh,Body.Bone);
            const auto* Joint=Part.Rig.Bones.Find(Name);
            const int32 Setup=Physics->FindBodyIndex(Name);
            if (!Joint || Binding.MassBones.Contains(*Joint) || !OGBalance::Below(Part.Rig.Parents,*Joint,*Driver) ||
                !Physics->SkeletalBodySetups.IsValidIndex(Setup) || !IsValid(Physics->SkeletalBodySetups[Setup].Get()) ||
                Physics->SkeletalBodySetups[Setup]->BoneName!=Name)
            { Error=TEXT("A balance mass must resolve one real body below the authored non-root driver."); return false; }
            Binding.MassBones.Add(*Joint); Binding.NativeBodies.Add(Name);
        }
        TSet<int32> Tips;
        for (const auto Key:Group.SupportChains)
        {
            const int32 Index=Definition.Chains.IndexOfByPredicate([&](const auto& Chain){return Chain.Key==Key;});
            if (!Part.Chains.IsValidIndex(Index) || Part.Chains[Index].IsEmpty() ||
                !OGBalance::Below(Part.Rig.Parents,Part.Chains[Index][0],*Driver) || Tips.Contains(Part.Chains[Index].Last()))
            { Error=TEXT("Each balance support must select a distinct real effector beneath the same driver."); return false; }
            Tips.Add(Part.Chains[Index].Last());
        }
        Part.Balance.Add(MoveTemp(Binding)); Used[I]=true;
    }
    return true;
}

void UOGSharedPoseAdaptationReceiver::CaptureBalance(UOGSharedMotionControllerComponent& Motion,
    FPart& Part,const TArray<FTransform>& Probe,FOGSharedPoseFrame& Frame) const
{
    auto* Mesh=Part.Component.Get();
    if (!Mesh || !Mesh->GetVisibleFlag() || Mesh->bHiddenInGame || !GetOwner() || !GetWorld() || !Prepared ||
        !FMath::IsFinite(Frame.GravityZ) || Frame.GravityZ>=0 || !Frame.PartToWorld.IsValid()) return;
    auto* Binding=Part.Balance.FindByPredicate([&](const auto& B)
    {
        if (!Prepared->BalanceGroups.IsValidIndex(B.Group)) return false;
        const auto& Group=Prepared->BalanceGroups[B.Group];
        return Group.PrimaryActions.Contains(Motion.CurrentAction) &&
            !Group.RequiredCapabilities.ContainsByPredicate([&](const auto Name){return !Motion.Capabilities.Contains(Name);});
    });
    if (!Binding) return;
    const auto& Group=Prepared->BalanceGroups[Binding->Group];
    const bool Continuous=Binding->Generation==Frame.Generation && Binding->SampleSeconds>=0 &&
        Frame.SampleSeconds>=Binding->SampleSeconds;
    const double Elapsed=Continuous?Frame.SampleSeconds-Binding->SampleSeconds:GetWorld()->GetDeltaSeconds();
    const auto Previous=Continuous?Binding->PreviousShift:FVector::ZeroVector;
    Binding->SampleSeconds=-1; Binding->PreviousShift=FVector::ZeroVector;
    const auto* Physics=Binding->Asset.Get();
    if (!Physics || Physics!=Mesh->GetPhysicsAsset() || Binding->MassBones.Num()!=Binding->NativeBodies.Num()) return;
    if ((Group.MaximumLOD!=INDEX_NONE && Mesh->GetPredictedLODLevel()>Group.MaximumLOD) ||
        !FMath::IsFinite(Elapsed) || Elapsed<0 || Group.MassBodies.Num()!=Binding->MassBones.Num()) return;
    FOGSharedPoseFrame::FBalance Body;
    Body.Driver=Binding->Driver; Body.MaximumDrift=Group.MaximumProbeDriftCentimeters;
    TArray<FVector2D> Patches;
    for (int32 I=0;I<Frame.Chains.Num();++I)
    {
        const auto& Chain=Frame.Chains[I];
        if (!Chain.bHasPhysicalTarget || !Chain.ObservedPatch.IsSet() || !Chain.Normal.IsSet() ||
            Chain.Source.Target!=EOGSharedPoseTarget::GroundContact || Chain.Source.Weight<=0 ||
            !Group.SupportChains.Contains(Chain.Source.Key)) continue;
        const FVector Normal=Frame.PartToWorld.TransformVector(Chain.Normal.GetValue()).GetSafeNormal();
        if (!Normal.IsNormalized() || Normal.Z<Group.MinimumSupportUpDot) continue;
        const FVector Point=Chain.ObservedPatch.GetValue();
        if (!Point.IsFinite()) return;
        Patches.Emplace(Point.X,Point.Y); Body.Supports.Add(I);
    }
    if (Patches.Num()<Group.MinimumSupports || Patches.IsEmpty()) return;
    TArray<FTransform> Components; FString Error;
    if (!FOGSharedPoseMath::ComponentPose(Frame.Parents,Probe,Components,Error)) return;
    FVector Centre=FVector::ZeroVector;
    double Total=0;
    TSet<FBodyInstance*> Unique;
    for (int32 I=0;I<Binding->MassBones.Num();++I)
    {
        const auto Name=Binding->NativeBodies[I];
        const int32 Setup=Physics->FindBodyIndex(Name);
        auto* Native=Mesh->GetBodyInstance(Name,false);
        if (!Native || Unique.Contains(Native) || !Native->IsValidBodyInstance() || Native->IsInstanceSimulatingPhysics() ||
            !Physics->SkeletalBodySetups.IsValidIndex(Setup) || !IsValid(Physics->SkeletalBodySetups[Setup].Get()) ||
            Physics->SkeletalBodySetups[Setup]->BoneName!=Name || Native->GetBodySetup()!=Physics->SkeletalBodySetups[Setup].Get()) return;
        Unique.Add(Native);
        const int32 Bone=Binding->MassBones[I];
        const auto BonePose=Mesh->GetBoneTransform(Bone);
        const auto WorldMass=Native->GetCOMPosition();
        const double Mass=Native->GetBodyMass();
        if (!Components.IsValidIndex(Bone) || !BonePose.IsValid() || BonePose.GetScale3D().GetMin()<=SMALL_NUMBER ||
            !WorldMass.IsFinite() || !FMath::IsFinite(Mass) || Mass<=0) return;
        auto& Sample=Body.Masses.AddDefaulted_GetRef();
        Sample.Bone=Bone; Sample.Mass=Mass;
        Sample.LocalCenter=BonePose.InverseTransformPosition(WorldMass);
        Sample.ProbedWorld=Frame.PartToWorld.TransformPosition(Components[Bone].TransformPosition(Sample.LocalCenter));
        if (!Sample.ProbedWorld.IsFinite()) return;
        Total+=Mass;
        if (!FMath::IsFinite(Total)) return;
        Centre+=(Sample.ProbedWorld-Centre)*(Mass/Total);
    }
    if (!Centre.IsFinite() || Total<=0) return;
    const FVector2D XY(Centre.X,Centre.Y);
    const auto Projected=OGBalance::ClosestSupport(MoveTemp(Patches),XY);
    const FVector Planar=FVector(Projected.X-Centre.X,Projected.Y-Centre.Y,0.)
        .GetClampedToMaxSize(Group.MaximumPlanarCentimeters);
    double Lower=-Group.MaximumVerticalCentimeters,Upper=Group.MaximumVerticalCentimeters;
    double TotalWeight=0,Height=0,Influence=1;
    for (const int32 Index:Body.Supports)
    {
        const auto& Chain=Frame.Chains[Index];
        double Offset=0;
        if (!OGBalance::Reach(Frame,Components,Chain,Planar,Lower,Upper,Offset)) return;
        Height+=Offset*Chain.Source.Weight;
        TotalWeight+=Chain.Source.Weight;
        Influence=FMath::Min(Influence,static_cast<double>(Chain.Source.Weight));
    }
    if (!FMath::IsFinite(Height) || TotalWeight<=0) return;
    FVector Shift=Planar;
    Shift.Z=FMath::Clamp(Height/TotalWeight,Lower,Upper);
    Shift=Previous+(Shift*Influence-Previous).GetClampedToMaxSize(Group.MaximumCentimetersPerSecond*Elapsed);
    if (!Shift.IsFinite()) return;
    if (!Shift.IsNearlyZero())
    {
        FCollisionQueryParams Query(SCENE_QUERY_STAT(OGSharedBalanceClearance),Group.bTraceComplex,GetOwner());
        TArray<AActor*> Attached; GetOwner()->GetAttachedActors(Attached,true,true); Query.AddIgnoredActors(Attached);
        for (int32 I=0;I<Body.Masses.Num();++I)
        {
            const FVector Start=Body.Masses[I].ProbedWorld;
            const float Radius=Group.MassBodies[I].ClearanceRadiusCentimeters+Group.MaximumProbeDriftCentimeters;
            if (GetWorld()->SweepTestByChannel(Start,Start+Shift,FQuat::Identity,Group.ClearanceChannel,
                FCollisionShape::MakeSphere(Radius),Query)) return;
        }
        Body.Shift=Shift; Frame.Balance=MoveTemp(Body);
    }
    Binding->Generation=Frame.Generation; Binding->SampleSeconds=Frame.SampleSeconds; Binding->PreviousShift=Shift;
}

bool FOGSharedPoseMath::ApplyBalance(const FOGSharedPoseFrame& Frame,TArray<FTransform>& InOut)
{
    if (!Frame.Balance.IsSet()) return false;
    const auto& Body=Frame.Balance.GetValue();
    if (!Frame.Parents.IsValidIndex(Body.Driver) || Body.Driver<=0 || Body.Supports.IsEmpty() ||
        !Body.Shift.IsFinite() || !Frame.PartToWorld.IsValid()) return false;
    const int32 Parent=Frame.Parents[Body.Driver];
    TArray<FTransform> Components; FString Error;
    if (!ComponentPose(Frame.Parents,InOut,Components,Error) || !Components.IsValidIndex(Parent) ||
        !OGBalance::CheckMasses(Frame,Components,FVector::ZeroVector)) return false;
    const FVector Local=Components[Parent].InverseTransformVector(Frame.PartToWorld.InverseTransformVector(Body.Shift));
    const auto Location=InOut[Body.Driver].GetTranslation()+Local;
    if (!Local.IsFinite() || !Location.IsFinite()) return false;
    InOut[Body.Driver].SetTranslation(Location);
    return true;
}

bool FOGSharedPoseMath::RetainsBalance(const FOGSharedPoseFrame& Frame,const TArray<FTransform>& Result)
{
    if (!Frame.Balance.IsSet()) return false;
    const auto& Body=Frame.Balance.GetValue();
    TArray<FTransform> Components; FString Error;
    if (!ComponentPose(Frame.Parents,Result,Components,Error) || !OGBalance::CheckMasses(Frame,Components,Body.Shift)) return false;
    for (const auto I:Body.Supports)
    {
        if (!Frame.Chains.IsValidIndex(I)) return false;
        const auto& Chain=Frame.Chains[I];
        if (!Chain.bHasPhysicalTarget || !Chain.ObservedPatch.IsSet() || Chain.Bones.IsEmpty() ||
            !Components.IsValidIndex(Chain.Bones.Last())) return false;
        const FVector Actual=Frame.PartToWorld.TransformPosition(Components[Chain.Bones.Last()].GetTranslation());
        const FVector Target=Frame.PartToWorld.TransformPosition(Chain.Target);
        const double Allowed=Chain.Source.ToleranceCentimeters+
            (1.-Chain.Source.Weight)*Chain.Source.MaximumAdjustmentCentimeters;
        if (!Actual.IsFinite() || !Target.IsFinite() || FVector::Dist(Actual,Target)>Allowed) return false;
    }
    return true;
}
