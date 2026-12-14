#include "Animation/OGSharedMotionMatching.h"
#include "Animation/OGSharedPacket.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Async/Async.h"

namespace
{
struct FIndexResult { FOGSharedMotionSearchIndex Index; FString Error; bool bSucceeded=false; };
struct FIndexJob
{
    TSharedPtr<FThreadSafeBool,ESPMode::ThreadSafe> Cancellation=MakeShared<FThreadSafeBool,ESPMode::ThreadSafe>(false);
    TFuture<FIndexResult> Future;
};
template<typename ValueType>
bool SameAliases(const TMap<FName,ValueType>& A,const TMap<FName,ValueType>& B)
{
    if (A.Num()!=B.Num()) return false;
    for (const auto& Pair:A) { const auto* Value=B.Find(Pair.Key); if (!Value || *Value!=Pair.Value) return false; }
    return true;
}
}

struct FOGSharedMotionMatcher::FState
{
    TStrongObjectPtr<UOGSharedMotionMatchingDefinition> Definition;
    TUniquePtr<FOGDefinitionConsumerLease> DefinitionLease;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> SourceLeases;
    TWeakObjectPtr<UOGSharedMotionControllerComponent> Controller;
    TWeakObjectPtr<USkeletalMeshComponent> Part;
    TWeakObjectPtr<USkeletalMesh> Mesh;
    FName Action,Context,RigProfile,Anatomy,Outfit;
    TArray<FName> Capabilities,Candidates;
    TMap<FName,FName> Aliases;
    TMap<FName,double> SourceLengths;
    FOGSharedMotionSearchRig Rig;
    TArray<FOGSharedMotionSearchSource> Sources;
    TArray<FOGSharedMotionEntry> Entries;
    TSharedPtr<FIndexJob,ESPMode::ThreadSafe> Job;
    TSharedPtr<FOGSharedReferenceStream> Stream;
    TUniquePtr<FOGSharedMotionSearchIndex> Index;
    int32 NextCandidate=0,PartIndex=INDEX_NONE;
    uint64 SourceRevision=0,NativeRigRevision=0;
    int64 DefinitionRevision=-1;
    FVector Scale=FVector::OneVector,PreviousVelocity=FVector::ZeroVector,PreviousActorLocation=FVector::ZeroVector;
    bool bHasVelocityObservation=false;
    TArray<FTransform> PreviousPose;
    double ObservedAt=0,SearchedAt=-MAX_dbl,SwitchedAt=-MAX_dbl;
    FString Failure;
    ~FState() { if (Job) *Job->Cancellation=true; }
};

FOGSharedMotionMatcher::FOGSharedMotionMatcher()=default;
FOGSharedMotionMatcher::~FOGSharedMotionMatcher()=default;
void FOGSharedMotionMatcher::ResetObservation()
{ if (State) { State->Stream.Reset(); State->PreviousPose.Reset(); State->ObservedAt=0; State->bHasVelocityObservation=false; } }

