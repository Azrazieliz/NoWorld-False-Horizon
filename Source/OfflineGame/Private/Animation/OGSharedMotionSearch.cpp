#include "Animation/OGSharedMotionMatching.h"
#include "Animation/OGSharedMotionIndexBuilder.h"
#include "Animation/OGSharedPoseAdaptation.h"
#include "Algo/Sort.h"

namespace
{
bool Fail(FString& Error,const TCHAR* Text) { Error=Text; return false; }
bool Cancelled(const FThreadSafeBool* Flag,FString& Error)
{
    if (!Flag || !static_cast<bool>(*Flag)) return false;
    Error=TEXT("Source motion feature construction was cancelled."); return true;
}
void Vector(TArray<double>& Out,const FVector& V) { Out.Append({V.X,V.Y,V.Z}); }
void Weight(TArray<double>& Out,double Value,int32 Count)
{ for (int32 I=0;I<Count*3;++I) Out.Add(Value); }
bool PhysicalPose(const FOGSharedMotionSearchRig& Rig,const TArray<FTransform>& Pose,
    FTransform& Root,TArray<FVector>& Positions,FString& Error)
{
    Positions.Reset(); TArray<FTransform> Components;
    if (!Rig.PhysicalFrame.IsValid() || Rig.PhysicalFrame.GetScale3D().GetMin()<=SMALL_NUMBER ||
        !FOGSharedPoseMath::ComponentPose(Rig.Parents,Pose,Components,Error) || !Components.IsValidIndex(Rig.Root))
        return Fail(Error,TEXT("Motion measurements require the complete actual rig and physical root frame."));
    Root=Components[Rig.Root]*Rig.PhysicalFrame;
    if (!Root.IsValid()) return Fail(Error,TEXT("The native motion root is outside the physical representation."));
    for (int32 Bone:Rig.Bones)
    {
        if (!Components.IsValidIndex(Bone)) return Fail(Error,TEXT("A motion feature names an absent actual bone."));
        const FVector Point=(Components[Bone]*Rig.PhysicalFrame).GetTranslation();
        const FVector Relative=Root.GetRotation().UnrotateVector(Point-Root.GetTranslation());
        if (Relative.ContainsNaN()) return Fail(Error,TEXT("A native motion measurement is nonfinite."));
        Positions.Add(Relative);
    }
    return true;
}
double Time(const FOGSharedMotionSearchSource& Source,double Seconds)
{
    if (!Source.bLoop) return FMath::Clamp(Seconds,0.0,static_cast<double>(Source.Clip->Duration));
    const double Wrapped=FMath::Fmod(Seconds,static_cast<double>(Source.Clip->Duration));
    return Wrapped<0?Wrapped+Source.Clip->Duration:Wrapped;
}
bool SourcePose(const FOGSharedMotionSearchRig& Rig,const FOGSharedMotionSearchSource& Source,double Seconds,
    FTransform& Root,TArray<FVector>& Positions,FString& Error)
{
    TArray<FTransform> Pose;
    if (!Source.Clip || !FOGReferenceRigAdapter::EvaluateMapped(*Source.Clip,Source.Mapping,Rig.Reference,Time(Source,Seconds),Pose))
        return Fail(Error,TEXT("An original source pose could not be evaluated through its actual native rig correspondence."));
    return PhysicalPose(Rig,Pose,Root,Positions,Error);
}
bool Finite(const TArray<double>& Values)
{ for (double Value:Values) if (!FMath::IsFinite(Value)) return false; return true; }
int32 Tree(FOGSharedMotionSearchIndex& Index,TArray<int32>& Order,int32 Begin,int32 End,int32 Depth,
    const TArray<int32>& Axes,const FThreadSafeBool* Cancellation,FString& Error)
{
    if (Begin>=End || Cancelled(Cancellation,Error)) return INDEX_NONE;
    const int32 Axis=Axes.IsEmpty()?0:Axes[Depth%Axes.Num()];
    TArrayView<int32> Range(Order.GetData()+Begin,End-Begin);
    Algo::Sort(Range,[&](int32 A,int32 B)
    {
        const double Left=Index.Rows[A].Values[Axis],Right=Index.Rows[B].Values[Axis];
        return Left==Right?A<B:Left<Right;
    });
    const int32 Mid=Begin+(End-Begin)/2,Node=Index.Nodes.AddDefaulted();
    Index.Nodes[Node].Row=Order[Mid]; Index.Nodes[Node].Axis=Axis;
    const int32 Left=Tree(Index,Order,Begin,Mid,Depth+1,Axes,Cancellation,Error);
    const int32 Right=Tree(Index,Order,Mid+1,End,Depth+1,Axes,Cancellation,Error);
    Index.Nodes[Node].Left=Left; Index.Nodes[Node].Right=Right; return Node;
}
}

bool UOGSharedMotionMatchingDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error) || System!=TEXT("motion_matching") ||
        OriginalSourceReference.TrimStartAndEnd().IsEmpty() || CompatibleRigProfiles.IsEmpty() || Program.RootBone.IsNone() ||
        Program.FeatureBones.IsEmpty() || Program.FacingAxis.ContainsNaN() || !Program.FacingAxis.IsNormalized() ||
        Program.SourceFrameStride<1 || Program.MaximumIndexBytes<1)
        return Fail(Error,TEXT("Motion matching requires original source authority, actual rig measurements and an explicit operational index budget."));
    TSet<FName> Rigs,Bones;
    for (FName Rig:CompatibleRigProfiles)
    { if (Rig.IsNone() || Rigs.Contains(Rig)) return Fail(Error,TEXT("Motion matching needs distinct compatible rig identities.")); Rigs.Add(Rig); }
    for (FName Bone:Program.FeatureBones)
    { if (Bone.IsNone() || Bones.Contains(Bone)) return Fail(Error,TEXT("Motion matching needs distinct actual feature bones.")); Bones.Add(Bone); }
    double Total=0;
    for (double Value:{Program.BonePositionWeight,Program.BoneVelocityWeight,Program.TrajectoryPositionWeight,Program.TrajectoryFacingWeight})
    { if (!FMath::IsFinite(Value) || Value<0) return Fail(Error,TEXT("Motion-search weights must be finite nonnegative source choices.")); Total+=Value; }
    if (!FMath::IsFinite(Total) || Total<=0) return Fail(Error,TEXT("At least one actual motion measurement must contribute to pose search."));
    double Previous=0;
    for (double Offset:Program.TrajectorySeconds)
    { if (!FMath::IsFinite(Offset) || Offset<=Previous) return Fail(Error,TEXT("Motion trajectory samples require ordered positive physical time horizons.")); Previous=Offset; }
    if ((Program.TrajectoryPositionWeight>0 || Program.TrajectoryFacingWeight>0) && Program.TrajectorySeconds.IsEmpty())
        return Fail(Error,TEXT("Trajectory search requires actual declared sample horizons."));
    for (double Value:{Program.SearchIntervalSeconds,Program.MinimumSwitchIntervalSeconds,Program.TransitionSeconds})
        if (!FMath::IsFinite(Value) || Value<0) return Fail(Error,TEXT("Motion search and transition timing must retain finite source terms."));
    if (!FMath::IsFinite(Program.MinimumImprovementRatio) || Program.MinimumImprovementRatio<0 || Program.MinimumImprovementRatio>=1)
        return Fail(Error,TEXT("Source search improvement must be a representable fraction below one."));
    return true;
}

bool FOGSharedMotionSearch::SourceFeatures(const FOGSharedMotionFeatureProgram& P,const FOGSharedMotionSearchRig& Rig,
    const FOGSharedMotionSearchSource& Source,double Seconds,TArray<double>& Out,FString& Error)
{
    Out.Reset();
    if (!Source.Clip || Source.Clip->Rate<=0 || Source.Clip->Duration<=0 || !FMath::IsFinite(Source.PlayRate) || Source.PlayRate<=0 ||
        !FMath::IsFinite(Source.TravelSpeed) || Source.TravelSpeed<0 || !FMath::IsFinite(Seconds))
        return Fail(Error,TEXT("Source features need actual retained temporal samples and source playback measurements."));
    FTransform Root; TArray<FVector> Positions;
    if (!SourcePose(Rig,Source,Seconds,Root,Positions,Error)) return false;
    if (P.BonePositionWeight>0) for (const FVector& Position:Positions) Vector(Out,Position);
    if (P.BoneVelocityWeight>0)
    {
        const double Step=1.0/Source.Clip->Rate;
        const double Before=Source.bLoop?Seconds-Step:FMath::Max(0.0,Seconds-Step);
        const double After=Source.bLoop?Seconds+Step:FMath::Min(static_cast<double>(Source.Clip->Duration),Seconds+Step);
        const double Delta=(After-Before)/Source.PlayRate;
        FTransform Unused; TArray<FVector> Left,Right;
        if (Delta<=0 || !FMath::IsFinite(Delta) || !SourcePose(Rig,Source,Before,Unused,Left,Error) ||
            !SourcePose(Rig,Source,After,Unused,Right,Error)) return false;
        for (int32 I=0;I<Positions.Num();++I) Vector(Out,(Right[I]-Left[I])/Delta);
    }
    for (double Offset:P.TrajectorySeconds)
    {
        if (P.TrajectoryPositionWeight<=0 && P.TrajectoryFacingWeight<=0) break;
        FTransform Future; TArray<FVector> Unused;
        if (!SourcePose(Rig,Source,Seconds+Offset*Source.PlayRate,Future,Unused,Error)) return false;
        if (P.TrajectoryPositionWeight>0)
        {
            FVector Delta=Root.GetRotation().UnrotateVector(Future.GetTranslation()-Root.GetTranslation());
            if (P.bUseDeclaredTravelSpeed) Delta+=P.FacingAxis*(Source.TravelSpeed*Source.PlayRate*Offset);
            Vector(Out,Delta);
        }
        if (P.TrajectoryFacingWeight>0) Vector(Out,Root.GetRotation().UnrotateVector(Future.GetRotation().RotateVector(P.FacingAxis)));
    }
    return Finite(Out) || Fail(Error,TEXT("Source-derived motion features exceed the finite native representation."));
}

