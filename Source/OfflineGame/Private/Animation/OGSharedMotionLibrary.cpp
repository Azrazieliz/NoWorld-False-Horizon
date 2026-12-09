#include "Animation/OGSharedMotionLibrary.h"
#include "UObject/Package.h"

#include "Animation/AnimSequence.h"
#include "Content/OGDefinitionLibrary.h"
#include "UObject/Class.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
// Read authored motion derivatives as content, not compiled character-specific paths.
void ReadPackagedCatalog(UOGSharedMotionLibrary* Library,const TCHAR* RelativePath)
{
    const FString ManifestPath = FPaths::Combine(FPaths::ProjectContentDir(),
        RelativePath);
    FString Source;
    if (!FFileHelper::LoadFileToString(Source, *ManifestPath)) return;
    TSharedPtr<FJsonObject> Root;
    TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Source);
    if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid()) return;
    FString Schema;
    if (!Root->TryGetStringField(TEXT("schema"), Schema) ||
        Schema != TEXT("noworld.shared_motion_catalog.v1")) return;
    const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
    if (!Root->TryGetArrayField(TEXT("motions"), Items) || !Items) return;

    for (const TSharedPtr<FJsonValue>& ItemValue : *Items)
    {
        const TSharedPtr<FJsonObject> Item = ItemValue.IsValid()
            ? ItemValue->AsObject() : nullptr;
        if (!Item.IsValid()) continue;
        const auto ReadName = [&Item](const TCHAR* Key) -> FName
        {
            FString Value;
            return Item->TryGetStringField(Key, Value) ? FName(*Value) : NAME_None;
        };
        FOGSharedMotionEntry Entry;
        Entry.MotionId = ReadName(TEXT("motion_id"));
        Entry.SourceClipId = ReadName(TEXT("source_clip_id"));
        Entry.GameplayAction = ReadName(TEXT("action"));
        Entry.MotionCategory = ReadName(TEXT("category"));
        Entry.GameplayContext = ReadName(TEXT("context"));
        Entry.CompatibleRigProfile = ReadName(TEXT("rig"));
        Entry.AnatomyProfile = ReadName(TEXT("anatomy"));
        Entry.OutfitProfile = ReadName(TEXT("outfit"));
        Entry.RetargetProfile = ReadName(TEXT("retarget"));
        Entry.AuthoredSceneId = ReadName(TEXT("scene_id"));
        Entry.SceneRole = ReadName(TEXT("scene_role"));
        Entry.ContactNotify = ReadName(TEXT("contact_notify"));
        Item->TryGetStringField(TEXT("source_hash"), Entry.SourceObjectHash);
        Item->TryGetStringField(TEXT("source_bundle"), Entry.SourceUnityBundle);
        FString Native;
        Item->TryGetStringField(TEXT("native_sequence"), Native);
        if (Entry.MotionId.IsNone() || Entry.SourceClipId.IsNone() ||
            Entry.GameplayAction.IsNone() || Entry.GameplayContext.IsNone() ||
            Entry.CompatibleRigProfile.IsNone() ||
            !Native.StartsWith(TEXT("/Game/")) || !Native.Contains(TEXT(".")) ||
            Native.Contains(TEXT(".."))) continue;
        Entry.NativeSequence = TSoftObjectPtr<UAnimSequence>(FSoftObjectPath(Native));
        const TArray<TSharedPtr<FJsonValue>>* Caps = nullptr;
        if (Item->TryGetArrayField(TEXT("capabilities"), Caps) && Caps)
            for (const TSharedPtr<FJsonValue>& V : *Caps)
                if (V.IsValid() && V->Type == EJson::String)
                    Entry.RequiredCapabilities.Add(FName(*V->AsString()));
        // Deprecated source-authored approval flag is read for old assets only;
        // it is NOT gameplay eligibility or an owner's phone-test verdict.
        Item->TryGetBoolField(TEXT("approved_for_gameplay"), Entry.bApprovedForGameplay);
        // Legacy `adult_restricted` describes source content; it is NOT an
        // independently invented gameplay authorization rule. Honor optional
        // newer content metadata without changing the underlying source.
        Item->TryGetBoolField(TEXT("adult_restricted"), Entry.bAdultRestricted);
        Entry.bContainsMatureContent = Entry.bAdultRestricted;
        Item->TryGetBoolField(TEXT("mature_content"), Entry.bContainsMatureContent);
        Item->TryGetBoolField(TEXT("loop"), Entry.bLoop);
        Item->TryGetBoolField(TEXT("natural_completion_contact"), Entry.bNaturalCompletionContact);
        Item->TryGetBoolField(TEXT("root_motion"), Entry.bUsesRootMotion);
        double Number = 0.;
        if (Item->TryGetNumberField(TEXT("participants"), Number))
        {
            if (!FMath::IsFinite(Number) || Number < 1 || Number > MAX_int32 ||
                FMath::FloorToDouble(Number) != Number) continue;
            Entry.RequiredParticipants = static_cast<int32>(Number);
        }
        if (Item->TryGetNumberField(TEXT("priority"), Number))
            Entry.Priority = FMath::RoundToInt(Number);
        if (Item->TryGetNumberField(TEXT("play_rate"), Number))
            Entry.PlayRate = FMath::Clamp(static_cast<float>(Number), 0.01f, 8.f);
        if (Item->TryGetNumberField(TEXT("contact_seconds"), Number))
            Entry.ContactSeconds = static_cast<float>(Number);
        if (Item->TryGetNumberField(TEXT("movement_speed_cm_s"), Number))
            Entry.MovementSpeedCmPerSecond = static_cast<float>(Number);

        // Optional authored morph curves survive cooking as pure data. They
        // are evaluated alongside the skeletal track without an AnimBP swap.
        const TArray<TSharedPtr<FJsonValue>>* TrackValues = nullptr;
        if (Item->TryGetArrayField(TEXT("morph_tracks"), TrackValues) && TrackValues)
        for (const TSharedPtr<FJsonValue>& TrackValue : *TrackValues)
        {
            const TSharedPtr<FJsonObject> TrackData =
                TrackValue.IsValid() ? TrackValue->AsObject() : nullptr;
            if (!TrackData.IsValid()) continue;
            FOGSharedMorphTrack Track;
            FString Name;
            if (TrackData->TryGetStringField(TEXT("layer"), Name))
                Track.Layer = FName(*Name);
            if (TrackData->TryGetStringField(TEXT("morph"), Name))
                Track.Morph = FName(*Name);
            if (Track.Layer.IsNone() || Track.Morph.IsNone()) continue;
            const TArray<TSharedPtr<FJsonValue>>* Keys = nullptr;
            if (!TrackData->TryGetArrayField(TEXT("keys"), Keys) || !Keys) continue;
            bool bValid = true;
            float PreviousTime = -1.f;
            for (const TSharedPtr<FJsonValue>& KeyValue : *Keys)
            {
                const TSharedPtr<FJsonObject> Key =
                    KeyValue.IsValid() ? KeyValue->AsObject() : nullptr;
                double Time = 0., Weight = 0.;
                if (!Key.IsValid() ||
                    !Key->TryGetNumberField(TEXT("time"), Time) ||
                    !Key->TryGetNumberField(TEXT("weight"), Weight) ||
                    !FMath::IsFinite(Time) || !FMath::IsFinite(Weight) ||
                    Time < 0. || Time <= PreviousTime)
                { bValid = false; break; }
                FOGSharedMorphKey Frame;
                Frame.TimeSeconds = static_cast<float>(Time);
                Frame.Weight = FMath::Clamp(static_cast<float>(Weight), -1.f, 1.f);
                Track.Keys.Add(Frame);
                PreviousTime = Frame.TimeSeconds;
            }
            if (bValid && !Track.Keys.IsEmpty())
                Entry.MorphTracks.Add(MoveTemp(Track));
        }

        // Source catalog owns all indexed originals. Retain the original clip
        // even if legacy tooling marked it unapproved without a phone test.
        Library->Motions.RemoveAll([Id = Entry.MotionId](const FOGSharedMotionEntry& Existing)
            { return Existing.MotionId == Id; });
        Library->Motions.Add(MoveTemp(Entry));
    }
}
}