bool FOGSharedMotionMatcher::Update(UOGSharedMotionControllerComponent& Motion,const FOGContentId& DefinitionId,
    FName Action,FName Context,bool OwnsCurrent,bool& Started,uint64& StartedGeneration,FString& Status)
{
    Started=false; StartedGeneration=0; Status.Reset();
    auto* Library=UOGDefinitionLibrary::Get(); auto* Host=Motion.GetMotionHost();
    if (!IsInGameThread() || !Library || !Motion.GetWorld() || !DefinitionId.IsValid() || Action.IsNone() || Context.IsNone())
    { Status=TEXT("Shared motion matching requires its installed source, current native body and semantic route."); return false; }
    const uint64 Revision=FOGSharedReferenceLibrary::GetSourceRevision(Host);
    const int64 Definitions=Library->GetRevision();
    if (State && (State->Controller.Get()!=&Motion || !State->Definition.IsValid() || State->Definition->DefinitionId!=DefinitionId ||
        State->Action!=Action || State->Context!=Context || State->RigProfile!=Motion.RigProfile || State->Anatomy!=Motion.AnatomyProfile ||
        State->Outfit!=Motion.OutfitProfile || State->Capabilities!=Motion.Capabilities || !SameAliases(State->Aliases,Motion.SharedSourceBoneAliases) ||
        !SameAliases(State->SourceLengths,Motion.SharedSourceSegmentLengths) ||
        State->NativeRigRevision!=Motion.GetNativeRigRevision() || State->SourceRevision!=Revision || State->DefinitionRevision!=Definitions || !State->Part.IsValid() ||
        State->Part->GetSkeletalMeshAsset()!=State->Mesh.Get() || !State->Part->GetComponentScale().Equals(State->Scale) ||
        !Motion.RegisteredParts.IsValidIndex(State->PartIndex) || Motion.RegisteredParts[State->PartIndex].Get()!=State->Part.Get())) State.Reset();
    if (!State)
    {
        auto* Definition=Cast<UOGSharedMotionMatchingDefinition>(Library->Resolve(TEXT("motion_matching"),DefinitionId));
        if (!Definition || !Definition->ValidateDefinition(Status) || !Definition->CompatibleRigProfiles.Contains(Motion.RigProfile))
        { if (Status.IsEmpty()) Status=TEXT("The actual rig has no compatible installed motion-matching source."); return false; }
        auto Candidate=MakeShared<FState>(); Candidate->Definition=TStrongObjectPtr<UOGSharedMotionMatchingDefinition>(Definition);
        Candidate->DefinitionLease=Library->AcquireConsumer(TEXT("motion_matching"),DefinitionId,Definition,Host,Status);
        if (!Candidate->DefinitionLease) return false;
        for (int32 I=0;I<Motion.RegisteredParts.Num();++I)
        {
            auto* Part=Motion.RegisteredParts[I].Get();
            if (!Part || (!Definition->Program.ComponentTag.IsNone() && !Part->ComponentHasTag(Definition->Program.ComponentTag))) continue;
            if (Candidate->Part.IsValid()) { Status=TEXT("The source motion feature tag must identify one actual body part."); return false; }
            Candidate->Part=Part; Candidate->PartIndex=I;
        }
        if (!Candidate->Part.IsValid() || !Motion.ReferenceRigs.IsValidIndex(Candidate->PartIndex))
        { Status=TEXT("The source motion feature body is unavailable in the current physical form."); return false; }
        const auto& Actual=Motion.ReferenceRigs[Candidate->PartIndex];
        if (Actual.Mesh.Get()!=Candidate->Part->GetSkeletalMeshAsset())
        { Status=TEXT("The source motion feature rig must be rebound to the current native body."); return false; }
        const auto BoneName=[&](FName Source){return Motion.ResolvePartSourceBone(Candidate->Part.Get(),Source);};
        const int32* Root=Actual.Bones.Find(BoneName(Definition->Program.RootBone));
        if (!Root) { Status=TEXT("The actual source root bone is absent from the current rig."); return false; }
        Candidate->Rig.Root=*Root; Candidate->Rig.Reference=Actual.ReferencePose; Candidate->Rig.Parents=Actual.Parents;
        for (FName Name:Definition->Program.FeatureBones)
        {
            const int32* Bone=Actual.Bones.Find(BoneName(Name));
            if (!Bone || Candidate->Rig.Bones.Contains(*Bone))
            { Status=TEXT("The actual body cannot supply distinct source motion feature bones."); return false; }
            Candidate->Rig.Bones.Add(*Bone);
        }
        Candidate->Scale=Candidate->Part->GetComponentScale();
        if (Candidate->Scale.ContainsNaN() || Candidate->Scale.GetMin()<=SMALL_NUMBER)
        { Status=TEXT("The source body has no finite physical scale for motion measurement."); return false; }
        Candidate->Rig.PhysicalFrame=FTransform(FQuat::Identity,FVector::ZeroVector,Candidate->Scale);
        Candidate->Controller=&Motion; Candidate->Mesh=Actual.Mesh; Candidate->Action=Action; Candidate->Context=Context;
        Candidate->RigProfile=Motion.RigProfile; Candidate->Anatomy=Motion.AnatomyProfile; Candidate->Outfit=Motion.OutfitProfile;
        Candidate->Capabilities=Motion.Capabilities; Candidate->Aliases=Motion.SharedSourceBoneAliases;
        Candidate->SourceLengths=Motion.SharedSourceSegmentLengths;
        Candidate->SourceRevision=Revision; Candidate->DefinitionRevision=Definitions; Candidate->NativeRigRevision=Motion.GetNativeRigRevision();
        for (const auto& Entry:FOGSharedReferenceLibrary::Find(Action,Context,Motion.RigProfile,Motion.AnatomyProfile,Motion.Capabilities,1,NAME_None,Host))
            if (!Entry.bUsesRootMotion && !Entry.bContainsMatureContent && Entry.AuthoredSceneId.IsNone() &&
                Entry.ContactSeconds<0 && Entry.ContactNotify.IsNone() && !Entry.bNaturalCompletionContact)
                Candidate->Candidates.AddUnique(Entry.SourceClipId);
        Candidate->Candidates.Sort([](FName A,FName B){return A.LexicalLess(B);});
        if (Candidate->Candidates.IsEmpty()) Candidate->Failure=TEXT("No installed original motion can enter this non-contact automatic pose search.");
        State=MoveTemp(Candidate);
    }
    const auto CurrentState=State; auto& S=*CurrentState;
    if (!S.Failure.IsEmpty()) { Status=S.Failure; return false; }
    if (!S.DefinitionLease || !S.DefinitionLease->ValidateResidency(Status)) { State.Reset(); return false; }
    for (const auto& Source:S.SourceLeases) if (!Source || !Source->ValidateResidency(Status)) { State.Reset(); return false; }
    const auto& Program=S.Definition->Program;
    if (S.NextCandidate<S.Candidates.Num())
    {
        // Stage at most one original clip acquisition per native update. The
        // shared decoder/cache retains the original packet, not a copied bank.
        FOGSharedMotionEntry Entry; TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe> Clip;
        TArray<TArray<FOGReferenceBoneConnection>> Mappings; TArray<TUniquePtr<FOGDefinitionConsumerLease>> Leases;
        FString Error;
        const auto Ready=FOGSharedPacket::Prepare(S.Candidates[S.NextCandidate],Host,Motion.GetWorld(),S.Stream,Error);
        if (Ready==EOGOriginalPreparation::Waiting)
        { Status=TEXT("Loading the original movement samples for pose matching."); return true; }
        if (State!=CurrentState || S.SourceRevision!=FOGSharedReferenceLibrary::GetSourceRevision(Host) ||
            S.NativeRigRevision!=Motion.GetNativeRigRevision()) { State.Reset(); return false; }
        if (Ready==EOGOriginalPreparation::Resident &&
            Motion.FindReference(Action,Context,1,NAME_None,Entry,Clip,Mappings,Error,S.Candidates[S.NextCandidate],NAME_None,&Leases) &&
            Clip && Clip->Duration>0 && Clip->Rate>0 && Mappings.IsValidIndex(S.PartIndex) &&
            Mappings[S.PartIndex].ContainsByPredicate([](const auto& C){return !C.bExcluded;}) && !Entry.bUsesRootMotion &&
            !Entry.bContainsMatureContent && Entry.AuthoredSceneId.IsNone() && Entry.ContactSeconds<0 && Entry.ContactNotify.IsNone() && !Entry.bNaturalCompletionContact)
        {
            FOGSharedMotionSearchSource Source; Source.Clip=MoveTemp(Clip); Source.Mapping=MoveTemp(Mappings[S.PartIndex]);
            Source.bLoop=Entry.bLoop; Source.PlayRate=Entry.PlayRate; Source.TravelSpeed=Entry.MovementSpeedCmPerSecond;
            S.Sources.Add(MoveTemp(Source)); S.Entries.Add(MoveTemp(Entry));
            for (auto& Lease:Leases) S.SourceLeases.Add(MoveTemp(Lease));
        }
        S.Stream.Reset(); ++S.NextCandidate;
        Status=TEXT("Preparing matching from the installed original performances."); return true;
    }
    if (!S.Index)
    {
        if (S.Sources.IsEmpty()) { S.Failure=TEXT("No whole-body compatible source performance remains available for motion matching."); Status=S.Failure; return false; }
        if (!S.Job)
        {
            auto Job=MakeShared<FIndexJob,ESPMode::ThreadSafe>(); auto Cancellation=Job->Cancellation;
            Job->Future=Async(EAsyncExecution::ThreadPool,[Program,Rig=S.Rig,Sources=S.Sources,Cancellation]() mutable
            {
                FIndexResult Result;
                Result.bSucceeded=FOGSharedMotionSearch::Build(Program,Rig,Sources,Result.Index,Result.Error,Cancellation.Get()); return Result;
            });
            S.Job=MoveTemp(Job);
        }
        if (!S.Job->Future.IsReady()) { Status=TEXT("Measuring original motion poses and trajectories."); return true; }
        auto Result=S.Job->Future.Get(); S.Job.Reset();
        if (!Result.bSucceeded) { S.Failure=Result.Error; Status=S.Failure; return false; }
        S.Index=MakeUnique<FOGSharedMotionSearchIndex>(MoveTemp(Result.Index));
    }
    auto* Part=S.Part.Get(); const double Now=Motion.GetWorld()->GetTimeSeconds();
    const auto* Actor=Motion.GetOwner();
    if (!Part || !IsValid(Actor) || !Actor->GetRootComponent() || !Actor->GetRootComponent()->IsRegistered() || !FMath::IsFinite(Now))
    { Status=TEXT("Motion matching needs actual native body and movement observations."); ResetObservation(); return false; }
    const FVector Location=Actor->GetActorLocation();
    const auto* Character=Cast<ACharacter>(Actor);
    const bool HasNativeVelocity=Character && Character->GetCharacterMovement();
    TArray<FTransform> Current;
    if (!Motion.ReadActualNativePose(Part,Current) || Current.Num()!=S.Rig.Reference.Num() || !Location.IsFinite())
    { Status=TEXT("The actual body pose is not available for motion matching."); ResetObservation(); return false; }
    if (S.PreviousPose.IsEmpty() || Now<=S.ObservedAt)
    {
        S.PreviousPose=MoveTemp(Current); S.PreviousActorLocation=Location; S.ObservedAt=Now;
        S.PreviousVelocity=HasNativeVelocity?Character->GetVelocity():FVector::ZeroVector;
        S.bHasVelocityObservation=HasNativeVelocity && S.PreviousVelocity.IsFinite(); return true;
    }
    const double Delta=Now-S.ObservedAt; auto QueryRig=S.Rig; QueryRig.PhysicalFrame=Part->GetComponentTransform();
    const FVector Velocity=HasNativeVelocity?Character->GetVelocity():(Location-S.PreviousActorLocation)/Delta;
    if (!Velocity.IsFinite()) { ResetObservation(); return false; }
    if (!S.bHasVelocityObservation)
    {
        S.PreviousPose=MoveTemp(Current); S.PreviousVelocity=Velocity; S.PreviousActorLocation=Location;
        S.ObservedAt=Now; S.bHasVelocityObservation=true; return true;
    }
    const FVector Acceleration=(Velocity-S.PreviousVelocity)/Delta;
    TArray<double> Query;
    const bool Observed=FOGSharedMotionSearch::NativeFeatures(Program,QueryRig,Current,S.PreviousPose,Delta,Velocity,Acceleration,
        Actor->GetActorForwardVector(),Query,Status);
    S.PreviousPose=MoveTemp(Current); S.PreviousVelocity=Velocity; S.PreviousActorLocation=Location; S.ObservedAt=Now;
    if (!Observed) return false;
    if (OwnsCurrent && Now-S.SearchedAt<Program.SearchIntervalSeconds) return true;
    S.SearchedAt=Now;
    int32 Best=INDEX_NONE; double Cost=0;
    if (!FOGSharedMotionSearch::Nearest(*S.Index,Query,Best,Cost,Status) || !S.Index->Rows.IsValidIndex(Best)) return false;
    const auto& Row=S.Index->Rows[Best];
    if (!S.Entries.IsValidIndex(Row.Source)) { Status=TEXT("The matched source sample lost its original performance."); return false; }
    if (OwnsCurrent)
    {
        if (Now-S.SwitchedAt<Program.MinimumSwitchIntervalSeconds) return true;
        const int32 Continuing=S.Entries.IndexOfByPredicate([&](const auto& E){return E.SourceClipId==Motion.CurrentSourceClipId;});
        if (Continuing!=INDEX_NONE)
        {
            const auto& Source=S.Sources[Continuing]; double Seconds=Motion.GetSourcePlaybackSeconds();
            if (Source.bLoop) Seconds=FMath::Fmod(Seconds,static_cast<double>(Source.Clip->Duration));
            else Seconds=FMath::Min(Seconds,static_cast<double>(Source.Clip->Duration));
            TArray<double> Continuation; double ExistingCost=0;
            if (!FOGSharedMotionSearch::SourceFeatures(Program,S.Rig,Source,Seconds,Continuation,Status) ||
                !FOGSharedMotionSearch::Cost(*S.Index,Query,Continuation,ExistingCost,Status)) return false;
            if (Cost>=ExistingCost*(1.0-Program.MinimumImprovementRatio)) return true;
        }
    }
    const auto& Entry=S.Entries[Row.Source];
    if (!Motion.PlayMatchedReference(Action,Context,Entry.SourceClipId,Row.Seconds,Program.TransitionSeconds))
    { Status=TEXT("The selected original source phase could not start on the complete current body."); return false; }
    Started=true; StartedGeneration=Motion.GetPlaybackGeneration(); S.SwitchedAt=Now; return true;
}