bool FOGSharedMotionSearch::NativeFeatures(const FOGSharedMotionFeatureProgram& P,const FOGSharedMotionSearchRig& Rig,
    const TArray<FTransform>& Current,const TArray<FTransform>& Previous,double Delta,const FVector& Velocity,
    const FVector& Acceleration,const FVector& Facing,TArray<double>& Out,FString& Error)
{
    Out.Reset();
    if (!FMath::IsFinite(Delta) || Delta<=0 || Velocity.ContainsNaN() || Acceleration.ContainsNaN() || Facing.ContainsNaN() || !Facing.IsNormalized())
        return Fail(Error,TEXT("Motion search needs actual finite native observations and elapsed time."));
    FTransform Root,PriorRoot; TArray<FVector> Positions,Prior;
    if (!PhysicalPose(Rig,Current,Root,Positions,Error) || !PhysicalPose(Rig,Previous,PriorRoot,Prior,Error)) return false;
    if (P.BonePositionWeight>0) for (const FVector& Position:Positions) Vector(Out,Position);
    if (P.BoneVelocityWeight>0) for (int32 I=0;I<Positions.Num();++I) Vector(Out,(Positions[I]-Prior[I])/Delta);
    for (double Offset:P.TrajectorySeconds)
    {
        if (P.TrajectoryPositionWeight>0)
            Vector(Out,Root.GetRotation().UnrotateVector(Velocity*Offset+Acceleration*(0.5*Offset*Offset)));
        if (P.TrajectoryFacingWeight>0) Vector(Out,Root.GetRotation().UnrotateVector(Facing));
    }
    return Finite(Out) || Fail(Error,TEXT("Observed motion features exceed the finite native representation."));
}

bool FOGSharedMotionSearch::Build(const FOGSharedMotionFeatureProgram& P,const FOGSharedMotionSearchRig& Rig,
    const TArray<FOGSharedMotionSearchSource>& Sources,FOGSharedMotionSearchIndex& Out,FString& Error,const FThreadSafeBool* Cancellation)
{
    Out={};
    FOGSharedMotionIndexBuilder Builder(P,Rig);
    for (int32 I=0;I<Sources.Num();++I)
        if (!Builder.Append(Sources[I],I,Error,Cancellation)) return false;
    return MoveTemp(Builder).Finish(Out,Error,Cancellation);
}

int64 FOGSharedMotionIndexBuilder::TotalBytes() const
{
    // Count allocated array capacity, not just logical row widths. Reserve
    // the eventual KD nodes, sort order, normalization and axis working set.
    return ValuesBytes+Index.Rows.GetAllocatedSize()+Weights.GetAllocatedSize()+Variance.GetAllocatedSize()+
        Index.Mean.GetAllocatedSize()+int64(Weights.Num())*(sizeof(double)+sizeof(int32))+
        int64(Index.Rows.Num())*(sizeof(FOGSharedMotionSearchIndex::FNode)+sizeof(int32));
}