const UOGSharedMotionLibrary* FOGSharedMotionResolver::GetBuiltInLibrary()
{
    // Non-destructive packaged fallback. A verified authored shared DataAsset
    // can override it; never depend on an Editor-only registry at runtime.
    static UOGSharedMotionLibrary* Installed = nullptr;
    if (!Installed)
    {
        Installed = NewObject<UOGSharedMotionLibrary>(GetTransientPackageAsObject());
        Installed->AddToRoot();
        ReadPackagedCatalog(Installed,TEXT("NoWorld/Animation/LegacyInstalledMotionDerivatives.json"));
        ReadPackagedCatalog(Installed,TEXT("NoWorld/Animation/SharedMotionCatalog.json"));
    }
    return Installed;
}

bool UOGSharedMotionLibrary::ValidateLibrary(FString& Error) const
{
    Error.Reset(); TSet<FName> Ids;
    for (const auto& M:Motions)
    {
        const FString Path=M.NativeSequence.ToSoftObjectPath().GetAssetPathString();
        if (M.MotionId.IsNone() || Ids.Contains(M.MotionId) || M.SourceClipId.IsNone() ||
            M.GameplayAction.IsNone() || M.GameplayContext.IsNone() || M.CompatibleRigProfile.IsNone() ||
            M.RequiredParticipants<1 || !FMath::IsFinite(M.PlayRate) || M.PlayRate<=0 ||
            !FMath::IsFinite(M.ContactSeconds) || !FMath::IsFinite(M.MovementSpeedCmPerSecond) ||
            M.MovementSpeedCmPerSecond<0 || (!M.NativeSequence.IsNull() &&
                (!Path.StartsWith(TEXT("/Game/")) || Path.Contains(TEXT("..")))) ||
            M.NativeSequence.IsNull() ||
            (M.RequiredParticipants>1 && (M.SceneRole.IsNone() || M.AuthoredSceneId.IsNone())) ||
            (M.RequiredParticipants==1 && !M.SceneRole.IsNone()))
        { Error=TEXT("Motion libraries require distinct sourced motions, valid native paths, clocks and scene roles."); return false; }
        Ids.Add(M.MotionId);
        for (const auto& Track:M.MorphTracks)
        {
            if (Track.Layer.IsNone() || Track.Morph.IsNone() || Track.Keys.IsEmpty())
            { Error=TEXT("A shared morph track requires its original layer, morph and keys."); return false; }
            float Previous=-1;
            for (const auto& Key:Track.Keys)
            {
                if (!FMath::IsFinite(Key.TimeSeconds) || !FMath::IsFinite(Key.Weight) || Key.TimeSeconds<0 || Key.TimeSeconds<=Previous)
                { Error=TEXT("Shared morph keys must have finite, strictly increasing source times."); return false; }
                Previous=Key.TimeSeconds;
            }
        }
    }
    return true;
}
bool FOGSharedMotionResolver::ComposeLibraries(const UOGSharedMotionLibrary& Base,
    const TArray<UOGSharedMotionLibrary*>& Extensions,TArray<FOGSharedMotionEntry>& Out,FString& Error)
{
    Out.Reset(); Error.Reset(); TArray<FOGSharedMotionEntry> Candidate=Base.Motions;
    for (const auto* Library:Extensions)
    {
        if (!Library || !Library->ValidateLibrary(Error)) return false;
        for (const auto& M:Library->Motions)
        {
            const auto* Existing=Candidate.FindByPredicate([&](const auto& E){return E.MotionId==M.MotionId;});
            if (Existing)
            {
                if (FOGSharedMotionEntry::StaticStruct()->CompareScriptStruct(Existing,&M,0)) continue;
                Error=TEXT("Conflicting shared source motion ID: ")+M.MotionId.ToString(); return false;
            }
            Candidate.Add(M);
        }
    }
    Candidate.Sort([](const auto& A,const auto& B){return A.MotionId.LexicalLess(B.MotionId);});
    Out=MoveTemp(Candidate); return true;
}
const UOGSharedMotionLibrary* FOGSharedMotionResolver::GetInstalledLibrary()
{
    auto* Definitions=UOGDefinitionLibrary::Get();
    if (!Definitions) return GetBuiltInLibrary();
    TArray<UDataAsset*> Assets; Definitions->List(TEXT("motion"),UOGSharedMotionLibrary::StaticClass(),Assets);
    static UOGSharedMotionLibrary* Installed=nullptr;
    static TWeakObjectPtr<UOGDefinitionLibrary> LibraryOwner;
    static int64 Revision=-1;
    if (!Installed)
    { Installed=NewObject<UOGSharedMotionLibrary>(GetTransientPackageAsObject()); Installed->AddToRoot(); }
    if (LibraryOwner.Get()!=Definitions || Revision!=Definitions->GetRevision())
    {
        TArray<UOGSharedMotionLibrary*> Extensions;
        for (auto* Asset:Assets) Extensions.Add(CastChecked<UOGSharedMotionLibrary>(Asset));
        TArray<FOGSharedMotionEntry> Merged; FString Error;
        if (!ComposeLibraries(*GetBuiltInLibrary(),Extensions,Merged,Error))
        { UE_LOG(LogTemp,Error,TEXT("Shared motion publication rejected: %s"),*Error); return GetBuiltInLibrary(); }
        Installed->RuntimeOrigins.Reset();
        Installed->bRuntimeComposite=true;
        auto RecordOrigins=[&](const UOGSharedMotionLibrary* Source)
        {
            for (const auto& Entry:Source->Motions)
                Installed->RuntimeOrigins.FindOrAdd(Entry.MotionId).Add(
                    const_cast<UOGSharedMotionLibrary*>(Source));
        };
        RecordOrigins(GetBuiltInLibrary());
        for (const auto* Extension:Extensions) RecordOrigins(Extension);
        Installed->Motions=MoveTemp(Merged); LibraryOwner=Definitions; Revision=Definitions->GetRevision();
    }
    return Installed;
}

