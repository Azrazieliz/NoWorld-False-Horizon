#include "Animation/OGSharedMotionControllerComponent.h"
#include "Animation/OGSharedPacket.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Animation/OGSharedPoseAdaptation.h"
#include "Misc/SecureHash.h"

#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Animation/AnimationAsset.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/OGSharedReferenceAnimInstance.h"
#include "Animation/OGSharedCookedMotionAnimInstance.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGGameCoreSubsystem.h"

namespace
{
UOGSharedCookedMotionAnimInstance* CookedNode(const UOGSharedMotionControllerComponent& Motion,USkeletalMeshComponent* Part)
{
    auto* Node=Part?Cast<UOGSharedCookedMotionAnimInstance>(Part->GetAnimInstance()):nullptr;
    return Node && Node->OwnsSharedMotion(&Motion,Motion.GetPlaybackGeneration())?Node:nullptr;
}
bool IsPortablePresentation(const FOGSharedMotionEntry& Entry)
{
    return !Entry.GameplayAction.IsNone() && !Entry.SourceClipId.IsNone() && Entry.RequiredParticipants==1 &&
        Entry.SceneRole.IsNone() && Entry.AuthoredSceneId.IsNone() && !Entry.bContainsMatureContent &&
        !Entry.bUsesRootMotion && Entry.ContactSeconds<0 && Entry.ContactNotify.IsNone() && !Entry.bNaturalCompletionContact;
}
// Original melee/sword clips frequently have no authored Unity contact notify.
// Their only valid no-timestamp alternative is measured physical collision
// from the actual animated source hand/weapon on the actual World target.
// Never extend this rule to reactions, defense, ranged shots or spells.
bool IsOriginalPhysicalMeleeAction(FName Action)
{
    const FString Name=Action.ToString();
    return Name.StartsWith(TEXT("Combat.Melee.")) ||
           Name.StartsWith(TEXT("Combat.Sword."));
}
bool HasActualMeleeContactBone(const TArray<TObjectPtr<USkeletalMeshComponent>>& Parts)
{
    static const FName Candidates[]={
        TEXT("cf_J_Hand_R"),TEXT("cf_J_Hand_L"),
        TEXT("hand_r"),TEXT("hand_l"),
        TEXT("RightHand"),TEXT("LeftHand"),
        TEXT("Hand_R"),TEXT("Hand_L")};
    for(const USkeletalMeshComponent* Mesh:Parts)
        if(Mesh && Mesh->GetSkeletalMeshAsset())
            for(FName Bone:Candidates)
                if(Mesh->GetBoneIndex(Bone)!=INDEX_NONE)
                    return true;
    return false;
}
}


bool UOGSharedMotionControllerComponent::BindCanonicalCharacter(const FOGContentId& IdentityId)
{
    // A live actor/controller belongs to one canonical character, not to each
    // Version or wardrobe. Reject cross-identity reuse without touching its
    // active playback, native meshes or owned gameplay state.
    if (!IdentityId.IsValid() ||
        (BoundCharacterIdentity.IsValid() && BoundCharacterIdentity != IdentityId))
        return false;
    if (!BoundCharacterIdentity.IsValid())
        LastPresentationSourceByAction.Reset();
    BoundCharacterIdentity = IdentityId;
    return true;
}

UOGSharedMotionControllerComponent::UOGSharedMotionControllerComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
    PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

bool UOGSharedMotionControllerComponent::HaveIdenticalReferencePose(
    const USkeletalMeshComponent* A, const USkeletalMeshComponent* B)
{
    const USkeletalMesh* AMesh = A ? A->GetSkeletalMeshAsset() : nullptr;
    const USkeletalMesh* BMesh = B ? B->GetSkeletalMeshAsset() : nullptr;
    if (!AMesh || !BMesh) return false;
    const FReferenceSkeleton& ARig = AMesh->GetRefSkeleton();
    const FReferenceSkeleton& BRig = BMesh->GetRefSkeleton();
    if (ARig.GetNum() == 0 || ARig.GetNum() != BRig.GetNum()) return false;
    for (int32 Index = 0; Index < ARig.GetNum(); ++Index)
    {
        if (ARig.GetBoneName(Index) != BRig.GetBoneName(Index) ||
            ARig.GetParentIndex(Index) != BRig.GetParentIndex(Index) ||
            !ARig.GetRefBonePose()[Index].Equals(BRig.GetRefBonePose()[Index], 0.0001f))
            return false;
    }
    return true;
}

bool UOGSharedMotionControllerComponent::ConfigurePartSourceRig(USkeletalMeshComponent* Part,
    const TMap<FName,FName>& Aliases,const TMap<FName,double>& Lengths,const TArray<FName>& Excluded,FString& Error)
{
    if (!IsInGameThread() || !RegisteredParts.IsEmpty() || bPlaying || !IsValid(Part) || Part->GetOwner()!=GetOwner() ||
        !Part->GetSkeletalMeshAsset() || HasPartSourceRig(Part))
    { Error=TEXT("Part rig authority requires an unbound staged native component."); return false; }
    FOGReferenceRigAdapter Adapter;
    if (!Adapter.Bind(Part,Error)) return false;
    TSet<FName> Targets,Omitted;
    for (FName Name:Excluded)
    {
        if (Name.IsNone() || Omitted.Contains(Name) || Aliases.Contains(Name) || Lengths.Contains(Name))
        { Error=TEXT("Conflicting or duplicate authored track omission."); return false; }
        Omitted.Add(Name);
    }
    for (const auto& Pair:Aliases)
    {
        if (Pair.Key.IsNone() || Pair.Value.IsNone() || Targets.Contains(Pair.Value) || !Adapter.Bones.Contains(Pair.Value))
        { Error=TEXT("Part source alias does not identify a distinct native joint."); return false; }
        Targets.Add(Pair.Value);
    }
    for (const auto& Pair:Lengths)
    {
        const auto* Alias=Aliases.Find(Pair.Key); const auto* Bone=Alias?Adapter.Bones.Find(*Alias):nullptr;
        if (!Bone || Adapter.Parents[*Bone]==INDEX_NONE || !FMath::IsFinite(Pair.Value) || Pair.Value<=SMALL_NUMBER ||
            Adapter.ReferencePose[*Bone].GetTranslation().Size()<=SMALL_NUMBER)
        { Error=TEXT("Part translation adaptation needs measured non-root joints."); return false; }
    }
    FPartSourceRig Rig; Rig.Aliases=Aliases; Rig.Lengths=Lengths; Rig.Excluded=Excluded; Rig.Mesh=Part->GetSkeletalMeshAsset();
    PartSourceRigs.Add(Part,MoveTemp(Rig)); return true;
}
const TMap<FName,FName>& UOGSharedMotionControllerComponent::PartSourceAliases(const USkeletalMeshComponent* Part) const
{ if (const auto* Rig=PartSourceRigs.Find(TWeakObjectPtr<USkeletalMeshComponent>(const_cast<USkeletalMeshComponent*>(Part)))) return Rig->Aliases; return SharedSourceBoneAliases; }
const TMap<FName,double>& UOGSharedMotionControllerComponent::PartSourceLengths(const USkeletalMeshComponent* Part) const
{ if (const auto* Rig=PartSourceRigs.Find(TWeakObjectPtr<USkeletalMeshComponent>(const_cast<USkeletalMeshComponent*>(Part)))) return Rig->Lengths; return SharedSourceSegmentLengths; }
const TArray<FName>* UOGSharedMotionControllerComponent::PartExcludedTracks(const USkeletalMeshComponent* Part) const
{ if (const auto* Rig=PartSourceRigs.Find(TWeakObjectPtr<USkeletalMeshComponent>(const_cast<USkeletalMeshComponent*>(Part)))) return &Rig->Excluded; return nullptr; }
bool UOGSharedMotionControllerComponent::HasPartSourceRig(const USkeletalMeshComponent* Part) const
{ return PartSourceRigs.Contains(TWeakObjectPtr<USkeletalMeshComponent>(const_cast<USkeletalMeshComponent*>(Part))); }
FName UOGSharedMotionControllerComponent::ResolvePartSourceBone(const USkeletalMeshComponent* Part,FName Source) const
{
    if (const auto* Excluded=PartExcludedTracks(Part); Excluded && Excluded->Contains(Source)) return NAME_None;
    if (const auto* Alias=PartSourceAliases(Part).Find(Source)) return *Alias;
    return Source;
}

bool UOGSharedMotionControllerComponent::RegisterNativeParts(
    const TArray<USkeletalMeshComponent*>& Parts)
{
    if (bAppearanceRetired || Parts.IsEmpty() || RigProfile.IsNone()) return false;
    TArray<TObjectPtr<USkeletalMeshComponent>> Verified;
    TSet<USkeletalMeshComponent*> Unique;
    for (USkeletalMeshComponent* Part : Parts)
    {
        if (!Part || Part->GetOwner() != GetOwner() || Unique.Contains(Part) ||
            !Part->GetSkeletalMeshAsset() || !Part->GetSkeletalMeshAsset()->GetSkeleton())
            return false;
        Unique.Add(Part);
        Verified.Add(Part);
    }
    TArray<FOGReferenceRigAdapter> Adapters;
    for (USkeletalMeshComponent* Part : Parts)
    {
        FOGReferenceRigAdapter Adapter; FString Error;
        if (!Adapter.Bind(Part, Error)) return false;
        if (const auto* Authored=PartSourceRigs.Find(TWeakObjectPtr<USkeletalMeshComponent>(const_cast<USkeletalMeshComponent*>(Part))); Authored && Authored->Mesh.Get()!=Part->GetSkeletalMeshAsset()) return false;
        for (const auto& Pair:PartSourceLengths(Part))
        {
            const FName* Alias=PartSourceAliases(Part).Find(Pair.Key);
            const int32* Index=Alias?Adapter.Bones.Find(*Alias):nullptr;
            if (!Index || Adapter.Parents[*Index]==INDEX_NONE || !FMath::IsFinite(Pair.Value) || Pair.Value<=SMALL_NUMBER ||
                Adapter.ReferencePose[*Index].GetTranslation().Size()<=SMALL_NUMBER) return false;
        }
        Adapters.Add(MoveTemp(Adapter));
    }
    StopAction();
    RestoreMorphBaselines();
    PartMorphLayers.Reset();
    for (USkeletalMeshComponent* Previous : RegisteredParts)
        if (Previous) Previous->RemoveTickPrerequisiteComponent(this);
    RegisteredParts = MoveTemp(Verified);
    ReferenceRigs = MoveTemp(Adapters);
    for (auto It=PartSourceRigs.CreateIterator();It;++It)
        if (!It.Key().IsValid() || !Parts.ContainsByPredicate([&](const USkeletalMeshComponent* P){return P==It.Key().Get();})) It.RemoveCurrent();
    ++NativeRigRevision;
    for (USkeletalMeshComponent* Part : RegisteredParts) Part->AddTickPrerequisiteComponent(this);
    ApplyMorphOverlays();
    return true;
}

bool UOGSharedMotionControllerComponent::BindNativeRigAndParts(
    FName InRig, FName InAnatomy, FName InOutfit,
    const TArray<FName>& InCapabilities,
    const TArray<USkeletalMeshComponent*>& InParts)
{
    if (InRig.IsNone() || InAnatomy.IsNone() || InOutfit.IsNone() ||
        InParts.IsEmpty())
        return false;

    const FName OldRig = RigProfile;
    const FName OldAnatomy = AnatomyProfile;
    const TArray<FName> OldCapabilities = Capabilities;
    RigProfile = InRig;
    AnatomyProfile = InAnatomy;
    Capabilities = InCapabilities;
    if (!RegisterNativeParts(InParts))
    {
        RigProfile = OldRig;
        AnatomyProfile = OldAnatomy;
        Capabilities = OldCapabilities;
        return false;
    }
    SetCurrentOutfit(InOutfit);
    return true;
}

void UOGSharedMotionControllerComponent::SetCurrentOutfit(FName InOutfitProfile)
{
    if (InOutfitProfile != OutfitProfile)
    {
        StopAction();
        OutfitProfile = InOutfitProfile;
    }
}

