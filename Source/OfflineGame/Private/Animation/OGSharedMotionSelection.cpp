#include "Animation/OGSharedMotionControllerComponent.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "Content/OGDefinitionLibrary.h"
#include "Misc/SecureHash.h"

namespace
{
// Length-prefix UTF-8 fields and retain exact float bits. This is a compact
// equality witness for recovery, not an external proof of authenticity.
struct FOriginalTake
{
    FSHA1 Hash;
    void Number(uint32 Value)
    {
        const uint8 Bytes[]={static_cast<uint8>(Value),static_cast<uint8>(Value>>8),
            static_cast<uint8>(Value>>16),static_cast<uint8>(Value>>24)};
        Hash.Update(Bytes,4);
    }
    void Text(const FString& Value)
    {
        FTCHARToUTF8 Bytes(*Value); Number(Bytes.Length());
        Hash.Update(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length());
    }
    void Name(FName Value) { Text(Value.ToString().ToLower()); }
    void Scalar(float Value)
    {
        uint32 Bits=0; FMemory::Memcpy(&Bits,&Value,sizeof(Bits)); Number(Bits);
    }
    void Route(const FOGSharedMotionEntry& E,bool Destination=true)
    {
        Name(E.MotionId); Name(E.SourceClipId); Text(E.SourceCatalogOwner.ToString());
        Text(E.SourceObjectHash); Text(E.SourceUnityBundle);
        Name(E.GameplayAction); Name(E.GameplayContext); Name(E.MotionCategory);
        if (Destination) { Name(E.CompatibleRigProfile); Name(E.AnatomyProfile); Name(E.RetargetProfile); }
        Name(E.AuthoredSceneId); Name(E.SceneRole);
        if (Destination) Name(E.OutfitProfile);
        Number(E.RequiredParticipants);
        if (Destination)
        {
            Number(E.RequiredCapabilities.Num());
            for (const auto Capability:E.RequiredCapabilities) Name(Capability);
        }
        Scalar(E.ContactSeconds); Name(E.ContactNotify); Number(E.bNaturalCompletionContact);
        Scalar(E.PlayRate); Scalar(E.MovementSpeedCmPerSecond); Number(E.bUsesRootMotion); Number(E.bLoop);
        Number(E.MorphTracks.Num());
        for (const auto& Track:E.MorphTracks)
        {
            Name(Track.Layer); Name(Track.Morph); Number(Track.Keys.Num());
            for (const auto& Key:Track.Keys) { Scalar(Key.TimeSeconds); Scalar(Key.Weight); }
        }
    }
    FOGSharedMotionSelection Finish(const FOGSharedMotionEntry& E)
    {
        Hash.Final();
        FSHAHash Signature; Hash.GetHash(Signature.Hash);
        return {E.SourceClipId,E.AuthoredSceneId,Signature.ToString(),FString()};
    }
};
}

FOGSharedMotionSelection FOGSharedMotionSelection::Reference(const FOGSharedMotionEntry& Entry,
    const FOGReferenceMotionClip& Source)
{
    if (Source.Id.IsNone() || Source.Id!=Entry.SourceClipId || Source.PayloadDigest.IsEmpty()) return {};
    FOriginalTake Take; Take.Text(TEXT("reference.v1"));
    Take.Route(Entry); Take.Text(Source.PayloadDigest);
    Take.Scalar(Source.Rate); Take.Scalar(Source.Duration); Take.Number(Source.Frames);
    auto Selected=Take.Finish(Entry);
    FOriginalTake Original;
    Original.Text(TEXT("reference.measured.v1")); Original.Route(Entry,false);
    Original.Text(Source.PayloadDigest); Original.Scalar(Source.Rate);
    Original.Scalar(Source.Duration); Original.Number(Source.Frames);
    Selected.ReferenceTake=Original.Finish(Entry).Signature;
    return Selected;
}

FOGSharedMotionSelection FOGSharedMotionSelection::Cooked(const TArray<FOGSharedMotionEntry>& Entries,
    const TArray<UAnimSequence*>& Sequences)
{
    if (Entries.IsEmpty() || Entries.Num()!=Sequences.Num() || Entries[0].SourceClipId.IsNone()) return {};
    FOriginalTake Take; Take.Text(TEXT("cooked.v1")); Take.Number(Entries.Num());
    for (int32 I=0;I<Entries.Num();++I)
    {
        const auto& Entry=Entries[I];
        const auto* Sequence=Sequences[I];
        if (!IsValid(Sequence) || !IsValid(Sequence->GetSkeleton()) || Entries[0].SourceClipId!=Entry.SourceClipId ||
            Entries[0].AuthoredSceneId!=Entry.AuthoredSceneId) return {};
        Take.Route(Entry);
        Take.Text(Sequence->GetPathName()); Take.Text(Sequence->GetSkeleton()->GetPathName());
        Take.Scalar(Sequence->GetPlayLength());
        if (!Entry.ContactNotify.IsNone())
        {
            const auto* Marker=Sequence->Notifies.FindByPredicate([&](const auto& N){return N.NotifyName==Entry.ContactNotify;});
            Take.Scalar(Marker?Marker->GetTriggerTime():-1.f);
        }
    }
    return Take.Finish(Entries[0]);
}