TUniquePtr<FOGDefinitionConsumerLease> FOGSharedMotionResolver::AcquireEntryLease(
    const UOGSharedMotionLibrary* Library,const FOGSharedMotionEntry& Entry,
    FOGOptionalPackageHost* Host,FString& Error,const FOGDefinitionConsumerLease* ExplicitAuthority)
{
    Error.Reset();
    if (!IsInGameThread() || !Library || Entry.NativeSequence.IsNull()) return nullptr;
    TArray<const UOGSharedMotionLibrary*> Origins;
    if (Library->bRuntimeComposite)
    {
        if (const auto* Sources=Library->RuntimeOrigins.Find(Entry.MotionId))
            for (const auto& Source:*Sources) if (Source.IsValid()) Origins.Add(Source.Get());
    }
    else Origins.Add(Library);
    const auto Path=Entry.NativeSequence.ToSoftObjectPath();
    for (const auto* Source:Origins)
    {
        const auto* Authored=Source->Motions.FindByPredicate([&](const auto& M){return M.MotionId==Entry.MotionId;});
        if (!Authored || !FOGSharedMotionEntry::StaticStruct()->CompareScriptStruct(Authored,&Entry,0)) continue;
        TUniquePtr<FOGDefinitionConsumerLease> Lease;
        if (Source==GetBuiltInLibrary())
            Lease=FOGDefinitionConsumerLease::ForBase(Host,Path,Error);
        else if (Source==Library && ExplicitAuthority &&
            ExplicitAuthority->ValidateAsset(FSoftObjectPath(Source),Error) &&
            ExplicitAuthority->ValidateAsset(Path,Error))
            Lease=ExplicitAuthority->Duplicate(Error);
        else if (auto* Definitions=UOGDefinitionLibrary::Get())
            Lease=Definitions->AcquireAssetConsumer(const_cast<UOGSharedMotionLibrary*>(Source),Host,Error,!Library->bRuntimeComposite);
        else if (!Library->bRuntimeComposite)
            Lease=FOGDefinitionConsumerLease::ForBase(Host,FSoftObjectPath(Source),Error);
        if (Lease && Lease->ValidateAsset(Path,Error)) return Lease;
    }
    if (Error.IsEmpty()) Error=TEXT("Shared motion has no verified authored native asset closure.");
    return nullptr;
}