FOGOptionalPackageHost* UOGSharedMotionControllerComponent::GetMotionHost() const
{
    auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    return Core?Core->GetOptionalPackageHost():nullptr;
}
const UOGSharedMotionLibrary* UOGSharedMotionControllerComponent::ResolveExplicitLibrary(
    TUniquePtr<FOGDefinitionConsumerLease>& Lease) const
{
    Lease.Reset();
    if (SharedLibrary.IsNull()) return nullptr;
    FString Error;
    auto* Host=GetMotionHost();
    const auto Path=SharedLibrary.ToSoftObjectPath();
    if (NativeAssetAuthority && NativeAssetAuthority->ValidateAsset(Path,Error))
        Lease=NativeAssetAuthority->Duplicate(Error);
    else if (auto* Definitions=UOGDefinitionLibrary::Get(); Definitions && SharedLibrary.Get())
        Lease=Definitions->AcquireAssetConsumer(SharedLibrary.Get(),Host,Error,true);
    else Lease=FOGDefinitionConsumerLease::ForBase(Host,Path,Error);
    if (!Lease || !Lease->ValidateAsset(Path,Error)) return nullptr;
    auto* Loaded=SharedLibrary.LoadSynchronous();
    if (!Loaded || Loaded->GetPathName()!=Path.ToString()) { Lease.Reset(); return nullptr; }
    return Loaded;
}
void UOGSharedMotionControllerComponent::ObserveMotionLifetime()
{
    auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    if (MotionCore.Get()==Core) return;
    ReleaseMotionLifetime();
    MotionCore=Core;
    if (Core) Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::HandleCanonicalRuntimeReleasing);
}
void UOGSharedMotionControllerComponent::ReleaseMotionLifetime()
{
    if (auto* Core=MotionCore.Get()) Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    MotionCore.Reset();
}
void UOGSharedMotionControllerComponent::HandleCanonicalRuntimeReleasing()
{
    StopAction();
    NativeAssetAuthority=nullptr;
    ReleaseMotionLifetime();
}
bool UOGSharedMotionControllerComponent::ResolveForPart(
    const UOGSharedMotionLibrary* Library, USkeletalMeshComponent* Part,
    FName Action, FName Context, bool bAuthorizedAdult,
    int32 ParticipantCount, FName ParticipantRole,
    UAnimSequence*& OutSequence, FOGSharedMotionEntry& OutEntry,
    TUniquePtr<FOGDefinitionConsumerLease>& OutLease,
    FName RequiredSourceClip, TOptional<bool> RootPolicy) const
{
    OutSequence = nullptr;
    OutEntry = FOGSharedMotionEntry();
    OutLease.Reset();
    if (!Part) return false;
    TArray<TObjectPtr<USkeletalMeshComponent>> SearchParts;
    if (bUseIdenticalTopologyLeaderPose)
        SearchParts = RegisteredParts;
    else SearchParts.Add(Part);
    const FOGSharedMotionEntry* Selected=nullptr;
    const auto Authorize=[&](const UOGSharedMotionLibrary* Source,const FOGSharedMotionEntry& Entry)
    {
        OutLease.Reset();
        if (Entry.bUsesRootMotion &&
            !(RootPolicy.Get(bPermitAuthoritativeRootMotion) && GetOwner() &&
              GetOwner()->HasAuthority() && Cast<ACharacter>(GetOwner()))) return false;
        FString Error;
        OutLease=FOGSharedMotionResolver::AcquireEntryLease(Source,Entry,GetMotionHost(),Error,NativeAssetAuthority);
        return OutLease.IsValid();
    };
    OutSequence = FOGSharedMotionResolver::Resolve(
        Library, Action, RigProfile, AnatomyProfile, OutfitProfile,
        Context, Capabilities, SearchParts, bAuthorizedAdult,
        ParticipantCount, &Selected, ParticipantRole, RequiredSourceClip, Authorize);
    if (!OutSequence)
    {
        OutLease.Reset();
        const auto* Global=FOGSharedMotionResolver::GetInstalledLibrary();
        if (Library!=Global) OutSequence=FOGSharedMotionResolver::Resolve(Global,Action,RigProfile,AnatomyProfile,OutfitProfile,
            Context,Capabilities,SearchParts,bAuthorizedAdult,ParticipantCount,&Selected,ParticipantRole,RequiredSourceClip,Authorize);
    }
    if (!OutSequence || !Selected || !OutLease || !OutSequence->GetSkeleton())
    { OutLease.Reset(); return false; }
    OutEntry=*Selected;
    return true;
}

bool UOGSharedMotionControllerComponent::CanPlayAction(
    FName GameplayAction, FName Context, bool bAdultContextAuthorized,
    int32 ParticipantCount, FName ParticipantRole) const
{
    return CanPlayResolvedAction(GameplayAction, Context, bAdultContextAuthorized,
        ParticipantCount, ParticipantRole, NAME_None);
}

bool UOGSharedMotionControllerComponent::CanResolveTurnContactAction(FName Action) const
{
    // Reuse the exact shared source/skeleton resolver; never generate damage.
    if (bAppearanceRetired || Action.IsNone() || RigProfile.IsNone() || RegisteredParts.IsEmpty()) return false;
    FOGSharedMotionEntry Shared;
    TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe> Reference;
    TArray<TArray<FOGReferenceBoneConnection>> Mapping;
    FString Error;
    if (FindReference(Action,TEXT("Combat"),1,NAME_None,Shared,Reference,Mapping,Error))
        return Reference && !Shared.bLoop &&
            ((Shared.ContactSeconds>=0.f && Shared.ContactSeconds<=Reference->Duration) ||
             Shared.bNaturalCompletionContact ||
             (IsOriginalPhysicalMeleeAction(Action) &&
              HasActualMeleeContactBone(RegisteredParts)));

    TArray<USkeletalMeshComponent*> RigDrivers;
    TArray<int32> RigDriverForPart;
    TArray<UAnimSequence*> Sequences;
    TArray<FOGSharedMotionEntry> Entries;
    if (!ResolveNativeRigAction(Action, TEXT("Combat"), false, 1, NAME_None, NAME_None, {},
            RigDrivers, RigDriverForPart, Sequences, Entries) || Entries[0].bLoop)
    {
        return false;
    }
    const FOGSharedMotionEntry* Entry = &Entries[0];
    const UAnimSequence* Sequence = Sequences[0];
    if (Entry->ContactSeconds>=0.f)
        return Entry->ContactSeconds<=Sequence->GetPlayLength();
    if (!Entry->ContactNotify.IsNone())
    {
        for (const FAnimNotifyEvent& Notify:Sequence->Notifies)
            if (Notify.NotifyName==Entry->ContactNotify &&
                Notify.GetTriggerTime()<=Sequence->GetPlayLength())
                return true;
        return false;
    }
    return Entry->bNaturalCompletionContact ||
           (IsOriginalPhysicalMeleeAction(Action) &&
            HasActualMeleeContactBone(RegisteredParts));
}

bool UOGSharedMotionControllerComponent::ResolveCoherentNativeAction(
    const UOGSharedMotionLibrary* Library,
    FName Action, FName Context, bool bAuthorizedAdult,
    int32 ParticipantCount, FName ParticipantRole, FName RequiredSourceClip,
    TOptional<bool> RootPolicy,
    const TArray<USkeletalMeshComponent*>& RigDrivers,
    TArray<UAnimSequence*>& OutSequences,
    TArray<FOGSharedMotionEntry>& OutEntries,
    FName AvoidPreviousPresentation,TArray<TUniquePtr<FOGDefinitionConsumerLease>>* OutLeases) const
{
    OutSequences.Reset();
    OutEntries.Reset();
    if (OutLeases) OutLeases->Reset();
    if (RigDrivers.IsEmpty() || Action.IsNone()) return false;

    struct FCandidate
    {
        FName Source;
        FName Motion;
        int32 OutfitRank = 2;
        int32 Priority = 0;
        bool bSpecificContext = false;
    };
    TArray<FCandidate> Candidates;
    const UOGSharedMotionLibrary* Global = FOGSharedMotionResolver::GetInstalledLibrary();
    const UOGSharedMotionLibrary* Libraries[] = {Library, Global};
    for (const UOGSharedMotionLibrary* Current : Libraries)
    {
        if (!Current) continue;
        for (const FOGSharedMotionEntry& Entry : Current->Motions)
        {
            if (Entry.MotionId.IsNone() || Entry.SourceClipId.IsNone() ||
                Entry.NativeSequence.IsNull() || Entry.GameplayAction != Action ||
                Entry.CompatibleRigProfile != RigProfile ||
                (!RequiredSourceClip.IsNone() && Entry.SourceClipId != RequiredSourceClip) ||
                (!Entry.AnatomyProfile.IsNone() && Entry.AnatomyProfile != AnatomyProfile) ||
                (!Entry.GameplayContext.IsNone() && Entry.GameplayContext != Context) ||
                Entry.RequiredParticipants != ParticipantCount ||
                (ParticipantCount > 1
                    ? (ParticipantRole.IsNone() || Entry.SceneRole != ParticipantRole ||
                       Entry.AuthoredSceneId.IsNone())
                    : !Entry.SceneRole.IsNone()))
                continue;
            bool bCapable = true;
            for (const FName Capability : Entry.RequiredCapabilities)
                if (!Capabilities.Contains(Capability)) { bCapable = false; break; }
            if (!bCapable) continue;
            const int32 OutfitRank = Entry.OutfitProfile == OutfitProfile ? 0 :
                (Entry.OutfitProfile.IsNone() ? 1 : 2);
            FCandidate* Existing = Candidates.FindByPredicate(
                [&Entry](const FCandidate& C){return C.Source == Entry.SourceClipId;});
            if (!Existing)
            {
                FCandidate C;
                C.Source = Entry.SourceClipId;
                C.Motion = Entry.MotionId;
                C.OutfitRank = OutfitRank;
                C.Priority = Entry.Priority;
                C.bSpecificContext = !Entry.GameplayContext.IsNone();
                Candidates.Add(C);
            }
            else if (OutfitRank < Existing->OutfitRank ||
                     (OutfitRank == Existing->OutfitRank && Entry.Priority > Existing->Priority))
            {
                Existing->Motion = Entry.MotionId;
                Existing->OutfitRank = OutfitRank;
                Existing->Priority = Entry.Priority;
                Existing->bSpecificContext = !Entry.GameplayContext.IsNone();
            }
        }
        if (Current == Global) break;
    }
    Candidates.Sort([](const FCandidate& A,const FCandidate& B)
    {
        if (A.OutfitRank != B.OutfitRank) return A.OutfitRank < B.OutfitRank;
        if (A.Priority != B.Priority) return A.Priority > B.Priority;
        if (A.bSpecificContext != B.bSpecificContext)
            return A.bSpecificContext;
        return A.Motion.LexicalLess(B.Motion);
    });

    // Rotate only among the best equally ranked, source-authentic takes.
    // The caller supplies history exclusively for one-person presentation:
    // NEVER rotate exact combat/source-pinned or synchronized scene actions.
    // Failed alternate rig matches still fall through to all other choices.
    if (!AvoidPreviousPresentation.IsNone() && Candidates.Num() > 1)
    {
        const FCandidate Best = Candidates[0];
        int32 EquallyRanked = 1;
        while (EquallyRanked < Candidates.Num() &&
               Candidates[EquallyRanked].OutfitRank == Best.OutfitRank &&
               Candidates[EquallyRanked].Priority == Best.Priority &&
               Candidates[EquallyRanked].bSpecificContext == Best.bSpecificContext)
            ++EquallyRanked;
        int32 PreviousIndex = INDEX_NONE;
        for (int32 I = 0; I < EquallyRanked; ++I)
            if (Candidates[I].Source == AvoidPreviousPresentation)
            { PreviousIndex = I; break; }
        if (PreviousIndex != INDEX_NONE && EquallyRanked > 1)
        {
            const int32 Start = (PreviousIndex + 1) % EquallyRanked;
            TArray<FCandidate> Ordered;
            Ordered.Reserve(Candidates.Num());
            for (int32 I = 0; I < EquallyRanked; ++I)
                Ordered.Add(Candidates[(Start + I) % EquallyRanked]);
            for (int32 I = EquallyRanked; I < Candidates.Num(); ++I)
                Ordered.Add(Candidates[I]);
            Candidates = MoveTemp(Ordered);
        }
    }

    // An original source performance wins ONLY if every separate real rig can
    // play an exact-Skeleton derivative of that same source. No invented
    // retargeting, timestamps or per-character motion copies are introduced.
    for (const FCandidate& Candidate : Candidates)
    {
        TArray<UAnimSequence*> Sequences;
        TArray<FOGSharedMotionEntry> Entries;
        TArray<TUniquePtr<FOGDefinitionConsumerLease>> Leases;
        bool bCoherent = true;
        for (USkeletalMeshComponent* Driver : RigDrivers)
        {
            UAnimSequence* Sequence = nullptr;
            FOGSharedMotionEntry Entry;
            TUniquePtr<FOGDefinitionConsumerLease> Lease;
            if (!ResolveForPart(Library,Driver,Action,Context,bAuthorizedAdult,
                    ParticipantCount,ParticipantRole,Sequence,Entry,Lease,
                    Candidate.Source,RootPolicy) ||
                Entry.SourceClipId != Candidate.Source ||
                (!Entries.IsEmpty() &&
                 (Entry.bLoop != Entries[0].bLoop ||
                  Entry.AuthoredSceneId != Entries[0].AuthoredSceneId)))
            { bCoherent = false; break; }
            Sequences.Add(Sequence);
            Entries.Add(MoveTemp(Entry));
            Leases.Add(MoveTemp(Lease));
        }
        if (bCoherent && Sequences.Num() == RigDrivers.Num())
        {
            OutSequences = MoveTemp(Sequences);
            OutEntries = MoveTemp(Entries);
            if (OutLeases) *OutLeases=MoveTemp(Leases);
            return true;
        }
    }
    return false;
}

