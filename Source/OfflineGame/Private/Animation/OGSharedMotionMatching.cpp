#include "Animation/OGSharedMotionMatching.h"
#include "Animation/OGSharedPacket.h"
#include "Animation/OGSharedMotionIndexBuilder.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "HAL/PlatformMemory.h"
#include "Runtime/OGPackageReportManagementRecords.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Async/Async.h"

namespace
{
using FBuildingPtr=TSharedPtr<FOGSharedMotionIndexBuilder,ESPMode::ThreadSafe>;
struct FIndexResult
{
    FBuildingPtr Builder;
    FOGSharedMotionSearchIndex Index;
    FString Error;
    bool bSucceeded=false;
};
struct FMeasuredPerformance
{
    FOGSharedMotionSelection Identity;
    FString PayloadDigest;
    bool bLoop=false;
    double PlayRate=0,TravelSpeed=0;
};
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
    TSet<FString> SourceClosures;
    TWeakObjectPtr<UOGSharedMotionControllerComponent> Controller;
    TWeakObjectPtr<USkeletalMeshComponent> Part;
    TWeakObjectPtr<USkeletalMesh> Mesh;
    FName Action,Context,RigProfile,Anatomy,Outfit;
    TArray<FName> Capabilities,Candidates;
    TMap<FName,FName> Aliases;
    TMap<FName,double> SourceLengths;
    FOGSharedMotionSearchRig Rig;
    TArray<FMeasuredPerformance> Entries;
    FBuildingPtr Builder;
    TSharedPtr<FIndexJob,ESPMode::ThreadSafe> Job;
    TSharedPtr<FOGSharedReferenceStream> Stream;
    TUniquePtr<FOGSharedMotionSearchIndex> Index;
    int32 NextCandidate=0,PartIndex=INDEX_NONE,PendingWinner=INDEX_NONE;
    uint64 SourceRevision=0,NativeRigRevision=0;
    int64 DefinitionRevision=-1;
    FVector Scale=FVector::OneVector,PreviousVelocity=FVector::ZeroVector,PreviousActorLocation=FVector::ZeroVector;
    bool bHasVelocityObservation=false;
    TArray<FTransform> PreviousPose;
    double ObservedAt=0,SearchedAt=-MAX_dbl,SwitchedAt=-MAX_dbl;
    FString Failure;
    ~FState() { if (Job) *Job->Cancellation=true; }
    // Keep every distinct live publication closure, not two package handles
    // per frame source. This only governs derived index residency. Playing
    // the winner still requires fresh exact route and clip authorization.
    bool Retain(TArray<TUniquePtr<FOGDefinitionConsumerLease>>& Leases,FString& Error)
    {
        for (auto& Lease:Leases)
        {
            TArray<FOGContentPackageRecord> Closure;
            if (!Lease || !Lease->DescribeClosure(Closure,Error)) return false;
            if (Closure.IsEmpty()) continue; // embedded in this source revision
            FString Key;
            for (const auto& Record:Closure)
            {
                const FString Package=Record.PackageId.ToString();
                Key+=LexToString(Package.Len())+TEXT(":")+Package+TEXT(":")+LexToString(Record.Version)+
                    TEXT(":")+LexToString(Record.ContentHash.Len())+TEXT(":")+Record.ContentHash;
            }
            if (!SourceClosures.Contains(Key))
            { SourceClosures.Add(MoveTemp(Key)); SourceLeases.Add(MoveTemp(Lease)); }
        }
        return true;
    }
    bool Reject(const FString& Reason,FString& Status)
    {
        if (Job) *Job->Cancellation=true;
        Job.Reset(); Stream.Reset(); Builder.Reset(); Index.Reset();
        Entries.Reset(); SourceLeases.Reset(); SourceClosures.Reset();
        Failure=Reason.IsEmpty()?TEXT("The complete measured pose index cannot currently be used."):Reason;
        Status=Failure; return false;
    }
};