bool UOGSharedMotionControllerComponent::SelectPerformance(FName Action,FName Context,bool Authorized,
    int32 Count,FName Role,FName RequiredClip,bool Staged,FOGSharedMotionSelection& Out) const
{
    Out={};
    if (!IsInGameThread() || bAppearanceRetired || bRetiringPlayback || RigProfile.IsNone() || Action.IsNone() ||
        Context.IsNone() || ActiveCombatReceipt.IsValid() || FinishingCombatReceipt.IsValid() || bPlayingQueuedCombat ||
        !CombatQueue.IsEmpty() || RegisteredParts.IsEmpty() || Count<1) return false;
    const bool Vary=RequiredClip.IsNone() && Count==1 && (Context==TEXT("Interaction") || Context==TEXT("Traversal"));
    const auto Avoid=Vary?LastPresentationSourceByAction.FindRef(Action):NAME_None;
    FOGSharedMotionEntry Reference;
    TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe> Source;
    TArray<TArray<FOGReferenceBoneConnection>> Mapping;
    FString Error;
    if (FindReference(Action,Context,Count,Role,Reference,Source,Mapping,Error,RequiredClip,Avoid))
    {
        if (!Source) return false;
        Out=FOGSharedMotionSelection::Reference(Reference,*Source);
    }
    else
    {
        TArray<USkeletalMeshComponent*> Drivers;
        TArray<int32> DriverForPart;
        TArray<UAnimSequence*> Sequences;
        TArray<FOGSharedMotionEntry> Entries;
        const TOptional<bool> Root=Staged?TOptional<bool>(false):TOptional<bool>();
        if (!ResolveNativeRigAction(Action,Context,Authorized,Count,Role,RequiredClip,Root,
            Drivers,DriverForPart,Sequences,Entries,Avoid)) return false;
        Out=FOGSharedMotionSelection::Cooked(Entries,Sequences);
    }
    return Out.IsSet() && (RequiredClip.IsNone() || Out.Clip==RequiredClip);
}

bool UOGSharedMotionControllerComponent::SelectStagedPerformance(FName Action,FName Context,bool Authorized,int32 Count,
    FName Role,FOGSharedMotionSelection& Selection) const
{
    FOGSharedMotionSelection Current;
    if ((!Selection.IsEmpty() && !Selection.IsSet()) ||
        !SelectPerformance(Action,Context,Authorized,Count,Role,Selection.Clip,true,Current) ||
        (Selection.IsSet() && !(Current==Selection))) return false;
    Selection=MoveTemp(Current);
    return true;
}

bool UOGSharedMotionControllerComponent::PlayStagedPerformance(FName Action,FName Context,bool Authorized,
    int32 Count,FName Role,const FOGSharedMotionSelection& Selection,float ResumeSeconds)
{
    if (bPermitAuthoritativeRootMotion || !Selection.IsSet()) return false;
    const FName Clip=Selection.Clip;
    if (!PlayResolvedAction(Action,Context,Authorized,Count,Role,Clip,false,&Selection,ResumeSeconds)) return false;
    if (Count==1 && (Context==TEXT("Interaction") || Context==TEXT("Traversal")))
        LastPresentationSourceByAction.Add(Action,Clip);
    return true;
}

void UOGSharedMotionControllerComponent::ListSceneSources(FName Action,FName Context,int32 Count,FName Role,
    TMap<FName,TMap<FName,int32>>& Out) const
{
    Out.Reset();
    if (!IsInGameThread() || bAppearanceRetired || Count<2 || Role.IsNone()) return;
    const auto Admit=[&](const FOGSharedMotionEntry& Entry)
    {
        if (Entry.SourceClipId.IsNone() || Entry.AuthoredSceneId.IsNone() || Entry.SceneRole!=Role ||
            Entry.GameplayAction!=Action || Entry.RequiredParticipants!=Count ||
            (!Entry.GameplayContext.IsNone() && Entry.GameplayContext!=Context) ||
            Entry.CompatibleRigProfile!=RigProfile || (!Entry.AnatomyProfile.IsNone() && Entry.AnatomyProfile!=AnatomyProfile) ||
            Entry.RequiredCapabilities.ContainsByPredicate([&](FName Name){return !Capabilities.Contains(Name);})) return;
        auto& Sources=Out.FindOrAdd(Entry.AuthoredSceneId);
        auto* Existing=Sources.Find(Entry.SourceClipId);
        if (!Existing || Entry.Priority>*Existing) Sources.Add(Entry.SourceClipId,Entry.Priority);
    };
    for (const auto& Entry:FOGSharedReferenceLibrary::Find(Action,Context,RigProfile,AnatomyProfile,
        Capabilities,Count,Role,GetMotionHost())) Admit(Entry);
    TUniquePtr<FOGDefinitionConsumerLease> Lease;
    const UOGSharedMotionLibrary* Libraries[]={ResolveExplicitLibrary(Lease),FOGSharedMotionResolver::GetInstalledLibrary()};
    for (const auto* Library:Libraries) if (Library)
        for (const auto& Entry:Library->Motions) if (!Entry.NativeSequence.IsNull()) Admit(Entry);
}