bool UOGSharedMotionControllerComponent::ResolveNativeRigAction(
    FName Action, FName Context, bool bAuthorizedAdult, int32 ParticipantCount,
    FName ParticipantRole, FName RequiredSourceClip, TOptional<bool> RootPolicy,
    TArray<USkeletalMeshComponent*>& RigDrivers, TArray<int32>& RigDriverForPart,
    TArray<UAnimSequence*>& Sequences, TArray<FOGSharedMotionEntry>& Entries,
    FName AvoidPreviousPresentation,TArray<TUniquePtr<FOGDefinitionConsumerLease>>* OutLeases) const
{
    RigDrivers.Reset();
    RigDriverForPart.Reset();
    if (RigProfile.IsNone() || Action.IsNone() || Context.IsNone() ||
        RegisteredParts.IsEmpty() || ParticipantCount < 1)
    {
        return false;
    }

    // Construct the exact distinct rig families before choosing a performance.
    // Every member of a multipart character must share the SAME original
    // SourceClipId; never pick incompatible alternate takes by mesh order.
    for (USkeletalMeshComponent* Part : RegisteredParts)
    {
        if (!Part || !Part->GetSkeletalMeshAsset()) return false;
        if (bUseIdenticalTopologyLeaderPose && !RigDrivers.IsEmpty() && !HaveIdenticalReferencePose(RigDrivers[0],Part)) return false;
        if (bUseIdenticalTopologyLeaderPose || bGroupPartsByReferencePose)
        {
            int32 ExistingDriver = INDEX_NONE;
            for (int32 I = 0; I < RigDrivers.Num(); ++I)
                if (HaveIdenticalReferencePose(RigDrivers[I],Part) &&
                    UOGSharedPoseAdaptationReceiver::CanShareNativePose(*this,*RigDrivers[I],*Part))
                { ExistingDriver = I; break; }
            if (ExistingDriver != INDEX_NONE)
            {
                RigDriverForPart.Add(ExistingDriver);
                continue;
            }
        }
        RigDriverForPart.Add(RigDrivers.Num());
        RigDrivers.Add(Part);
    }

    TUniquePtr<FOGDefinitionConsumerLease> ExplicitLease;
    const UOGSharedMotionLibrary* Library = ResolveExplicitLibrary(ExplicitLease);
    if (!Library)
    {
        Library = FOGSharedMotionResolver::GetInstalledLibrary();
    }
    return ResolveCoherentNativeAction(Library, Action, Context, bAuthorizedAdult,
        ParticipantCount, ParticipantRole, RequiredSourceClip, RootPolicy,
        RigDrivers, Sequences, Entries, AvoidPreviousPresentation,OutLeases);
}

bool UOGSharedMotionControllerComponent::CanPlayResolvedAction(
    FName GameplayAction, FName Context, bool bAdultContextAuthorized,
    int32 ParticipantCount, FName ParticipantRole, FName RequiredSourceClip,
    TOptional<bool> RootPolicy) const
{
    if (bAppearanceRetired || RigProfile.IsNone() || GameplayAction.IsNone() || Context.IsNone() ||
        RegisteredParts.IsEmpty() || ParticipantCount < 1)
        return false;
    FOGSharedMotionEntry Shared;
    TSharedPtr<const FOGReferenceMotionClip, ESPMode::ThreadSafe> Source;
    TArray<TArray<FOGReferenceBoneConnection>> Mapping; FString SharedError;
    if (FindReference(GameplayAction, Context, ParticipantCount, ParticipantRole,
        Shared, Source, Mapping, SharedError, RequiredSourceClip)) return true;

    TArray<USkeletalMeshComponent*> RigDrivers;
    TArray<int32> RigDriverForPart;
    TArray<UAnimSequence*> Sequences;
    TArray<FOGSharedMotionEntry> Entries;
    return ResolveNativeRigAction(GameplayAction, Context, bAdultContextAuthorized,
        ParticipantCount, ParticipantRole, RequiredSourceClip, RootPolicy,
        RigDrivers, RigDriverForPart, Sequences, Entries);
}

bool UOGSharedMotionControllerComponent::PreviewResolvedSource(
    FName Action, FName Context, bool bAuthorizedAdult, int32 ParticipantCount, FName ParticipantRole,
    TOptional<bool> RootPolicy, FName& OutSourceClipId, FName& OutAuthoredSceneId) const
{
    OutSourceClipId = NAME_None;
    OutAuthoredSceneId = NAME_None;
    if (bAppearanceRetired || RigProfile.IsNone() || Action.IsNone() || Context.IsNone() ||
        RegisteredParts.IsEmpty() || ParticipantCount < 1)
    {
        return false;
    }

    FOGSharedMotionEntry Reference;
    TSharedPtr<const FOGReferenceMotionClip, ESPMode::ThreadSafe> Source;
    TArray<TArray<FOGReferenceBoneConnection>> Mapping;
    FString Error;
    if (FindReference(Action, Context, ParticipantCount, ParticipantRole, Reference, Source, Mapping, Error))
    {
        OutSourceClipId = Reference.SourceClipId;
        OutAuthoredSceneId = Reference.AuthoredSceneId;
        return !OutSourceClipId.IsNone();
    }

    TArray<USkeletalMeshComponent*> RigDrivers;
    TArray<int32> RigDriverForPart;
    TArray<UAnimSequence*> Sequences;
    TArray<FOGSharedMotionEntry> Entries;
    if (!ResolveNativeRigAction(Action, Context, bAuthorizedAdult, ParticipantCount, ParticipantRole,
            NAME_None, RootPolicy, RigDrivers, RigDriverForPart, Sequences, Entries))
    {
        return false;
    }
    OutSourceClipId = Entries[0].SourceClipId;
    OutAuthoredSceneId = Entries[0].AuthoredSceneId;
    return !OutSourceClipId.IsNone();
}

bool UOGSharedMotionControllerComponent::PreviewStagedSource(FName Action, FName Context,
    bool bAuthorizedAdult, int32 Count, FName Role, FName& OutSource, FName& OutScene) const
{
    return PreviewResolvedSource(Action, Context, bAuthorizedAdult, Count, Role, TOptional<bool>(false), OutSource, OutScene);
}

bool UOGSharedMotionControllerComponent::PreviewSourceClipId(
    FName GameplayAction, FName Context, bool bAdultContextAuthorized,
    int32 ParticipantCount, FName ParticipantRole, FName& OutSourceClipId) const
{
    FName Scene;
    return PreviewResolvedSource(GameplayAction, Context, bAdultContextAuthorized,
        ParticipantCount, ParticipantRole, {}, OutSourceClipId, Scene);
}

bool UOGSharedMotionControllerComponent::PreviewAuthoredSceneId(
    FName GameplayAction, FName Context, bool bAdultContextAuthorized,
    int32 ParticipantCount, FName ParticipantRole, FName& OutSceneId) const
{
    OutSceneId = NAME_None;
    FName Source;
    return ParticipantCount >= 2 &&
        PreviewResolvedSource(GameplayAction, Context, bAdultContextAuthorized,
            ParticipantCount, ParticipantRole, {}, Source, OutSceneId) &&
        !OutSceneId.IsNone();
}

void UOGSharedMotionControllerComponent::SynchronizeToWorldTime(float SceneStartTime)
{
    if (!bPlaying || !GetWorld()) return;
    bSceneTimeLocked = true;
    SceneWorldStartTime = SceneStartTime;
    SceneAnchorElapsed = 0.f;
    ElapsedSeconds = FMath::Max(0.f, GetWorld()->GetTimeSeconds() - SceneWorldStartTime) * ExternalPacing;
}

bool UOGSharedMotionControllerComponent::RestorePlaybackPhase(float ElapsedGameplaySeconds)
{
    if (!bPlaying || !FMath::IsFinite(ElapsedGameplaySeconds) || ElapsedGameplaySeconds<0) return false;
    const float SourceTime=ElapsedGameplaySeconds*PlaybackRate;
    if (!FMath::IsFinite(SourceTime) || !FMath::IsFinite(SequenceSeconds) || SequenceSeconds<=0 ||
        (bHasContact && bLooping && (static_cast<double>(SourceTime)-SourceContactSeconds)/SequenceSeconds>MAX_int32)) return false;
    ElapsedSeconds=ElapsedGameplaySeconds; SceneAnchorElapsed=ElapsedSeconds;
    if (bSceneTimeLocked && GetWorld()) SceneWorldStartTime=GetWorld()->GetTimeSeconds();
    LastContactCycle=bHasContact && SourceTime>=SourceContactSeconds
        ? (bLooping?FMath::FloorToInt((SourceTime-SourceContactSeconds)/SequenceSeconds):0):-1;
    const float Phase=bLooping?FMath::Fmod(SourceTime,SequenceSeconds)/SequenceSeconds:FMath::Clamp(SourceTime/SequenceSeconds,0.f,1.f);
    if (CurrentLeader) { if (auto* Node=CookedNode(*this,CurrentLeader)) Node->SetPosition(Phase*SequenceSeconds,false); }
    else for (int32 I=0;I<PlayingDriverParts.Num();++I)
        if (PlayingDriverParts[I] && PlayingSequenceLengths.IsValidIndex(I))
            // One phase value is shared by all actual rig drivers, not
            // indexed by the full wardrobe mesh list. Followers inherit
            // the driver through SetLeaderPoseComponent.
            if (auto* Node=CookedNode(*this,PlayingDriverParts[I])) Node->SetPosition(Phase*PlayingSequenceLengths[I],false);
    if (ReferenceClip) UpdateReferencePose();
    ApplyMorphOverlays(); return true;
}

bool UOGSharedMotionControllerComponent::IsIndependentAppearanceBoundary() const
{
    return IsInGameThread() && IsRegistered() && !bAppearanceRetired && !bSceneTimeLocked &&
        !ActiveCombatReceipt.IsValid() && !FinishingCombatReceipt.IsValid() && !bPlayingQueuedCombat &&
        !AuthoredContactGeneration.IsSet() && !NaturalCombatCompletionGeneration.IsSet() &&
        CombatQueue.IsEmpty() && !bApplyingRootMotion &&
        (!bPlaying || (!bHasContact && !bNaturalCompletionContact));
}

bool UOGSharedMotionControllerComponent::StagePresentationContinuity(
    const UOGSharedMotionControllerComponent& Previous,bool& bResumed,FString& Error)
{
    bResumed=false; Error.Reset();
    if (!IsInGameThread() || &Previous==this || !IsRegistered() || !Previous.IsRegistered() ||
        GetOwner()!=Previous.GetOwner() || GetWorld()!=Previous.GetWorld() || bPlaying ||
        !BoundCharacterIdentity.IsValid() || BoundCharacterIdentity!=Previous.BoundCharacterIdentity)
    { Error=TEXT("Presentation continuity requires the same live identity and an unused staged controller."); return false; }
    if (!Previous.bPlaying) return true;
    if (!Previous.bPortablePresentation || Previous.bObservedPerformanceClock || Previous.bSceneTimeLocked || Previous.ActiveCombatReceipt.IsValid() ||
        Previous.CombatScope.IsValid() || !Previous.CombatQueue.IsEmpty() || Previous.bApplyingRootMotion ||
        Previous.bHasContact || Previous.bNaturalCompletionContact || Previous.CurrentContext.IsNone())
    { Error=TEXT("The prior motion has no independently transferable presentation authority."); return false; }
    for (const auto& Lease:Previous.ActiveMotionLeases) if (!Lease || !Lease->ValidateResidency(Error)) return false;
    const uint64 PreviousGeneration=Previous.PlaybackGeneration;
    const FName Original=Previous.CurrentSourceClipId,Action=Previous.CurrentAction,Context=Previous.CurrentContext;
    const double OldTime=Previous.GetSourcePlaybackSeconds(),OldDuration=Previous.SequenceSeconds;
    const float Pacing=Previous.ExternalPacing;
    if (Original.IsNone() || Action.IsNone() || !FMath::IsFinite(OldTime) || !FMath::IsFinite(OldDuration) ||
        OldTime<0 || OldDuration<=0 || (!Previous.bLooping && OldTime>=OldDuration))
    { Error=TEXT("The prior source phase is not live and representable."); return false; }
    // Select the very same original, with the replacement's exact rig/alias
    // mapping. A cooked derivative may have a different sample duration.
    if (!PlayResolvedAction(Action,Context,false,1,NAME_None,Original,true))
    { Error=TEXT("The replacement body has no compatible contact-free derivative of the original motion."); return false; }
    const uint64 NewGeneration=PlaybackGeneration;
    const double Resume=(OldTime/OldDuration)*SequenceSeconds/PlaybackRate;
    if (Previous.PlaybackGeneration!=PreviousGeneration || CurrentSourceClipId!=Original || !bPortablePresentation ||
        bLooping!=Previous.bLooping || !FMath::IsFinite(Resume) || Resume<0 || Resume>MAX_flt ||
        !RestorePlaybackPhase(static_cast<float>(Resume)) || PlaybackGeneration!=NewGeneration || !SetExternalPacing(Pacing))
    {
        if (PlaybackGeneration==NewGeneration) StopAction();
        Error=TEXT("The staged original phase changed or could not be restored on the replacement body."); return false;
    }
    bResumed=true; return true;
}