FOGSharedMotionMatcher::FOGSharedMotionMatcher()=default;
FOGSharedMotionMatcher::~FOGSharedMotionMatcher()=default;
void FOGSharedMotionMatcher::ResetObservation()
{
    if (State)
    {
        State->Stream.Reset(); State->PendingWinner=INDEX_NONE;
        State->PreviousPose.Reset(); State->ObservedAt=0; State->bHasVelocityObservation=false;
    }
}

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
    if (S.Job)
    {
        if (!S.Job->Future.IsReady()) { Status=TEXT("Measuring original motion poses and trajectories."); return true; }
        auto Result=S.Job->Future.Get(); S.Job.Reset();
        if (!Result.bSucceeded) return S.Reject(Result.Error,Status);
        if (Result.Builder) S.Builder=MoveTemp(Result.Builder);
        else S.Index=MakeUnique<FOGSharedMotionSearchIndex>(MoveTemp(Result.Index));
    }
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
        if (State!=CurrentState) return false;
        if (S.SourceRevision!=FOGSharedReferenceLibrary::GetSourceRevision(Host) ||
            S.NativeRigRevision!=Motion.GetNativeRigRevision()) { State.Reset(); return false; }
        if (Ready!=EOGOriginalPreparation::Resident) return S.Reject(Error,Status);
        if (Motion.FindReference(Action,Context,1,NAME_None,Entry,Clip,Mappings,Error,S.Candidates[S.NextCandidate],NAME_None,&Leases) &&
            Clip && Clip->Duration>0 && Clip->Rate>0 && Mappings.IsValidIndex(S.PartIndex) &&
            Mappings[S.PartIndex].ContainsByPredicate([](const auto& C){return !C.bExcluded;}) && !Entry.bUsesRootMotion &&
            !Entry.bContainsMatureContent && Entry.AuthoredSceneId.IsNone() && Entry.ContactSeconds<0 && Entry.ContactNotify.IsNone() && !Entry.bNaturalCompletionContact)
        {
            FMeasuredPerformance Measured;
            Measured.Identity=FOGSharedMotionSelection::Reference(Entry,*Clip);
            if (!Measured.Identity.IsSet() || !S.Retain(Leases,Error)) return S.Reject(Error,Status);
            Measured.PayloadDigest=Clip->PayloadDigest;
            Measured.bLoop=Entry.bLoop; Measured.PlayRate=Entry.PlayRate;
            Measured.TravelSpeed=Entry.MovementSpeedCmPerSecond;
            const int32 At=S.Entries.Add(MoveTemp(Measured));
            FOGSharedMotionSearchSource Source; Source.Clip=MoveTemp(Clip); Source.Mapping=MoveTemp(Mappings[S.PartIndex]);
            Source.bLoop=Entry.bLoop; Source.PlayRate=Entry.PlayRate; Source.TravelSpeed=Entry.MovementSpeedCmPerSecond;
            const auto Memory=FPlatformMemory::GetStats();
            if (!S.Builder)
            {
                auto Effective=Program;
                Effective.MaximumIndexBytes=FMath::Min(Program.MaximumIndexBytes,static_cast<int64>(Memory.AvailablePhysical/8));
                S.Builder=MakeShared<FOGSharedMotionIndexBuilder,ESPMode::ThreadSafe>(Effective,S.Rig);
            }
            // Only the current measured performance is pinned by the worker.
            // The complete normalized index remains invisible until Finish.
            const int64 Allowance=static_cast<int64>(Memory.AvailablePhysical/8);
            auto Job=MakeShared<FIndexJob,ESPMode::ThreadSafe>();
            Job->Future=Async(EAsyncExecution::ThreadPool,[Builder=MoveTemp(S.Builder),Source=MoveTemp(Source),
                At,Allowance,Cancel=Job->Cancellation]() mutable
            {
                FIndexResult Result;
                Result.bSucceeded=Builder->Append(Source,At,Result.Error,Cancel.Get(),Allowance);
                if (Result.bSucceeded) Result.Builder=MoveTemp(Builder);
                return Result;
            });
            S.Job=MoveTemp(Job);
        }
        S.Stream.Reset(); ++S.NextCandidate;
        Status=TEXT("Preparing matching from the installed original performances."); return true;
    }
    if (!S.Index)
    {
        if (!S.Builder || S.Entries.IsEmpty())
            return S.Reject(TEXT("No whole-body compatible source performance remains available for motion matching."),Status);
        auto Job=MakeShared<FIndexJob,ESPMode::ThreadSafe>();
        Job->Future=Async(EAsyncExecution::ThreadPool,[Builder=MoveTemp(S.Builder),Cancel=Job->Cancellation]() mutable
        {
            FIndexResult Result;
            Result.bSucceeded=MoveTemp(*Builder).Finish(Result.Index,Result.Error,Cancel.Get());
            return Result;
        });
        S.Job=MoveTemp(Job); Status=TEXT("Normalizing the complete set of measured movement poses."); return true;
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
    const uint64 ObservedGeneration=Motion.GetPlaybackGeneration();
    const bool bRequested=S.PendingWinner!=INDEX_NONE;
    if (bRequested)
    {
        if (!S.Entries.IsValidIndex(S.PendingWinner))
            return S.Reject(TEXT("The pending movement source is no longer in the measured index."),Status);
        FString Error;
        const auto Ready=FOGSharedPacket::Prepare(S.Entries[S.PendingWinner].Identity.Clip,Host,Motion.GetWorld(),S.Stream,Error);
        if (Ready==EOGOriginalPreparation::Waiting)
        { Status=TEXT("Reopening the selected original movement."); return true; }
        if (Ready!=EOGOriginalPreparation::Resident) return S.Reject(Error,Status);
        S.PendingWinner=INDEX_NONE; S.Stream.Reset();
        // Even a successfully reopened source is not a switch decision.
        // Search again against this frame's velocity, pose and current cost.
    }
    if (OwnsCurrent && !bRequested && Now-S.SearchedAt<Program.SearchIntervalSeconds) return true;
    S.SearchedAt=Now;
    int32 Best=INDEX_NONE; double Cost=0;
    if (!FOGSharedMotionSearch::Nearest(*S.Index,Query,Best,Cost,Status) || !S.Index->Rows.IsValidIndex(Best)) return false;
    const auto& Row=S.Index->Rows[Best];
    if (!S.Entries.IsValidIndex(Row.Source)) { Status=TEXT("The matched source sample lost its original performance."); return false; }
    if (OwnsCurrent)
    {
        if (Now-S.SwitchedAt<Program.MinimumSwitchIntervalSeconds) return true;
        const int32 Continuing=S.Entries.IndexOfByPredicate([&](const auto& E){return E.Identity.Clip==Motion.CurrentSourceClipId;});
        if (Continuing!=INDEX_NONE && Motion.ReferenceClip)
        {
            const auto& Measured=S.Entries[Continuing];
            if (Motion.ReferenceClip->Id!=Measured.Identity.Clip || Motion.ReferenceClip->PayloadDigest!=Measured.PayloadDigest ||
                !Motion.ReferenceMappings.IsValidIndex(S.PartIndex))
                return S.Reject(TEXT("The active native performance no longer corresponds to the measured source."),Status);
            FOGSharedMotionSearchSource Source; Source.Clip=Motion.ReferenceClip;
            Source.Mapping=Motion.ReferenceMappings[S.PartIndex];
            Source.bLoop=Measured.bLoop; Source.PlayRate=Measured.PlayRate; Source.TravelSpeed=Measured.TravelSpeed;
            double Seconds=Motion.GetSourcePlaybackSeconds();
            if (Source.bLoop) Seconds=FMath::Fmod(Seconds,static_cast<double>(Source.Clip->Duration));
            else Seconds=FMath::Min(Seconds,static_cast<double>(Source.Clip->Duration));
            TArray<double> Continuation; double ExistingCost=0;
            if (!FOGSharedMotionSearch::SourceFeatures(Program,S.Rig,Source,Seconds,Continuation,Status) ||
                !FOGSharedMotionSearch::Cost(*S.Index,Query,Continuation,ExistingCost,Status)) return false;
            if (Cost>=ExistingCost*(1.0-Program.MinimumImprovementRatio)) return true;
        }
    }
    const auto& Entry=S.Entries[Row.Source];
    FString Error;
    const auto Ready=FOGSharedPacket::Prepare(Entry.Identity.Clip,Host,Motion.GetWorld(),S.Stream,Error);
    if (Ready==EOGOriginalPreparation::Waiting)
    { S.PendingWinner=Row.Source; Status=TEXT("Preparing the selected original movement."); return true; }
    if (Ready!=EOGOriginalPreparation::Resident) return S.Reject(Error,Status);
    if (State!=CurrentState || Motion.GetPlaybackGeneration()!=ObservedGeneration ||
        S.NativeRigRevision!=Motion.GetNativeRigRevision() || S.SourceRevision!=FOGSharedReferenceLibrary::GetSourceRevision(Host))
    { S.Stream.Reset(); return false; }
    const bool Applied=Motion.PlayMatchedReference(Action,Context,Entry.Identity,Row.Seconds,Program.TransitionSeconds);
    S.Stream.Reset();
    if (!Applied)
    { Status=TEXT("The selected original source phase could not start on the complete current body."); return false; }
    Started=true; StartedGeneration=Motion.GetPlaybackGeneration(); S.SwitchedAt=Now; return true;
}