bool FOGSharedMotionIndexBuilder::Append(const FOGSharedMotionSearchSource& Source,int32 SourceIndex,
    FString& Error,const FThreadSafeBool* Cancellation,int64 AdditionalMemory)
{
    if (bFailed) return Fail(Error,TEXT("A rejected pose measurement cannot be resumed as a complete motion index."));
    bFailed=true;
    const auto& P=Program;
    if (Cancelled(Cancellation,Error)) return false;
    if (SourceIndex!=SourceCount || !Source.Clip || !FMath::IsFinite(Source.Clip->Rate) ||
        Source.Clip->Rate<=0 || !FMath::IsFinite(Source.Clip->Duration) || Source.Clip->Duration<=0 ||
        P.SourceFrameStride<1 || P.MaximumIndexBytes<1 || AdditionalMemory<=0)
        return Fail(Error,TEXT("Motion measurements require a complete ordered source and positive resource allowance."));
    const int64 PreviousBytes=TotalBytes();
    const int64 Ceiling=FMath::Min(P.MaximumIndexBytes,PreviousBytes+FMath::Min(AdditionalMemory,MAX_int64-PreviousBytes));
    if (SourceCount==0)
    {
        if (P.BonePositionWeight>0) Weight(Weights,P.BonePositionWeight,Rig.Bones.Num());
        if (P.BoneVelocityWeight>0) Weight(Weights,P.BoneVelocityWeight,Rig.Bones.Num());
        for (int32 I=0;I<P.TrajectorySeconds.Num();++I)
        {
            if (P.TrajectoryPositionWeight>0) Weight(Weights,P.TrajectoryPositionWeight,1);
            if (P.TrajectoryFacingWeight>0) Weight(Weights,P.TrajectoryFacingWeight,1);
        }
        if (Weights.IsEmpty()) return Fail(Error,TEXT("The motion feature program has no measured axes."));
        Index.Mean.Init(0,Weights.Num()); Variance.Init(0,Weights.Num());
    }
    const int64 RowBytes=sizeof(FOGSharedMotionSearchRow)+sizeof(FOGSharedMotionSearchIndex::FNode)+
        sizeof(int32)+int64(Weights.Num())*sizeof(double);
    for (int64 Frame=0;Frame<Source.Clip->Frames;Frame+=P.SourceFrameStride)
    {
        if (Cancelled(Cancellation,Error)) return false;
        const double Seconds=static_cast<double>(Frame)/Source.Clip->Rate;
        if (Seconds>=Source.Clip->Duration) continue;
        if (!Source.bLoop && !P.TrajectorySeconds.IsEmpty() && Seconds+P.TrajectorySeconds.Last()*Source.PlayRate>Source.Clip->Duration) continue;
        if (Index.Rows.Num()==MAX_int32 || RowBytes>Ceiling-TotalBytes())
            return Fail(Error,TEXT("Complete motion measurements exceed the current native index budget; no partial candidate index was admitted."));
        FOGSharedMotionSearchRow Row; Row.Source=SourceIndex; Row.Seconds=Seconds;
        Row.Values.Reserve(Weights.Num());
        if (!FOGSharedMotionSearch::SourceFeatures(P,Rig,Source,Seconds,Row.Values,Error) || Row.Values.Num()!=Weights.Num()) return false;
        const double Count=static_cast<double>(Index.Rows.Num())+1;
        for (int32 I=0;I<Row.Values.Num();++I)
        {
            const double Delta=Row.Values[I]-Index.Mean[I];
            Index.Mean[I]+=Delta/Count;
            Variance[I]+=Delta*(Row.Values[I]-Index.Mean[I]);
        }
        ValuesBytes+=Row.Values.GetAllocatedSize();
        Index.Rows.Add(MoveTemp(Row));
        if (TotalBytes()>Ceiling)
        {
            Index.Rows.Shrink();
            if (TotalBytes()>Ceiling)
                return Fail(Error,TEXT("Native motion index allocations exceed the approved working set."));
        }
    }
    ++SourceCount;
    bFailed=false;
    return true;
}