bool UOGSharedMotionControllerComponent::SetExternalPacing(float Rate)
{
    if (!FMath::IsFinite(Rate) || Rate < 0.f) return false;
    if (Rate == ExternalPacing) return true;
    if (bSceneTimeLocked && GetWorld())
    {
        const float Now = GetWorld()->GetTimeSeconds();
        // Preserve phase at the speed boundary, including a paused interval.
        SceneAnchorElapsed += FMath::Max(0.f, Now - SceneWorldStartTime) * ExternalPacing;
        ElapsedSeconds = SceneAnchorElapsed;
        SceneWorldStartTime = Now;
    }
    ExternalPacing = Rate;
    for (int32 I = 0; I < PlayingDriverParts.Num(); ++I)
        if (auto* Node=CookedNode(*this,PlayingDriverParts[I]))
        {
            const float LengthScale = CurrentLeader ? 1.f :
                (PlayingSequenceLengths.IsValidIndex(I) && SequenceSeconds > 0.f
                    ? PlayingSequenceLengths[I] / SequenceSeconds : 1.f);
            Node->SetPlayRate(PlaybackRate * ExternalPacing * LengthScale);
        }
    return true;
}

bool UOGSharedMotionControllerComponent::SetMorphLayer(
    FName Layer, FName Morph, float Weight)
{
    if (bAppearanceRetired || Layer.IsNone() || Morph.IsNone() || !FMath::IsFinite(Weight) || RegisteredParts.IsEmpty()) return false;
    bool bHasNativeMorph = false;
    for (USkeletalMeshComponent* Part : RegisteredParts)
        if (Part && Part->GetSkeletalMeshAsset() &&
            Part->GetSkeletalMeshAsset()->FindMorphTarget(Morph))
            { bHasNativeMorph = true; break; }
    if (!bHasNativeMorph) return false;
    for (FMorphOverlay& Overlay : MorphOverlays)
    {
        if (Overlay.Layer == Layer && Overlay.Morph == Morph)
        {
            Overlay.Weight = FMath::Clamp(Weight, -1.f, 1.f);
            SetComponentTickEnabled(true);
            ApplyMorphOverlays();
            return true;
        }
    }
    FMorphOverlay& New = MorphOverlays.AddDefaulted_GetRef();
    New.Layer = Layer;
    New.Morph = Morph;
    New.Weight = FMath::Clamp(Weight, -1.f, 1.f);
    SetComponentTickEnabled(true);
    ApplyMorphOverlays();
    return true;
}

void UOGSharedMotionControllerComponent::ClearMorphLayer(FName Layer)
{
    MorphOverlays.RemoveAll([Layer](const FMorphOverlay& M)
        { return M.Layer == Layer; });
    ApplyMorphOverlays();
    if (!bPlaying && MorphOverlays.IsEmpty() && PartMorphLayers.IsEmpty()) SetComponentTickEnabled(false);
}

bool UOGSharedMotionControllerComponent::ReplacePartMorphLayer(FName Layer,TArray<TMap<FName,float>>&& Weights)
{
    if (bAppearanceRetired || !IsInGameThread() || Layer.IsNone() || Weights.Num()!=RegisteredParts.Num()) return false;
    bool HasChannels=false;
    for (int32 I=0;I<Weights.Num();++I)
    {
        auto* Part=RegisteredParts[I].Get();
        if (!IsValid(Part) || !Part->GetSkeletalMeshAsset() || !ReferenceRigs.IsValidIndex(I) ||
            ReferenceRigs[I].Mesh.Get()!=Part->GetSkeletalMeshAsset()) return false;
        for (const auto& Pair:Weights[I])
        {
            if (Pair.Key.IsNone() || !FMath::IsFinite(Pair.Value) || !Part->GetSkeletalMeshAsset()->FindMorphTarget(Pair.Key))
                return false;
            HasChannels=true;
        }
    }
    if (!HasChannels) { ReleasePartMorphLayer(Layer); return true; }
    PartMorphLayers.Add(Layer,MoveTemp(Weights));
    SetComponentTickEnabled(true);
    ApplyMorphOverlays();
    return true;
}
void UOGSharedMotionControllerComponent::ReleasePartMorphLayer(FName Layer)
{
    if (!PartMorphLayers.Remove(Layer)) return;
    ApplyMorphOverlays();
    if (!bPlaying && MorphOverlays.IsEmpty() && PartMorphLayers.IsEmpty()) SetComponentTickEnabled(false);
}

void UOGSharedMotionControllerComponent::ApplyMorphOverlays()
{
    // A facial/secondary blendshape channel leaves full-body native playback
    // intact. Absent morph targets never trigger guessed skeletal retargeting.
    TMap<FName, float> Combined;
    for (const FMorphOverlay& Overlay : MorphOverlays)
        Combined.FindOrAdd(Overlay.Morph) += Overlay.Weight;
    const float RawTime = ElapsedSeconds * PlaybackRate;
    const float AuthoredTime = bPlaying && bLooping && SequenceSeconds > SMALL_NUMBER
        ? FMath::Fmod(RawTime, SequenceSeconds) : RawTime;
    if (bPlaying)
    for (const FOGSharedMorphTrack& Track : AuthoredMorphTracks)
    {
        if (Track.Morph.IsNone() || Track.Keys.IsEmpty()) continue;
        float Weight = Track.Keys[0].Weight;
        if (AuthoredTime >= Track.Keys.Last().TimeSeconds)
            Weight = Track.Keys.Last().Weight;
        else for (int32 K = 1; K < Track.Keys.Num(); ++K)
        {
            if (AuthoredTime <= Track.Keys[K].TimeSeconds)
            {
                const float Span = FMath::Max(Track.Keys[K].TimeSeconds -
                    Track.Keys[K-1].TimeSeconds, KINDA_SMALL_NUMBER);
                const float T = FMath::Clamp((AuthoredTime -
                    Track.Keys[K-1].TimeSeconds) / Span, 0.f, 1.f);
                Weight = FMath::Lerp(Track.Keys[K-1].Weight,
                    Track.Keys[K].Weight, T);
                break;
            }
        }
        Combined.FindOrAdd(ResolveSourceMorph(Track.Morph)) += Weight;
    }
    TArray<TMap<FName,float>> Scoped;
    if (!PartMorphLayers.IsEmpty())
    {
        Scoped.SetNum(RegisteredParts.Num());
        TArray<FName> Order; PartMorphLayers.GetKeys(Order);
        Order.Sort(FNameLexicalLess());
        for (FName Layer:Order)
        {
            const auto& Parts=PartMorphLayers.FindChecked(Layer);
            for (int32 I=0;I<Parts.Num();++I)
                if (RegisteredParts.IsValidIndex(I) && RegisteredParts[I] && ReferenceRigs.IsValidIndex(I) &&
                    ReferenceRigs[I].Mesh.Get()==RegisteredParts[I]->GetSkeletalMeshAsset())
                    for (const auto& Pair:Parts[I]) Scoped[I].FindOrAdd(Pair.Key)+=Pair.Value;
        }
    }
    // Save each actual part's prior value only while this controller owns that channel.
    // Removing an expression restores its real wardrobe/face value, rather than zero.
    for (int32 I=MorphBaselines.Num()-1;I>=0;--I)
    {
        auto& Saved=MorphBaselines[I]; auto* Part=Saved.Part.Get();
        if (!Part || Part->GetSkeletalMeshAsset()!=Saved.Mesh.Get())
        { MorphBaselines.RemoveAtSwap(I); continue; }
        const int32 Index=Scoped.IsEmpty()?INDEX_NONE:RegisteredParts.IndexOfByKey(Part);
        if (!Combined.Contains(Saved.Morph) && (!Scoped.IsValidIndex(Index) || !Scoped[Index].Contains(Saved.Morph)))
        { Part->SetMorphTarget(Saved.Morph,Saved.Weight); MorphBaselines.RemoveAtSwap(I); }
    }
    for (int32 I=0;I<RegisteredParts.Num();++I)
    {
        auto* Part=RegisteredParts[I].Get();
        if (!Part || !Part->GetSkeletalMeshAsset()) continue;
        if (Scoped.IsValidIndex(I))
            for (const auto& Pair:Combined) Scoped[I].FindOrAdd(Pair.Key)+=Pair.Value;
        const auto& Channels=Scoped.IsValidIndex(I)?Scoped[I]:Combined;
        for (const auto& Pair : Channels)
            if (Part->GetSkeletalMeshAsset()->FindMorphTarget(Pair.Key))
            {
                if (!MorphBaselines.ContainsByPredicate([&](const auto& V)
                    { return V.Part.Get()==Part && V.Mesh.Get()==Part->GetSkeletalMeshAsset() && V.Morph==Pair.Key; }))
                {
                    FMorphBaseline Saved; Saved.Part=Part; Saved.Mesh=Part->GetSkeletalMeshAsset();
                    Saved.Morph=Pair.Key; Saved.Weight=Part->GetMorphTarget(Pair.Key); MorphBaselines.Add(Saved);
                }
                Part->SetMorphTarget(Pair.Key,FMath::Clamp(Pair.Value,-1.f,1.f));
            }
    }
    AppliedMorphs.Reset();
    for (const auto& Pair : Combined) AppliedMorphs.Add(Pair.Key);
}

void UOGSharedMotionControllerComponent::ApplyAuthoredRootMotion(
    float PreviousSourceTime, float SourceTime)
{
    if (!bApplyingRootMotion || !CurrentSequence || SourceTime <= PreviousSourceTime)
        return;
    ACharacter* Character = Cast<ACharacter>(GetOwner());
    if (!Character || !Character->HasAuthority() ||
        !Character->GetCharacterMovement()) return;

    const float Length = SequenceSeconds;
    const FAnimExtractContext Extraction(0., true);
    auto ApplySegment = [Character, this, &Extraction](float Start, float End)
    {
        if (End <= Start) return;
        const FTransform Delta =
            CurrentSequence->ExtractRootMotionFromRange(Start, End, Extraction);
        if (Delta.Equals(FTransform::Identity, KINDA_SMALL_NUMBER)) return;
        // Original Koikatsu meshes use a measured visual-axis correction.
        // Root displacement follows the selected actual skeletal component
        // relative orientation rather than blindly following the capsule X.
        const USkeletalMeshComponent* Driver = CurrentLeader
            ? CurrentLeader.Get() : (PlayingParts.IsEmpty() ? nullptr : PlayingParts[0].Get());
        const FQuat VisualToActor = Driver ? Driver->GetRelativeRotation().Quaternion()
            : FQuat::Identity;
        const FQuat ActorQuat = Character->GetActorQuat();
        const FVector WorldDelta = ActorQuat.RotateVector(
            VisualToActor.RotateVector(Delta.GetTranslation()));
        const FQuat WorldRotation = ActorQuat *
            (VisualToActor * Delta.GetRotation() * VisualToActor.Inverse());
        FHitResult Hit;
        Character->GetCharacterMovement()->MoveUpdatedComponent(
            WorldDelta, WorldRotation, true, &Hit);
        if (Hit.IsValidBlockingHit())
        {
            UE_LOG(LogTemp, Verbose,
                TEXT("Shared root motion collision blocked action=%s"), *CurrentAction.ToString());
        }
    };
    if (!bLooping)
    {
        ApplySegment(FMath::Min(PreviousSourceTime, Length),
            FMath::Min(SourceTime, Length));
        return;
    }
    float Cursor = PreviousSourceTime;
    const float Stop = FMath::Min(SourceTime, Cursor + Length * 4.f);
    while (Cursor < Stop)
    {
        const float CycleStart = FMath::FloorToFloat(Cursor / Length) * Length;
        const float End = FMath::Min(Stop, CycleStart + Length);
        ApplySegment(Cursor - CycleStart, End - CycleStart);
        if (End <= Cursor + SMALL_NUMBER) break;
        Cursor = End;
    }
}

bool UOGSharedMotionControllerComponent::PlayAction(
    FName GameplayAction, FName Context, bool bAdultContextAuthorized,
    int32 ParticipantCount, FName ParticipantRole)
{
    return PlayResolvedAction(GameplayAction, Context, bAdultContextAuthorized,
        ParticipantCount, ParticipantRole, NAME_None);
}

