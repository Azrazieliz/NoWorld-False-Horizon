#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "Content/OGDefinitionLibrary.h"
#include "OGSharedMotionLibrary.generated.h"

class UAnimSequence;
class USkeletalMeshComponent;
struct FOGReferenceMotionClip;
struct FOGSharedMotionEntry;

/** Reopen binding, never permission to play. The existing resolver and leases
 * must independently select a currently admitted compatible source. */
struct OFFLINEGAME_API FOGSharedMotionSelection
{
    FName Clip,Scene;
    FString Signature;
    /** Independent of a destination rig only for measured original tracks.
     * A cooked asset name or unverified declaration is never sufficient. */
    FString ReferenceTake;
    bool IsSet() const { return !Clip.IsNone() && !Signature.IsEmpty(); }
    bool IsEmpty() const { return Clip.IsNone() && Scene.IsNone() && Signature.IsEmpty() && ReferenceTake.IsEmpty(); }
    bool SameMeasuredTake(const FOGSharedMotionSelection& Other) const
    {
        return IsSet() && Other.IsSet() && Clip==Other.Clip && Scene==Other.Scene &&
            !ReferenceTake.IsEmpty() && ReferenceTake.Equals(Other.ReferenceTake,ESearchCase::CaseSensitive);
    }
    bool operator==(const FOGSharedMotionSelection& Other) const
    { return Clip==Other.Clip && Scene==Other.Scene && Signature==Other.Signature; }
    static FOGSharedMotionSelection Reference(const FOGSharedMotionEntry& Entry,const FOGReferenceMotionClip& Source);
    static FOGSharedMotionSelection Cooked(const TArray<FOGSharedMotionEntry>& Entries,const TArray<UAnimSequence*>& Sequences);
};

/** Native morph-channel animation key sampled alongside body AnimSequences. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSharedMorphKey
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Morph")
    float TimeSeconds = 0.f;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Morph")
    float Weight = 0.f;
};

/** Facial or secondary blendshape track, independent of the main skeletal pose. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSharedMorphTrack
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Morph")
    FName Layer = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Morph")
    FName Morph = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Morph")
    TArray<FOGSharedMorphKey> Keys;
};

/** Canonical semantic source identity. Retargeted clips share a SourceClipId. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSharedMotionEntry
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Identity")
    FName MotionId = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Identity")
    FName SourceClipId = NAME_None;

    /** Runtime-only provenance for decoded original-source catalog routes. */
    FOGContentId SourceCatalogOwner;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Identity")
    FString SourceObjectHash;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Identity")
    FString SourceUnityBundle;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Semantic")
    FName GameplayAction = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Semantic")
    FName MotionCategory = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Semantic")
    FName GameplayContext = NAME_None;

    // These identify rigs / anatomy, never character Versions or owned Manifestations.
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Rig")
    FName CompatibleRigProfile = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Rig")
    FName AnatomyProfile = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Rig")
    FName RetargetProfile = NAME_None;

    /** Original authored multi-participant scene identity. Distinct role
     * tracks may have different source clip IDs but must share this group. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Scene")
    FName AuthoredSceneId = NAME_None;

    /** Distinguishes synchronized scene participant tracks; None for single-actor motions. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Rig")
    FName SceneRole = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Rig")
    FName OutfitProfile = NAME_None; // None = applicable across wardrobes if skeleton matches.

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Rig")
    TArray<FName> RequiredCapabilities;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Native")
    TSoftObjectPtr<UAnimSequence> NativeSequence;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Native")
    float MovementSpeedCmPerSecond = 0.f;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Native")
    float ContactSeconds = -1.f;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Morph")
    TArray<FOGSharedMorphTrack> MorphTracks; // -1 means no authored contact marker.

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Native")
    FName ContactNotify = NAME_None;

    /** Explicit original source evidence that a nonlooping action's natural
     * sequence finish is the authoritative contact, never inferred. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Native")
    bool bNaturalCompletionContact = false;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Native", meta=(ClampMin="0.01", ClampMax="8.0"))
    float PlayRate = 1.f;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Native")
    bool bUsesRootMotion = false;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Native")
    bool bLoop = false;

    /** Deprecated source-authoring field for old serialized DataAssets.
     * Not an owner phone-review verdict and must never gate native playback.
     * Retained so old saved packages deserialize without breaking references. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Legacy")
    bool bApprovedForGameplay = false;

    /** Content classification only, never a separate gameplay-permission rule.
     * Actions and scene state are authorized by the canonical gameplay systems;
     * optional privacy is applied by the character presentation layer. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Content")
    bool bContainsMatureContent = false;

    /** Legacy catalog field retained for asset/Blueprint compatibility.
     * No motion resolver is permitted to interpret it as gameplay exclusion. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Content")
    bool bAdultRestricted = false;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Eligibility", meta=(ClampMin="1"))
    int32 RequiredParticipants = 1;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Eligibility")
    int32 Priority = 0;
};

/** Shared native clip definitions. One semantic action, many exact-skeleton derivatives. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGSharedMotionLibrary : public UDataAsset
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion")
    TArray<FOGSharedMotionEntry> Motions;
    bool ValidateLibrary(FString& Error) const;
private:
    friend class FOGSharedMotionResolver;
    bool bRuntimeComposite=false;
    TMap<FName,TArray<TWeakObjectPtr<UOGSharedMotionLibrary>>> RuntimeOrigins;
};

/** Pure presentation resolution: does not authorize gameplay or change actor state. */
class OFFLINEGAME_API FOGSharedMotionResolver
{
public:
    /** Ready-to-use native clips already present in this production checkout. */
    static const UOGSharedMotionLibrary* GetInstalledLibrary();
    /** Immutable packaged source layer, independent of definition discovery. */
    static const UOGSharedMotionLibrary* GetBuiltInLibrary();
    /** Same merge is used before bundle publication and by every runtime consumer. */
    static bool ComposeLibraries(const UOGSharedMotionLibrary& Base,const TArray<UOGSharedMotionLibrary*>& Extensions,
        TArray<FOGSharedMotionEntry>& Out,FString& Error);

    /** Resolve the exact authored entry origin and protect its native dependency closure. */
    static TUniquePtr<FOGDefinitionConsumerLease> AcquireEntryLease(const UOGSharedMotionLibrary* Library,
        const FOGSharedMotionEntry& Entry,FOGOptionalPackageHost* Host,FString& Error,
        const FOGDefinitionConsumerLease* ExplicitAuthority=nullptr);
    using FAuthorizeEntry=TFunction<bool(const UOGSharedMotionLibrary*,const FOGSharedMotionEntry&)>;
    static UAnimSequence* Resolve(
        const UOGSharedMotionLibrary* Library,
        FName Action,
        FName RigProfile,
        FName AnatomyProfile,
        FName OutfitProfile,
        FName Context,
        const TArray<FName>& Capabilities,
        const TArray<TObjectPtr<USkeletalMeshComponent>>& ActiveParts,
        bool bAdultContextAuthorized,
        int32 ParticipantCount,
        const FOGSharedMotionEntry** OutEntry = nullptr,
        FName SceneRole = NAME_None,
        FName RequiredSourceClip = NAME_None,
        const FAuthorizeEntry& Authorize = {});
};