bool FOGSharedMotionIndexBuilder::Finish(FOGSharedMotionSearchIndex& Out,FString& Error,
    const FThreadSafeBool* Cancellation) &&
{
    Out={};
    if (bFailed || SourceCount==0 || TotalBytes()>Program.MaximumIndexBytes || Cancelled(Cancellation,Error))
        return Fail(Error,TEXT("No complete motion measurement set can be activated."));
    if (Index.Rows.IsEmpty() || !Finite(Index.Mean) || !Finite(Variance)) return Fail(Error,TEXT("Original motion samples do not form a finite usable source feature index."));
    Index.Scale.SetNum(Weights.Num()); TArray<int32> Axes; Axes.Reserve(Weights.Num());
    for (int32 I=0;I<Weights.Num();++I)
    {
        const double Value=Index.Rows.Num()>1?Variance[I]/(Index.Rows.Num()-1):0;
        Index.Scale[I]=Value>0?FMath::Sqrt(Weights[I]/Value):0;
        if (!FMath::IsFinite(Index.Scale[I])) return Fail(Error,TEXT("The actual source feature variance cannot be normalized safely."));
        if (Index.Scale[I]>0) Axes.Add(I);
    }
    TArray<int32> Order; Order.Reserve(Index.Rows.Num()); Index.Nodes.Reserve(Index.Rows.Num());
    const int64 Actual=ValuesBytes+Index.Rows.GetAllocatedSize()+Index.Nodes.GetAllocatedSize()+Order.GetAllocatedSize()+
        Index.Mean.GetAllocatedSize()+Index.Scale.GetAllocatedSize()+Axes.GetAllocatedSize()+
        Weights.GetAllocatedSize()+Variance.GetAllocatedSize();
    if (Actual>Program.MaximumIndexBytes)
        return Fail(Error,TEXT("The native motion index exceeds its approved memory after allocation."));
    for (int32 R=0;R<Index.Rows.Num();++R)
    {
        if (Cancelled(Cancellation,Error)) return false;
        auto& Row=Index.Rows[R];
        for (int32 I=0;I<Row.Values.Num();++I) Row.Values[I]=(Row.Values[I]-Index.Mean[I])*Index.Scale[I];
        if (!Finite(Row.Values)) return Fail(Error,TEXT("A normalized source pose exceeds the numeric feature representation."));
        Order.Add(R);
    }
    Index.Root=Tree(Index,Order,0,Order.Num(),0,Axes,Cancellation,Error);
    if (Cancelled(Cancellation,Error) || Index.Root==INDEX_NONE) return false;
    Out=MoveTemp(Index); return true;
}

bool FOGSharedMotionSearch::Nearest(const FOGSharedMotionSearchIndex& Index,const TArray<double>& Query,
    int32& Row,double& Cost,FString& Error)
{
    Row=INDEX_NONE; Cost=MAX_dbl;
    if (Query.Num()!=Index.Mean.Num() || Index.Scale.Num()!=Query.Num() || !Index.Nodes.IsValidIndex(Index.Root) || !Finite(Query))
        return Fail(Error,TEXT("Motion search requires its complete actual source index and compatible observation."));
    TArray<double> Point; Point.Reserve(Query.Num());
    for (int32 I=0;I<Query.Num();++I) Point.Add((Query[I]-Index.Mean[I])*Index.Scale[I]);
    if (!Finite(Point)) return Fail(Error,TEXT("The observed pose cannot be represented in the source feature domain."));
    bool Variable=false; for (double Scale:Index.Scale) if (Scale>0) { Variable=true; break; }
    if (!Variable) { Row=0; Cost=0; return !Index.Rows.IsEmpty(); }
    TArray<int32> Pending; Pending.Add(Index.Root);
    while (!Pending.IsEmpty())
    {
        const auto& Node=Index.Nodes[Pending.Pop(EAllowShrinking::No)]; const auto& Sample=Index.Rows[Node.Row]; double Distance=0;
        for (int32 I=0;I<Point.Num();++I) Distance+=FMath::Square(Point[I]-Sample.Values[I]);
        if (!FMath::IsFinite(Distance)) return Fail(Error,TEXT("The actual source distance exceeds the native numeric domain."));
        if (Distance<Cost || (Distance==Cost && (Row==INDEX_NONE || Node.Row<Row))) { Row=Node.Row; Cost=Distance; }
        const double Difference=Point[Node.Axis]-Sample.Values[Node.Axis];
        const int32 Near=Difference<=0?Node.Left:Node.Right,Far=Difference<=0?Node.Right:Node.Left;
        if (Far!=INDEX_NONE && Difference*Difference<=Cost) Pending.Add(Far);
        if (Near!=INDEX_NONE) Pending.Add(Near);
    }
    return Row!=INDEX_NONE;
}
bool FOGSharedMotionSearch::Cost(const FOGSharedMotionSearchIndex& Index,const TArray<double>& A,
    const TArray<double>& B,double& Cost,FString& Error)
{
    Cost=0;
    if (A.Num()!=B.Num() || A.Num()!=Index.Scale.Num() || !Finite(A) || !Finite(B))
        return Fail(Error,TEXT("Motion continuation comparison lost its compatible real feature observations."));
    for (int32 I=0;I<A.Num();++I) Cost+=FMath::Square((A[I]-B[I])*Index.Scale[I]);
    return FMath::IsFinite(Cost) || Fail(Error,TEXT("Actual motion continuation cost is not representable."));
}