bool UOGSharedMotionControllerComponent::PlayResolvedAction(
    FName GameplayAction, FName Context, bool bAdultContextAuthorized,
    int32 ParticipantCount, FName ParticipantRole, FName RequiredSourceClip,bool bContinuityOnly,
    const FOGSharedMotionSelection* Expected,float ResumeSeconds,FOGSharedMotionAcquisition* Automatic)
{
    if (Automatic)
    {
        Automatic->bWaiting=false;
        if (RigProfile.IsNone() || GameplayAction.IsNone() || Context.IsNone() || RegisteredParts.IsEmpty() ||
            ParticipantCount!=1 || !ParticipantRole.IsNone() || Expected || !Automatic->StillOwned ||
            !Automatic->StillOwned()) return false;
    }
    if (bAppearanceRetired || bRetiringPlayback || !FMath::IsFinite(ResumeSeconds) || ResumeSeconds<0 ||
        (ResumeSeconds>0 && (!Expected || bPermitAuthoritativeRootMotion)) ||
        (Expected && (!Expected->IsSet() || RequiredSourceClip!=Expected->Clip ||
            ActiveCombatReceipt.IsValid() || FinishingCombatReceipt.IsValid() || bPlayingQueuedCombat || !CombatQueue.IsEmpty()))) return false;
    const FOGSharedMotionSelection Retained=Expected?*Expected:FOGSharedMotionSelection();
    FOGSharedMotionEntry Shared;
    TSharedPtr<const FOGReferenceMotionClip, ESPMode::ThreadSafe> Source;
    TArray<TArray<FOGReferenceBoneConnection>> Mapping; FString SharedError;
    const bool bCanVaryPresentation = RequiredSourceClip.IsNone() &&
        ParticipantCount == 1 &&
        (Context == TEXT("Interaction") || Context == TEXT("Traversal"));
    const FName AvoidPreviousPresentation = bCanVaryPresentation
        ? LastPresentationSourceByAction.FindRef(GameplayAction) : NAME_None;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> ReferenceLeases;
    if (FindReference(GameplayAction, Context, ParticipantCount, ParticipantRole,
        Shared, Source, Mapping, SharedError, RequiredSourceClip, AvoidPreviousPresentation,&ReferenceLeases,Automatic))
    {
        if (Automatic && !Automatic->StillOwned()) return false;
        if ((bContinuityOnly && !IsPortablePresentation(Shared)) ||
            (Expected && (!Source || !(FOGSharedMotionSelection::Reference(Shared,*Source)==Retained)))) return false;
        FMatchedStart Resume; Resume.Resume=ResumeSeconds;
        const bool bStarted=StartReference(Shared,MoveTemp(Source),MoveTemp(Mapping),MoveTemp(ReferenceLeases),
            ResumeSeconds>0?&Resume:nullptr);
        if (bStarted && bCanVaryPresentation)
            LastPresentationSourceByAction.Add(GameplayAction,Shared.SourceClipId);
        return bStarted;
    }
    // A cold original is not an absent original. Never pick a different
    // lower-priority source merely because a real file is still in flight.
    if (Automatic && (Automatic->bWaiting || !Automatic->StillOwned())) return false;
    TArray<UAnimSequence*> Sequences;
    TArray<FOGSharedMotionEntry> Entries;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> CandidateLeases;
    TArray<USkeletalMeshComponent*> RigDrivers;
    TArray<int32> RigDriverForPart;
    USkeletalMeshComponent* Leader = nullptr;
    if (!ResolveNativeRigAction(GameplayAction, Context, bAdultContextAuthorized,
            ParticipantCount, ParticipantRole, RequiredSourceClip, bContinuityOnly?TOptional<bool>(false):TOptional<bool>(),
            RigDrivers, RigDriverForPart, Sequences, Entries, AvoidPreviousPresentation,&CandidateLeases))
    {
        return false;
    }

    if ((Automatic && !Automatic->StillOwned()) || bAppearanceRetired || Entries.IsEmpty() ||
        (bContinuityOnly && Entries.ContainsByPredicate([](const auto& Entry){return !IsPortablePresentation(Entry);}))) return false;
    if (Expected && !(FOGSharedMotionSelection::Cooked(Entries,Sequences)==Retained)) return false;
    const bool UseSingleLeader=bUseIdenticalTopologyLeaderPose && RigDrivers.Num()==1;
    if (UseSingleLeader)
    {
        Leader=RigDrivers[0];
        if (!Leader->GetSkeletalMeshAsset() ||
            Leader->GetSkeletalMeshAsset()->GetSkeleton()!=Sequences[0]->GetSkeleton())
            return false;
    }
    else if (RigDriverForPart.Num() != RegisteredParts.Num() ||
             Sequences.Num() != RigDrivers.Num()) return false;

    // All checks finish before interrupting an existing action.
    StopAction();
    const uint64 NativeGeneration=PlaybackGeneration;
    ActiveMotionLeases=MoveTemp(CandidateLeases);
    ObserveMotionLifetime();
    const FOGSharedMotionEntry* PrimaryEntry = &Entries[0];
    CurrentSequence = Sequences[0];
    CurrentLeader = Leader;
    PlayingParts = RegisteredParts;
    if (UseSingleLeader)
        PlayingDriverParts.Add(Leader);
    else
        for (USkeletalMeshComponent* Driver : RigDrivers)
            PlayingDriverParts.Add(Driver);
    bPlaying = true;
    CurrentContext=Context;
    bPortablePresentation=!Entries.ContainsByPredicate([](const auto& Entry){return !IsPortablePresentation(Entry);});
    bApplyingRootMotion = PrimaryEntry->bUsesRootMotion;
    AuthoredMorphTracks = PrimaryEntry->MorphTracks;
    bSceneTimeLocked = false;
    SceneAnchorElapsed = 0.f;
    ExternalPacing = 1.f;
    bLooping = PrimaryEntry->bLoop;
    bHasContact = PrimaryEntry->ContactSeconds >= 0.f;
    SourceContactSeconds = PrimaryEntry->ContactSeconds;
    if (!bHasContact && !PrimaryEntry->ContactNotify.IsNone())
    {
        // Native authored animation notifies take precedence over guessed
        // generic contact timing. No notify means no contact event.
        for (const FAnimNotifyEvent& Notify : Sequences[0]->Notifies)
        {
            if (Notify.NotifyName == PrimaryEntry->ContactNotify)
            {
                SourceContactSeconds = Notify.GetTriggerTime();
                bHasContact = true;
                break;
            }
        }
    }
    bNaturalCompletionContact = PrimaryEntry->bNaturalCompletionContact &&
        !bLooping && !bHasContact && PrimaryEntry->ContactNotify.IsNone();
    SequenceSeconds = FMath::Max(Sequences[0]->GetPlayLength(), 0.001f);
    PlaybackRate = FMath::Clamp(PrimaryEntry->PlayRate, 0.01f, 8.f);
    ElapsedSeconds = 0.f;
    LastContactCycle = -1;
    CurrentAction = GameplayAction;
    CurrentMotionId = PrimaryEntry->MotionId;
    CurrentSourceClipId = PrimaryEntry->SourceClipId;

    if (UseSingleLeader)
    {
        if (!StartCookedPart(Leader,Sequences[0],PlaybackRate))
        { if (NativeGeneration==PlaybackGeneration) StopAction(); return false; }
        PlayingSequences.Add(Sequences[0]);
        PlayingSequenceLengths.Add(SequenceSeconds);
        for (USkeletalMeshComponent* Part : PlayingParts)
        {
            if (Part != Leader) AttachCookedFollower(Part,Leader);
            if (NativeGeneration!=PlaybackGeneration) return false;
        }
    }
    else
    {
        // Only one clip per distinct rig driver. No redundant 45-way copies
        // of identical poses, but no forced leader across incompatible rigs.
        for (int32 I = 0; I < PlayingDriverParts.Num(); ++I)
        {
            USkeletalMeshComponent* Part = PlayingDriverParts[I];
            const float Length = FMath::Max(Sequences[I]->GetPlayLength(), 0.001f);
            if (!StartCookedPart(Part,Sequences[I],PlaybackRate*Length/SequenceSeconds))
            { if (NativeGeneration==PlaybackGeneration) StopAction(); return false; }
            PlayingSequences.Add(Sequences[I]);
            PlayingSequenceLengths.Add(Length);
        }
        if (bGroupPartsByReferencePose || bUseIdenticalTopologyLeaderPose)
        {
            for (int32 I = 0; I < PlayingParts.Num(); ++I)
            {
                USkeletalMeshComponent* Part = PlayingParts[I];
                USkeletalMeshComponent* Driver = PlayingDriverParts[RigDriverForPart[I]];
                if (Part != Driver) AttachCookedFollower(Part,Driver);
                if (NativeGeneration!=PlaybackGeneration) return false;
            }
        }
    }
    if (ResumeSeconds>0)
    {
        if (!RestorePlaybackPhase(ResumeSeconds) || NativeGeneration!=PlaybackGeneration || !bPlaying)
        { if (NativeGeneration==PlaybackGeneration) StopAction(); return false; }
        if (!bLooping && ElapsedSeconds*PlaybackRate>=SequenceSeconds) bNaturalCompletionContact=false;
    }
    // Store selection only after the complete original multi-rig playback
    // actually started. Pure preflights and failed loads never advance it.
    if (bCanVaryPresentation)
        LastPresentationSourceByAction.Add(GameplayAction, PrimaryEntry->SourceClipId);
    SetComponentTickEnabled(true);
    const uint64 StartedGeneration=PlaybackGeneration;
    OnNativeMotionStarted.Broadcast(this,StartedGeneration);
    return bPlaying && PlaybackGeneration==StartedGeneration;
}


UOGSharedMotionControllerComponent* UOGSharedMotionControllerComponent::ResolveSceneRole(FName Role) const
{
    const auto* Partner=ScenePartners.Find(Role);
    auto* Other=Partner?Partner->Motion.Get():nullptr;
    if (!bPlaying || !bSceneTimeLocked || !Other || Other==this || !Other->IsPlayingAction() ||
        !Other->IsSceneTimeLocked() || Other->GetWorld()!=GetWorld() || Other->CurrentAction!=CurrentAction ||
        Other->GetPlaybackGeneration()!=Partner->Generation) return nullptr;
    return Other;
}

void UOGSharedMotionControllerComponent::RetireAppearance()
{
    if (bAppearanceRetired) return;
    bAppearanceRetired=true;
    // Restore while the lease and exact native meshes are still ours.
    StopAction();
    CombatQueue.Reset(); CombatReceipts.Reset(); CombatScope={};
    RestoreMorphBaselines();
    MorphOverlays.Reset(); PartMorphLayers.Reset();
    SetComponentTickEnabled(false);
    ReleaseMotionLifetime();
}

void UOGSharedMotionControllerComponent::StopAction()
{
    if (bRetiringPlayback) return;
    TGuardValue<bool> Retiring(bRetiringPlayback,true);
    ScenePartners.Reset();
    if (!bPreserveCombatQueue) { CombatQueue.Reset(); CombatReceipts.Reset(); CombatScope=FOGEntityId(); }
    bPlayingQueuedCombat=false; ActiveCombatReceipt=FOGEntityId();
    ++PlaybackGeneration;
    RestoreReferencePose();
    RestoreCookedPose();
    SetComponentTickEnabled(!MorphOverlays.IsEmpty() || !PartMorphLayers.IsEmpty());
    PlayingParts.Reset();
    PlayingDriverParts.Reset();
    PlayingSequences.Reset();
    PlayingSequenceLengths.Reset();
    CurrentLeader = nullptr;
    CurrentSequence = nullptr;
    ActiveMotionLeases.Reset();
    CurrentAction = NAME_None;
    CurrentContext=NAME_None; bPortablePresentation=false; bObservedPerformanceClock=false;
    CurrentMotionId = NAME_None;
    CurrentSourceClipId = NAME_None;
    AuthoredMorphTracks.Reset();
    bPlaying = false;
    bApplyingRootMotion = false;
    bSceneTimeLocked = false;
    bLooping = false;
    bHasContact = false;
    bNaturalCompletionContact = false;
    SourceContactSeconds = -1.f;
    ElapsedSeconds = 0.f;
    SequenceSeconds = 0.f;
    SceneAnchorElapsed = 0.f;
    ExternalPacing = 1.f;
    LastContactCycle = -1;
    ApplyMorphOverlays();
}