UAnimSequence* FOGSharedMotionResolver::Resolve(
    const UOGSharedMotionLibrary* Library,
    FName Action, FName RigProfile, FName AnatomyProfile,
    FName OutfitProfile, FName Context,
    const TArray<FName>& Capabilities,
    const TArray<TObjectPtr<USkeletalMeshComponent>>& ActiveParts,
    bool bAdultContextAuthorized, int32 ParticipantCount,
    const FOGSharedMotionEntry** OutEntry, FName SceneRole, FName RequiredSourceClip,
    const FAuthorizeEntry& Authorize)
{
    if (OutEntry) *OutEntry = nullptr;
    if (!Library || Action.IsNone() || RigProfile.IsNone() ||
        ActiveParts.IsEmpty() || ParticipantCount < 1)
        return nullptr;

    // Gameplay authority has already resolved the action before presentation.
    // Keep this legacy parameter for Blueprint/native call-site compatibility;
    // do NOT make an additional blanket adult-content permission decision here.
    (void)bAdultContextAuthorized;
    // Rank real sourced, contextual, exact-rig candidates irrespective of
    // legacy pre-phone-test approval metadata. Skeleton compatibility still
    // prevents assigning a clip to the wrong character/rig.
    // Copy authored rows before native loading can invoke engine callbacks.
    TArray<FOGSharedMotionEntry> Candidates;
    for (const FOGSharedMotionEntry& Entry : Library->Motions)
    {
        if (Entry.MotionId.IsNone() ||
            Entry.SourceClipId.IsNone() || Entry.NativeSequence.IsNull() ||
            Entry.GameplayAction != Action ||
            (!RequiredSourceClip.IsNone() && Entry.SourceClipId != RequiredSourceClip) ||
            Entry.CompatibleRigProfile != RigProfile ||
            (!Entry.AnatomyProfile.IsNone() && Entry.AnatomyProfile != AnatomyProfile) ||
            // Wardrobe is a preference, not a separate authored motion library.
            // Cross-wardrobe derivatives are allowed ONLY if the actual live
            // skeletal component matches the animation's native Skeleton.
            (!Entry.GameplayContext.IsNone() && Entry.GameplayContext != Context) ||
            Entry.RequiredParticipants != ParticipantCount ||
            (ParticipantCount > 1
                ? (SceneRole.IsNone() || Entry.SceneRole != SceneRole ||
                   Entry.AuthoredSceneId.IsNone())
                : !Entry.SceneRole.IsNone()))
            continue;

        bool bMissingCapability = false;
        for (FName Required : Entry.RequiredCapabilities)
        {
            if (!Capabilities.Contains(Required))
            {
                bMissingCapability = true;
                break;
            }
        }
        if (!bMissingCapability) Candidates.Add(Entry);
    }

    Candidates.Sort([](const FOGSharedMotionEntry& A, const FOGSharedMotionEntry& B)
    {
        // Retain authored priority and deterministic source ordering. Exact
        // outfit match is ranked separately in Resolve, before skeleton load.
        const int32 ScoreA = A.Priority * 4 +
            (!A.GameplayContext.IsNone() ? 1 : 0);
        const int32 ScoreB = B.Priority * 4 +
            (!B.GameplayContext.IsNone() ? 1 : 0);
        if (ScoreA != ScoreB) return ScoreA > ScoreB;
        return A.MotionId.LexicalLess(B.MotionId);
    });

    // Prefer exact wardrobe derivative, then wardrobe-neutral clip, then
    // another wardrobe's derivative ONLY when the live skeleton is identical.
    // This eliminates per-wardrobe motion authoring for compatible actors,
    // without substituting animation on the basis of a display name.
    for (int32 OutfitPass = 0; OutfitPass < 3; ++OutfitPass)
    {
        for (const FOGSharedMotionEntry& Entry : Candidates)
        {
            const int32 Class = Entry.OutfitProfile == OutfitProfile ? 0 :
                (Entry.OutfitProfile.IsNone() ? 1 : 2);
            if (Class != OutfitPass) continue;
            FString AuthorityError;
            TUniquePtr<FOGDefinitionConsumerLease> BaseLease;
            if (Authorize) { if (!Authorize(Library,Entry)) continue; }
            else { BaseLease=AcquireEntryLease(Library,Entry,nullptr,AuthorityError); if (!BaseLease) continue; }
            UAnimSequence* Sequence = Entry.NativeSequence.LoadSynchronous();
            if (!Sequence || !Sequence->GetSkeleton() || Sequence->GetPathName()!=Entry.NativeSequence.ToSoftObjectPath().ToString()) continue;
            const auto* Current=Library->Motions.FindByPredicate([&](const auto& M){return M.MotionId==Entry.MotionId;});
            if (!Current || !FOGSharedMotionEntry::StaticStruct()->CompareScriptStruct(Current,&Entry,0)) continue;
            for (const TObjectPtr<USkeletalMeshComponent>& Part : ActiveParts)
            {
                const USkeletalMesh* Mesh = Part ? Part->GetSkeletalMeshAsset() : nullptr;
                if (Mesh && Mesh->GetSkeleton() == Sequence->GetSkeleton())
                {
                    if (OutEntry) *OutEntry = Current;
                    return Sequence;
                }
            }
        }
    }
    return nullptr; // Never synthesize or silently substitute incorrect motion.
}