void UOGSharedMotionControllerComponent::TickComponent(
    float DeltaSeconds, ELevelTick TickType, FActorComponentTickFunction* TickFunction)
{
    Super::TickComponent(DeltaSeconds, TickType, TickFunction);
    if (DeltaSeconds <= 0.f) return;
    if (!bPlaying)
    {
        StartNextCombatMotion();
        ApplyMorphOverlays();
        return;
    }
    // A clip decoded before losing a native dependency is not authority to
    // keep posing its body or mint an authored contact/completion witness.
    FString ResidencyError;
    for (const auto& Lease:ActiveMotionLeases)
        if (!Lease || !Lease->ValidateResidency(ResidencyError))
        {
            UE_LOG(LogTemp,Warning,TEXT("Stop motion after loss of its native source: %s"),*ResidencyError);
            StopAction();
            return;
        }
    for (const auto& Saved:CookedRestores)
    {
        auto* Part=Saved.Part.Get();
        if (!Part || Part->GetSkeletalMeshAsset()!=Saved.Mesh.Get() || Part->GetAnimInstance()!=Saved.Instance.Get() ||
            !CookedNode(*this,Part))
        { StopAction(); return; }
    }
    const uint64 Generation = PlaybackGeneration;
    const float Before = ElapsedSeconds * PlaybackRate;
    ElapsedSeconds = bSceneTimeLocked && GetWorld()
        ? SceneAnchorElapsed + FMath::Max(0.f, GetWorld()->GetTimeSeconds() - SceneWorldStartTime) * ExternalPacing
        : ElapsedSeconds + DeltaSeconds * ExternalPacing;
    const float SourceTime = ElapsedSeconds * PlaybackRate;
    if (!ReferenceTransitionPoses.IsEmpty()) ReferenceTransitionElapsed+=DeltaSeconds*ExternalPacing;
    if (ReferenceClip) UpdateReferencePose();
    if (!bPlaying) return;
    ApplyAuthoredRootMotion(Before, SourceTime);
    ApplyMorphOverlays();
    if (!ReferenceClip && !CurrentLeader && bPhaseLockIndependentParts)
    {
        // Synchronize independently imported part skeletons by normalized
        // source phase, not by assuming their native durations are identical.
        const float Normalized = bLooping
            ? FMath::Fmod(SourceTime, SequenceSeconds) / SequenceSeconds
            : FMath::Clamp(SourceTime / SequenceSeconds, 0.f, 1.f);
        for (int32 I = 0; I < PlayingDriverParts.Num(); ++I)
            if (PlayingDriverParts[I] && PlayingSequenceLengths.IsValidIndex(I))
                if (auto* Node=CookedNode(*this,PlayingDriverParts[I])) Node->SetPosition(
                    FMath::Min(Normalized*PlayingSequenceLengths[I],PlayingSequenceLengths[I]-0.0001f),false);
    }
    // Crossing authored source contact must survive a low-FPS frame that
    // jumps straight past the event (or even across a full loop boundary).
    if (bHasContact && SourceContactSeconds <= SequenceSeconds &&
        SourceTime >= SourceContactSeconds)
    {
        const int32 ContactCycle = bLooping
            ? FMath::FloorToInt((SourceTime - SourceContactSeconds) / SequenceSeconds)
            : 0;
        if (ContactCycle > LastContactCycle)
        {
            LastContactCycle = ContactCycle;
            {
                TGuardValue<TOptional<uint64>> MarkerWitness(AuthoredContactGeneration,TOptional<uint64>(Generation));
                OnAuthoredContact.Broadcast(CurrentAction, CurrentMotionId);
            }
            // A contact receiver may finish or replace this action synchronously.
            // Never stop the new action using the old action's elapsed time.
            if (Generation != PlaybackGeneration) return;
        }
    }
    if (!bLooping && SourceTime >= SequenceSeconds)
    {
        const FName FinishedAction = CurrentAction;
        const FName FinishedMotion = CurrentMotionId;
        const FOGEntityId FinishedReceipt=ActiveCombatReceipt;
        const bool bAuthoredNaturalContact=bNaturalCompletionContact;
        {
            TGuardValue<bool> Preserve(bPreserveCombatQueue,true);
            StopAction();
        }
        const uint64 FinishedGeneration=PlaybackGeneration;
        {
            TGuardValue<FOGEntityId> FinishedScope(FinishingCombatReceipt,FinishedReceipt);
            TGuardValue<TOptional<uint64>> NaturalWitness(NaturalCombatCompletionGeneration,
                TOptional<uint64>(FinishedGeneration));
            TGuardValue<FName> NaturalMotion(NaturalCombatCompletionMotion,FinishedMotion);
            TGuardValue<uint64> NaturalSource(NaturalCombatSourceGeneration,Generation);
            TGuardValue<bool> NaturalContact(bDispatchingAuthoredNaturalContact,bAuthoredNaturalContact);
            OnNativeMotionFinished.Broadcast(this,FinishedAction,FinishedMotion);
            OnMotionFinished.Broadcast(FinishedAction, FinishedMotion);
        }
        if (!bPlaying && PlaybackGeneration==FinishedGeneration) StartNextCombatMotion();
    }
}

void UOGSharedMotionControllerComponent::EndPlay(
    const EEndPlayReason::Type EndPlayReason)
{
    StopAction();
    MorphOverlays.Reset(); PartMorphLayers.Reset();
    ApplyMorphOverlays();
    RestoreMorphBaselines();
    OnNativeMotionFinished.Clear();
    OnNativeMotionStarted.Clear();
    for (USkeletalMeshComponent* Part : RegisteredParts)
        if (Part) Part->RemoveTickPrerequisiteComponent(this);
    ReferenceRigs.Reset(); RegisteredParts.Reset();
    NativeAssetAuthority=nullptr; ReleaseMotionLifetime();
    Super::EndPlay(EndPlayReason);
}

void UOGSharedMotionControllerComponent::OnComponentDestroyed(bool bDestroyingHierarchy)
{
    StopAction(); NativeAssetAuthority=nullptr; ReleaseMotionLifetime();
    Super::OnComponentDestroyed(bDestroyingHierarchy);
}
bool UOGSharedMotionControllerComponent::PrepareReference(const FOGReferenceMotionClip& Clip,
    TArray<TArray<FOGReferenceBoneConnection>>& Out, FString& Error) const
{
    Out.Reset();
    if (RegisteredParts.IsEmpty() || ReferenceRigs.Num()!=RegisteredParts.Num())
    { Error=TEXT("Register the character's actual native rigs first."); return false; }
    TArray<bool> Covered; Covered.Init(false,Clip.Tracks.Num());
    for (int32 I=0; I<RegisteredParts.Num(); ++I)
    {
        const auto* Part=RegisteredParts[I].Get();
        if (!Part || ReferenceRigs[I].Mesh.Get()!=Part->GetSkeletalMeshAsset())
        { Out.Reset(); Error=TEXT("Character rig changed; refresh its shared-library connection."); return false; }
        TArray<FOGReferenceBoneConnection> Indices;
        if (!ReferenceRigs[I].Map(Clip,PartSourceAliases(Part),Indices,Error,GetMotionHost(),&PartSourceLengths(Part),PartExcludedTracks(Part))) { Out.Reset(); return false; }
        for (int32 J=0;J<Indices.Num();++J) if (!Indices[J].bExcluded) Covered[J]=true;
        Out.Add(MoveTemp(Indices));
    }
    if (Covered.Contains(false)) { Out.Reset(); Error=TEXT("The composed physical body cannot represent every original source track."); return false; }
    return true;
}
bool UOGSharedMotionControllerComponent::FindReference(FName Action,FName Context,int32 Count,FName Role,
    FOGSharedMotionEntry& OutEntry,TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe>& OutClip,
    TArray<TArray<FOGReferenceBoneConnection>>& OutMapping,FString& Error,
    FName RequiredSourceClip,FName AvoidPreviousPresentation,
    TArray<TUniquePtr<FOGDefinitionConsumerLease>>* OutLeases,FOGSharedMotionAcquisition* Automatic) const
{
    OutClip.Reset(); OutMapping.Reset();
    if (OutLeases) OutLeases->Reset();
    TUniquePtr<FOGDefinitionConsumerLease> ExplicitLease;
    const auto* Explicit=ResolveExplicitLibrary(ExplicitLease);
    const auto Choices=FOGSharedReferenceLibrary::Find(
        Action,Context,RigProfile,AnatomyProfile,Capabilities,Count,Role,GetMotionHost());
    const FName Pin=RequiredSourceClip.IsNone()?NAME_None:FOGSharedReferenceLibrary::CanonicalId(RequiredSourceClip,GetMotionHost());
    if (!RequiredSourceClip.IsNone() && Pin.IsNone()) return false;
    bool bDeclaredAction=false;
    TSet<FName> DeclaredClips;
    if (!SharedLibrary.IsNull())
    {
        if (!Explicit) return false;
        for (const auto& Choice:Explicit->Motions)
            if (Choice.GameplayAction==Action && Choice.CompatibleRigProfile==RigProfile &&
                (Choice.GameplayContext.IsNone() || Choice.GameplayContext==Context) &&
                Choice.RequiredParticipants==Count && (Count==1 ? Choice.SceneRole.IsNone() : Choice.SceneRole==Role))
            {
                bDeclaredAction=true;
                DeclaredClips.Add(FOGSharedReferenceLibrary::CanonicalId(Choice.SourceClipId,GetMotionHost()));
            }
    }
    // Source-authentic presentation variation is best-effort and scoped to
    // the top authored priority. Failed alternate meshes/clip loads fall back
    // to the original complete ordering, without affecting pinned combat.
    const bool bRotate=!AvoidPreviousPresentation.IsNone() &&
        RequiredSourceClip.IsNone() && Count==1 && Choices.Num()>1;
    const int32 Passes=bRotate?2:1;
    for(int32 Pass=0;Pass<Passes;++Pass)
    for (const auto& Entry:Choices)
    {
        if (bRotate && Pass==0 &&
            (Entry.Priority!=Choices[0].Priority ||
             Entry.SourceClipId==AvoidPreviousPresentation))
            continue;
        if (!Pin.IsNone() && Pin!=Entry.SourceClipId) continue;
        if (Entry.bUsesRootMotion || (!Entry.ContactNotify.IsNone() && Entry.ContactSeconds<0)) continue; // Existing collision-authorized native root path remains authoritative.
        // An existing local semantic override remains authoritative.
        if (bDeclaredAction && !DeclaredClips.Contains(Entry.SourceClipId)) continue;
        if (Automatic)
        {
            if (Automatic->Unsupported.Contains(Entry.SourceClipId)) continue;
            const auto Prepared=FOGSharedPacket::Prepare(Entry.SourceClipId,GetMotionHost(),GetWorld(),Automatic->Stream,Error);
            if (!Automatic->StillOwned() || Prepared==EOGOriginalPreparation::Waiting)
            { Automatic->bWaiting=true; return false; }
            if (Prepared!=EOGOriginalPreparation::Resident)
            { Automatic->Unsupported.Add(Entry.SourceClipId); continue; }
        }
        auto RouteLease=FOGDefinitionConsumerLease::ForCatalogSource(GetMotionHost(),Entry.SourceCatalogOwner,Error);
        if (!RouteLease) continue;
        TUniquePtr<FOGDefinitionConsumerLease> ClipLease;
        auto Clip=FOGSharedReferenceLibrary::Load(Entry.SourceClipId,Error,GetMotionHost(),&ClipLease);
        if (Clip && ClipLease && PrepareReference(*Clip,OutMapping,Error))
        {
            if (OutLeases) { OutLeases->Add(MoveTemp(RouteLease)); OutLeases->Add(MoveTemp(ClipLease)); }
            OutEntry=Entry; OutClip=MoveTemp(Clip); return true;
        }
        if (Automatic) Automatic->Unsupported.Add(Entry.SourceClipId);
    }
    return false;
}
TArray<FName> UOGSharedMotionControllerComponent::GetSharedSourceMotionIds() const
{
    TArray<FName> Ids=FOGSharedReferenceLibrary::GetClipIds(GetMotionHost());
    TUniquePtr<FOGDefinitionConsumerLease> ExplicitLease;
    const UOGSharedMotionLibrary* Libraries[]={
        ResolveExplicitLibrary(ExplicitLease),FOGSharedMotionResolver::GetInstalledLibrary()};
    for (const UOGSharedMotionLibrary* Library:Libraries)
        if (Library) for (const auto& Entry:Library->Motions)
            if (!Entry.SourceClipId.IsNone() && !Entry.NativeSequence.IsNull())
                Ids.AddUnique(Entry.SourceClipId);
    Ids.Sort([](FName A,FName B){ return A.LexicalLess(B); });
    return Ids;
}
bool UOGSharedMotionControllerComponent::PlaySharedSourceMotion(FName Id,bool Loop)
{
    if (bAppearanceRetired || Id.IsNone()) return false;
    FString Error;
    TUniquePtr<FOGDefinitionConsumerLease> ClipLease;
    auto Clip=FOGSharedReferenceLibrary::Load(Id,Error,GetMotionHost(),&ClipLease);
    TArray<TArray<FOGReferenceBoneConnection>> Mapping;
    if (Clip && PrepareReference(*Clip,Mapping,Error))
    {
        FOGSharedMotionEntry Entry; Entry.SourceClipId=Id; Entry.MotionId=Id;
        Entry.GameplayAction=FName(*(TEXT("Library.Source.")+Id.ToString()));
        Entry.bLoop=Loop;
        TArray<TUniquePtr<FOGDefinitionConsumerLease>> Leases;
        if (!ClipLease) return false;
        Leases.Add(MoveTemp(ClipLease));
        return StartReference(Entry,MoveTemp(Clip),MoveTemp(Mapping),MoveTemp(Leases));
    }
    TUniquePtr<FOGDefinitionConsumerLease> ExplicitLease;
    const UOGSharedMotionLibrary* Libraries[]={
        ResolveExplicitLibrary(ExplicitLease),FOGSharedMotionResolver::GetInstalledLibrary()};
    for (const UOGSharedMotionLibrary* Library:Libraries)
    {
        if (!Library) continue;
        for (const auto& Entry:Library->Motions)
        {
            if (Entry.SourceClipId!=Id || Entry.NativeSequence.IsNull()) continue;
            const FName Context=Entry.GameplayContext.IsNone()?FName(TEXT("Library")):Entry.GameplayContext;
            // Retain the requested original identity even when other motions share its semantic route.
            if (!PlayResolvedAction(Entry.GameplayAction,Context,false,
                Entry.RequiredParticipants,Entry.SceneRole,Id)) continue;
            bLooping=Loop;
            // Forced looping is presentation-only: never turn completion into
            // a fabricated authoritative combat contact.
            if (Loop) bNaturalCompletionContact=false;
            for (const auto& Part:PlayingDriverParts)
                if (auto* Node=CookedNode(*this,Part)) Node->SetLooping(Loop);
            return true;
        }
    }
    return false;
}
bool UOGSharedMotionControllerComponent::StartReference(const FOGSharedMotionEntry& Entry,
    TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe> Clip,TArray<TArray<FOGReferenceBoneConnection>>&& Mapping,
    TArray<TUniquePtr<FOGDefinitionConsumerLease>>&& Leases,FMatchedStart* Match)
{
    if (bAppearanceRetired || bRetiringPlayback || !Clip || Mapping.Num()!=RegisteredParts.Num()) return false;
    const float Duration=FMath::Max(Clip->Duration,1.f/Clip->Rate);
    const float Start=Match?Match->Resume*Entry.PlayRate:0.f;
    if (!FMath::IsFinite(Start) || Start<0 || !FMath::IsFinite(Duration) || Duration<=0 ||
        (Entry.bLoop && Entry.ContactSeconds>=0 && (static_cast<double>(Start)-Entry.ContactSeconds)/Duration>MAX_int32))
        return false;
    // Every native part is checked before interrupting the previous action.
    const auto ActualParts=RegisteredParts;
    StopAction();
    if (bAppearanceRetired || RegisteredParts!=ActualParts) return false;
    const auto Generation=PlaybackGeneration;
    ActiveMotionLeases=MoveTemp(Leases); ObserveMotionLifetime();
    ReferenceClip=MoveTemp(Clip); ReferenceMappings=MoveTemp(Mapping);
    for (USkeletalMeshComponent* Part:ActualParts)
    {
        if (!IsValid(Part) || !Part->IsRegistered() || !Part->GetSkeletalMeshAsset())
        { StopAction(); return false; }
        FReferencePartRestore Saved; Saved.Part=Part; Saved.Mesh=Part->GetSkeletalMeshAsset();
        Saved.Mode=static_cast<uint8>(Part->GetAnimationMode());
        Saved.PreviousClass=TStrongObjectPtr<UClass>(Part->GetAnimClass());
        Saved.Leader=Part->LeaderPoseComponent.Get();
        if (auto* Node=Part->GetSingleNodeInstance())
        {
            Saved.PreviousAsset=TStrongObjectPtr<UAnimationAsset>(Node->GetCurrentAsset());
            Saved.Rate=Node->GetPlayRate(); Saved.Position=Node->GetCurrentTime();
            Saved.bLoop=Node->IsLooping(); Saved.bWasPlaying=Node->IsPlaying();
        }
        const int32 At=ReferenceRestores.Add(MoveTemp(Saved));
        Part->SetLeaderPoseComponent(nullptr);
        if (PlaybackGeneration!=Generation) return false;
        if (!IsValid(Part) || Part->GetSkeletalMeshAsset()!=ReferenceRestores[At].Mesh.Get())
        { StopAction(); return false; }
        Part->SetAnimInstanceClass(UOGSharedReferenceAnimInstance::StaticClass());
        if (PlaybackGeneration!=Generation) return false;
        if (!IsValid(Part) || Part->GetSkeletalMeshAsset()!=ReferenceRestores[At].Mesh.Get())
        { StopAction(); return false; }
        auto* Instance=Cast<UOGSharedReferenceAnimInstance>(Part->GetAnimInstance());
        ReferenceRestores[At].Instance=Instance;
        if (!Instance) { StopAction(); return false; }
    }
    bPlaying=true; bLooping=Entry.bLoop; PlaybackRate=Entry.PlayRate;
    CurrentContext=Entry.GameplayContext; bPortablePresentation=IsPortablePresentation(Entry) && !CurrentContext.IsNone();
    SequenceSeconds=Duration;
    CurrentAction=Entry.GameplayAction; CurrentMotionId=Entry.MotionId; CurrentSourceClipId=ReferenceClip->Id;
    AuthoredMorphTracks=Entry.MorphTracks;
    bHasContact=Entry.ContactSeconds>=0; SourceContactSeconds=Entry.ContactSeconds;
    bNaturalCompletionContact=Entry.bNaturalCompletionContact && !Entry.bLoop && !bHasContact;
    ElapsedSeconds=0; LastContactCycle=-1; bSceneTimeLocked=false;
    if (Match)
    {
        // Enter the exact selected phase before the first pose, adaptation
        // query or listener callback. No intermediate frame at time zero.
        ElapsedSeconds=Match->Resume;
        if (ElapsedSeconds>0 && bHasContact && Start>=SourceContactSeconds)
            LastContactCycle=bLooping?FMath::FloorToInt((Start-SourceContactSeconds)/Duration):0;
        if (!bLooping && Start>=Duration) bNaturalCompletionContact=false;
        bMatchedReference=Match->Duration>0;
        ReferenceTransitionPoses=MoveTemp(Match->Outgoing);
        ReferenceEarlierPoses=MoveTemp(Match->Earlier);
        ReferenceIntervals=MoveTemp(Match->Intervals);
        ReferenceTransitionDuration=Match->Duration;
        ReferenceTransitionElapsed=0;
    }
    UpdateReferencePose(); if (!bPlaying || Generation!=PlaybackGeneration) return false;
    if (Match) ApplyMorphOverlays();
    if (!bPlaying || Generation!=PlaybackGeneration) return false;
    SetComponentTickEnabled(true); const uint64 StartedGeneration=PlaybackGeneration;
    OnNativeMotionStarted.Broadcast(this,StartedGeneration);
    return bPlaying && PlaybackGeneration==StartedGeneration;
}
namespace
{
FTransform BlendMeasuredPose(const FTransform& From,const FTransform& To,const FTransform* Earlier,
    double Interval,double Elapsed,double Duration)
{
    const double T=FMath::Clamp(Elapsed/Duration,0.,1.);
    const double Alpha=T*T*(3.-2.*T);
    FTransform Blended;
    Blended.Blend(From,To,Alpha);
    Blended.NormalizeRotation();
    if (!Earlier || Interval<=0 || T<=0 || T>=1) return Blended;
    // Cubic outgoing tangent. Its derivative begins at the measured
    // velocity and decays to zero as the live incoming sample takes over.
    const double Tangent=Elapsed*FMath::Square(1.-T)/Interval;
    FTransform Result=Blended;
    Result.AddToTranslation((From.GetTranslation()-Earlier->GetTranslation())*Tangent);
    FQuat Delta=(From.GetRotation()*Earlier->GetRotation().Inverse()).GetNormalized();
    if (Delta.W<0.) Delta=FQuat(-Delta.X,-Delta.Y,-Delta.Z,-Delta.W);
    const FVector Axis(Delta.X,Delta.Y,Delta.Z);
    const double Angle=2.*FMath::Atan2(Axis.Size(),Delta.W)*Tangent;
    if (!Axis.IsNearlyZero() && FMath::IsFinite(Angle))
        Result.SetRotation((FQuat(Axis.GetSafeNormal(),Angle)*Blended.GetRotation()).GetNormalized());
    return Result.IsValid()?Result:Blended;
}
}
void UOGSharedMotionControllerComponent::UpdateReferencePose()
{
    if (!ReferenceClip) return;
    const double Raw=static_cast<double>(ElapsedSeconds)*PlaybackRate;
    const double Time=bLooping && SequenceSeconds>0 ? FMath::Fmod(Raw,static_cast<double>(SequenceSeconds)) : Raw;
    for (int32 I=0; I<ReferenceRestores.Num(); ++I)
    {
        auto* Part=ReferenceRestores[I].Part.Get();
        auto* Instance=ReferenceRestores[I].Instance.Get();
        if (!Part || !Instance || Part->GetAnimInstance()!=Instance ||
            ReferenceRigs[I].Mesh.Get()!=Part->GetSkeletalMeshAsset())
        { StopAction(); return; }
        TArray<FTransform> Pose;
        if (!ReferenceRigs[I].Evaluate(*ReferenceClip,ReferenceMappings[I],Time,Pose))
        { StopAction(); return; }
        if (ReferenceTransitionDuration>0 && ReferenceTransitionElapsed<ReferenceTransitionDuration &&
            ReferenceTransitionPoses.IsValidIndex(I) && ReferenceTransitionPoses[I].Num()==Pose.Num())
        {
            const bool Measured=ReferenceEarlierPoses.IsValidIndex(I) && ReferenceEarlierPoses[I].Num()==Pose.Num() &&
                ReferenceIntervals.IsValidIndex(I) && ReferenceIntervals[I]>0;
            for (int32 Bone=0;Bone<Pose.Num();++Bone)
                Pose[Bone]=BlendMeasuredPose(ReferenceTransitionPoses[I][Bone],Pose[Bone],
                    Measured?&ReferenceEarlierPoses[I][Bone]:nullptr,Measured?ReferenceIntervals[I]:0.,
                    ReferenceTransitionElapsed,ReferenceTransitionDuration);
        }
        if (bMatchedReference)
        {
            auto& History=ReferenceRestores[I];
            if (ElapsedSeconds<History.LatestSeconds)
            { History.EarlierSample.Reset(); History.EarlierSeconds=-1.; }
            else if (ElapsedSeconds>History.LatestSeconds)
            {
                Swap(History.EarlierSample,History.LatestSample);
                History.EarlierSeconds=History.LatestSeconds;
            }
            History.LatestSample=Pose; History.LatestSeconds=ElapsedSeconds;
        }
        FString AdaptationError;
        // Adaptation is an additional authored presentation layer. On an
        // unavailable physical target/source, retain the original valid pose;
        // never mint a contact or stop the canonical action to conceal it.
        UOGSharedPoseAdaptationReceiver::ApplyReferencePose(*this,*Part,Pose,AdaptationError);
        FOGSharedPoseFrame Face;
        if (UOGCharacterAppearanceComponent::CaptureNativeExpressionPose(*this,*Part,Face,AdaptationError) &&
            Face.IsAvailable()) FOGSharedPoseMath::ApplyFrame(Face,Pose,AdaptationError);
        Instance->SetSharedPose(Pose);
    }
    if (ReferenceTransitionElapsed>=ReferenceTransitionDuration)
    { ReferenceTransitionPoses.Reset(); ReferenceEarlierPoses.Reset(); ReferenceIntervals.Reset(); }
}
void UOGSharedMotionControllerComponent::RestoreReferencePose()
{
    for (auto& Saved:ReferenceRestores)
    {
        auto* Part=Saved.Part.Get();
        if (!Part || (Saved.Instance.IsValid() ? Part->GetAnimInstance()!=Saved.Instance.Get() :
            Part->GetAnimClass()!=UOGSharedReferenceAnimInstance::StaticClass())) continue;
        if (Part->GetSkeletalMeshAsset()!=Saved.Mesh.Get())
        {
            // A real form/wardrobe replacement owns the new rig; never replay an old-rig asset on it.
            Part->SetAnimationMode(EAnimationMode::AnimationSingleNode);
            Part->Stop();
            continue;
        }
        if (static_cast<EAnimationMode::Type>(Saved.Mode)==EAnimationMode::AnimationSingleNode)
        {
            Part->SetAnimationMode(EAnimationMode::AnimationSingleNode);
            if (Saved.PreviousAsset.IsValid())
            {
                Part->PlayAnimation(Saved.PreviousAsset.Get(),Saved.bLoop);
                Part->SetPosition(Saved.Position,false); Part->SetPlayRate(Saved.Rate);
                if (!Saved.bWasPlaying) Part->Stop();
            }
        }
        else
        {
            Part->SetAnimInstanceClass(Saved.PreviousClass.Get());
            Part->SetAnimationMode(static_cast<EAnimationMode::Type>(Saved.Mode));
        }
        Part->SetLeaderPoseComponent(Saved.Leader.Get());
    }
    ReferenceRestores.Reset(); ReferenceMappings.Reset(); ReferenceClip.Reset();
    bMatchedReference=false; ReferenceEarlierPoses.Reset(); ReferenceIntervals.Reset();
    ReferenceTransitionPoses.Reset(); ReferenceTransitionElapsed=ReferenceTransitionDuration=0;
}

bool UOGSharedMotionControllerComponent::PlayMatchedReference(FName Action,FName Context,const FOGSharedMotionSelection& Required,
    double SourceSeconds,double TransitionSeconds)
{
    if (Action.IsNone() || Context.IsNone() || !Required.IsSet() || !FMath::IsFinite(SourceSeconds) || SourceSeconds<0 ||
        !FMath::IsFinite(TransitionSeconds) || TransitionSeconds<0 || IsSceneTimeLocked() || ActiveCombatReceipt.IsValid()) return false;
    const auto Source=Required;
    const uint64 Before=PlaybackGeneration,BeforeRig=NativeRigRevision;
    FOGSharedMotionEntry Entry; TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe> Clip;
    TArray<TArray<FOGReferenceBoneConnection>> Mapping; TArray<TUniquePtr<FOGDefinitionConsumerLease>> Leases; FString Error;
    if (!FindReference(Action,Context,1,NAME_None,Entry,Clip,Mapping,Error,Source.Clip,NAME_None,&Leases) || !Clip ||
        Before!=PlaybackGeneration || BeforeRig!=NativeRigRevision || IsSceneTimeLocked() ||
        ActiveCombatReceipt.IsValid() || bPlayingQueuedCombat || !CombatQueue.IsEmpty() ||
        !(FOGSharedMotionSelection::Reference(Entry,*Clip)==Source) ||
        Entry.bUsesRootMotion || Entry.bContainsMatureContent || !Entry.AuthoredSceneId.IsNone() || Entry.ContactSeconds>=0 ||
        !Entry.ContactNotify.IsNone() || Entry.bNaturalCompletionContact || SourceSeconds>=Clip->Duration) return false;
    const double Resume=SourceSeconds/Entry.PlayRate;
    if (!FMath::IsFinite(Resume) || Resume>MAX_flt) return false;
    FMatchedStart Match; Match.Resume=static_cast<float>(Resume); Match.Duration=TransitionSeconds;
    if (TransitionSeconds>0)
    {
        for (int32 I=0;I<RegisteredParts.Num();++I)
        {
            auto* Part=RegisteredParts[I].Get();
            if (!Part) return false;
            TArray<FTransform> Pose,Earlier; double Interval=0;
            const auto* History=ReferenceRestores.IsValidIndex(I)?&ReferenceRestores[I]:nullptr;
            if (bMatchedReference && History && History->Part.Get()==Part && History->Mesh.Get()==Part->GetSkeletalMeshAsset() &&
                History->Instance.IsValid() && History->Instance.Get()==Part->GetAnimInstance() && !History->LatestSample.IsEmpty())
            {
                Pose=History->LatestSample;
                if (History->EarlierSeconds>=0 && History->EarlierSeconds<History->LatestSeconds)
                { Earlier=History->EarlierSample; Interval=History->LatestSeconds-History->EarlierSeconds; }
            }
            else if (!ReadActualNativePose(Part,Pose)) return false;
            for (const auto& Bone:Pose) if (!Bone.IsValid() || Bone.GetScale3D().GetMin()<=SMALL_NUMBER) return false;
            Match.Outgoing.Add(MoveTemp(Pose)); Match.Earlier.Add(MoveTemp(Earlier)); Match.Intervals.Add(Interval);
        }
    }
    return StartReference(Entry,MoveTemp(Clip),MoveTemp(Mapping),MoveTemp(Leases),&Match);
}
bool UOGSharedMotionControllerComponent::ReadActualNativePose(USkeletalMeshComponent* Part,TArray<FTransform>& Out)
{
    Out.Reset(); if (!IsValid(Part) || !Part->IsRegistered() || !Part->GetSkeletalMeshAsset()) return false;
    TSet<USkeletalMeshComponent*> Seen; auto* Driver=Part;
    while (Driver->LeaderPoseComponent.IsValid())
    {
        if (Seen.Contains(Driver)) return false; Seen.Add(Driver);
        auto* Leader=Cast<USkeletalMeshComponent>(Driver->LeaderPoseComponent.Get());
        if (!IsValid(Leader) || !Leader->IsRegistered() || !HaveIdenticalReferencePose(Part,Leader)) return false;
        Driver=Leader;
    }
    Out=Driver->GetBoneSpaceTransforms();
    return Out.Num()==Part->GetSkeletalMeshAsset()->GetRefSkeleton().GetNum();
}

bool UOGSharedMotionControllerComponent::EnqueueCombatAction(FName Action,
    const FOGEntityId& Battle,const FOGEntityId& Receipt)
{
    if (!IsInGameThread() || !Battle.IsValid() || !Receipt.IsValid() || Action.IsNone()) return false;
    if (CombatScope==Battle && CombatReceipts.Contains(Receipt)) return true;
    if (bSceneTimeLocked && !bPlayingQueuedCombat) return false;
    if (!CanPlayAction(Action,TEXT("Combat"),false,1,NAME_None)) return false;
    // A coordinated scene owns its current playback until it explicitly exits.
    if (bPlaying && !bPlayingQueuedCombat && !CurrentAction.ToString().StartsWith(TEXT("Traversal.")) &&
        !CurrentAction.ToString().StartsWith(TEXT("Combat."))) return false;
    if (CombatScope!=Battle)
    {
        const bool StopOld=bPlayingQueuedCombat;
        CombatQueue.Reset(); CombatReceipts.Reset(); CombatScope=Battle;
        if (StopOld) { TGuardValue<bool> Preserve(bPreserveCombatQueue,true); StopAction(); }
    }
    CombatReceipts.Add(Receipt);
    FQueuedCombatMotion Queued; Queued.Action=Action; Queued.Receipt=Receipt; CombatQueue.Add(Queued);
    if (!bPlaying || bLooping || CurrentAction.ToString().StartsWith(TEXT("Traversal.")))
        return StartNextCombatMotion();
    SetComponentTickEnabled(true); return true;
}
bool UOGSharedMotionControllerComponent::StartNextCombatMotion()
{
    while (!CombatQueue.IsEmpty())
    {
        const auto Next=CombatQueue[0]; CombatQueue.RemoveAt(0);
        TGuardValue<bool> Preserve(bPreserveCombatQueue,true);
        if (PlayAction(Next.Action,TEXT("Combat"),false,1,NAME_None))
        { bPlayingQueuedCombat=true; ActiveCombatReceipt=Next.Receipt; bLooping=false; return true; }
        UE_LOG(LogTemp,Warning,TEXT("Accepted combat motion %s became unavailable for the current rig."),*Next.Action.ToString());
    }
    return false;
}
void UOGSharedMotionControllerComponent::CancelCombatActions(const FOGEntityId& Battle)
{
    if (CombatScope!=Battle) return;
    const bool StopCurrent=bPlayingQueuedCombat;
    CombatQueue.Reset(); CombatReceipts.Reset(); CombatScope=FOGEntityId();
    if (StopCurrent) StopAction();
}
bool UOGSharedMotionControllerComponent::EnqueueCombatCue(FName Cue,const FOGEntityId& Battle,
    const FOGEntityId& Action,const FOGEntityId& Subject)
{
    if (!Action.IsValid() || !Subject.IsValid()) return false;
    const FString Text=TEXT("presentation|")+Action.ToString()+TEXT("|")+Subject.ToString()+TEXT("|")+Cue.ToString();
    FGuid Id; FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,Id);
    return EnqueueCombatAction(Cue,Battle,FOGEntityId(Id));
}

bool UOGSharedMotionControllerComponent::StartImmediateCombatAction(FName Action,
    const FOGEntityId& Battle,const FOGEntityId& Receipt)
{
    if (!IsInGameThread() || !Battle.IsValid() || !Receipt.IsValid() || Action.IsNone()) return false;
    if (CombatScope==Battle && CombatReceipts.Contains(Receipt) &&
        (ActiveCombatReceipt==Receipt || !CombatQueue.ContainsByPredicate([&](const auto& Entry){return Entry.Receipt==Receipt;}))) return true;
    if ((bSceneTimeLocked && !bPlayingQueuedCombat) || !CanPlayAction(Action,TEXT("Combat"),false,1,NAME_None)) return false;
    if (bPlaying && !bPlayingQueuedCombat && !CurrentAction.ToString().StartsWith(TEXT("Traversal.")) &&
        !CurrentAction.ToString().StartsWith(TEXT("Combat."))) return false;
    if (CombatScope!=Battle) CombatReceipts.Reset();
    CombatQueue.Reset(); CombatScope=Battle;
    TGuardValue<bool> Preserve(bPreserveCombatQueue,true);
    if (!PlayAction(Action,TEXT("Combat"),false,1,NAME_None)) return false;
    CombatReceipts.Add(Receipt); ActiveCombatReceipt=Receipt; bPlayingQueuedCombat=true; return true;
}
void UOGSharedMotionControllerComponent::StopOwnedPresentationAction(uint64 ExpectedGeneration)
{
    if (!IsPlayingAction() || bPlayingQueuedCombat || GetPlaybackGeneration() != ExpectedGeneration) return;
    TGuardValue<bool> Preserve(bPreserveCombatQueue, true);
    StopAction();
    StartNextCombatMotion();
}

void UOGSharedMotionControllerComponent::CancelCombatAction(const FOGEntityId& Battle,const FOGEntityId& Receipt)
{
    if (CombatScope!=Battle || !Receipt.IsValid()) return;
    CombatQueue.RemoveAll([&](const auto& Entry){return Entry.Receipt==Receipt;});
    if (bPlayingQueuedCombat && ActiveCombatReceipt==Receipt)
    { TGuardValue<bool> Preserve(bPreserveCombatQueue,true); StopAction(); StartNextCombatMotion(); }
}

bool UOGSharedMotionControllerComponent::IsCombatMotionPending(const FOGEntityId& Receipt) const
{ return Receipt.IsValid() && ((bPlayingQueuedCombat && ActiveCombatReceipt==Receipt) ||
    CombatQueue.ContainsByPredicate([&](const auto& Entry){return Entry.Receipt==Receipt;})); }

FName UOGSharedMotionControllerComponent::ResolveSourceMorph(FName Source) const
{ const auto* Native=SharedSourceMorphAliases.Find(Source); return Native?*Native:Source; }
bool UOGSharedMotionControllerComponent::SetSourceMorphLayer(FName Layer,FName Source,float Weight)
{ return SetMorphLayer(Layer,ResolveSourceMorph(Source),Weight); }

void UOGSharedMotionControllerComponent::CompleteCombatAction(const FOGEntityId& Battle,const FOGEntityId& Receipt)
{
    if (CombatScope!=Battle || !Receipt.IsValid()) return;
    CombatQueue.RemoveAll([&](const auto& Entry){return Entry.Receipt==Receipt;});
    if (!bPlayingQueuedCombat || ActiveCombatReceipt!=Receipt) return;
    const FName Action=CurrentAction,Motion=CurrentMotionId;
    { TGuardValue<bool> Preserve(bPreserveCombatQueue,true); StopAction(); }
    const uint64 Generation=PlaybackGeneration;
    { TGuardValue<FOGEntityId> Finished(FinishingCombatReceipt,Receipt);
      OnNativeMotionFinished.Broadcast(this,Action,Motion); OnMotionFinished.Broadcast(Action,Motion); }
    if (!bPlaying && PlaybackGeneration==Generation) StartNextCombatMotion();
}

void UOGSharedMotionControllerComponent::RestoreMorphBaselines()
{
    for (const auto& Saved:MorphBaselines)
        if (auto* Part=Saved.Part.Get(); Part && Part->GetSkeletalMeshAsset()==Saved.Mesh.Get())
            Part->SetMorphTarget(Saved.Morph,Saved.Weight);
    MorphBaselines.Reset(); AppliedMorphs.Reset();
}
bool UOGSharedMotionControllerComponent::HasSourceMorph(FName Source) const
{
    const FName Native=ResolveSourceMorph(Source);
    if (Source.IsNone() || Native.IsNone()) return false;
    for (const USkeletalMeshComponent* Part:RegisteredParts)
        if (Part && Part->GetSkeletalMeshAsset() && Part->GetSkeletalMeshAsset()->FindMorphTarget(Native)) return true;
    return false;
}
