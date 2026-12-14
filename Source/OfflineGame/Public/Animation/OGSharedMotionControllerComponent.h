#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Content/OGContentId.h"
#include "Components/ActorComponent.h"
#include "Animation/OGSharedMotionLibrary.h"
#include "Animation/OGSharedReferenceMotion.h"
#include "UObject/StrongObjectPtr.h"
#include "OGSharedMotionControllerComponent.generated.h"

class USkeletalMeshComponent;
struct FOGSharedMotionAcquisition;
struct FOGNativeClimbExit;
class UAnimSequence;
class UAnimationAsset;
class UOGSharedReferenceAnimInstance;
class UOGSharedCookedMotionAnimInstance;
class USkinnedMeshComponent;
class UOGSharedMotionControllerComponent;
class UOGGameCoreSubsystem;
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOGSharedNativeMotionFinished,UOGSharedMotionControllerComponent*,FName,FName);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOGSharedNativeMotionStarted,UOGSharedMotionControllerComponent*,uint64);

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOGSharedMotionSignal, FName, GameplayAction, FName, MotionId);

/**
 * Attach once to a character Actor, not once per Character Version.
 * Register the actual visual skeletal components after character/wardrobe installation.
 * All source selection is delegated to the exact-rig shared animation catalog.
 * Does not change gameplay authority, saves, inventory or ownership.
 */
UCLASS(ClassGroup=(OfflineGame), meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGSharedMotionControllerComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UOGSharedMotionControllerComponent();

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Motion|Shared")
    TSoftObjectPtr<UOGSharedMotionLibrary> SharedLibrary;
    /** Optional direct library authority owned by a composing appearance for this controller lifetime. */
    void SetNativeAssetAuthority(const FOGDefinitionConsumerLease* Authority) { NativeAssetAuthority=Authority; }

    /** The canonical character is attached ONCE. Versions and wardrobes reuse
     * the same shared source bank; only actual mesh/skeleton compatibility
     * chooses the native derivative. No per-Version animation graph. */
    UPROPERTY(BlueprintReadOnly, Category="Motion|Character")
    FOGContentId BoundCharacterIdentity;

    UFUNCTION(BlueprintCallable, Category="Motion|Binding")
    bool BindCanonicalCharacter(const FOGContentId& IdentityId);

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Motion|Character")
    FName RigProfile = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Motion|Character")
    FName AnatomyProfile = FName(TEXT("humanoid"));

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Motion|Character")
    FName OutfitProfile = FName(TEXT("CLOTHED"));

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Motion|Character")
    TArray<FName> Capabilities;

    /** Identical full-bone hierarchy and rest poses permit one driver with leader-pose followers.
     * Otherwise ALL registered parts must accept the exact same clip Skeleton. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Motion|Character")
    bool bUseIdenticalTopologyLeaderPose = false;

    /** Whole-character rig cohorts: each exact reference-pose family has one
     * native clip driver, with all compatible original mesh parts following
     * its pose. Incompatible skeletons get their own authentic clip; no
     * character Version-specific copies or approximate retargeting. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Motion|Character")
    bool bGroupPartsByReferencePose = false;

    /** Keep same source-action phase across independently rigged visual parts. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Motion|Character")
    bool bPhaseLockIndependentParts = true;

    /** Required to apply authored root movement to the owning Character's
     * movement component using collision sweeps; never implicitly authorized. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Motion|Root")
    bool bPermitAuthoritativeRootMotion = false;

    /** A presentation-only contact signal; the combat executor remains authoritative. */
    UPROPERTY(BlueprintAssignable, Category="Motion|Events")
    FOGSharedMotionSignal OnAuthoredContact;

    UPROPERTY(BlueprintAssignable, Category="Motion|Events")
    FOGSharedMotionSignal OnMotionFinished;
    /** Native owners receive the actual controller, including after natural completion. */
    FOGSharedNativeMotionFinished OnNativeMotionFinished;
    /** Emitted only after actual compatible native source playback exists. */
    FOGSharedNativeMotionStarted OnNativeMotionStarted;

    UPROPERTY(BlueprintReadOnly, Category="Motion|State")
    FName CurrentAction = NAME_None;

    UPROPERTY(BlueprintReadOnly, Category="Motion|State")
    FName CurrentMotionId = NAME_None;

    UPROPERTY(BlueprintReadOnly, Category="Motion|State")
    FName CurrentSourceClipId = NAME_None;

    /** Configures existing components only; never constructs or replaces mesh assets. */
    UFUNCTION(BlueprintCallable, Category="Motion|Shared")
    bool RegisterNativeParts(const TArray<USkeletalMeshComponent*>& Parts);

    /** One-call rig + actual skeletal-part binding for every canonical actor.
     * One shared source catalog remains authoritative for ALL Versions/outfits.
     * On failure, rig profiles and existing visual parts remain unchanged.
     * Call BindCanonicalCharacter once when the authoritative identity is known. */
    UFUNCTION(BlueprintCallable, Category="Motion|Binding")
    bool BindNativeRigAndParts(FName InRig, FName InAnatomy, FName InOutfit,
        const TArray<FName>& InCapabilities,
        const TArray<USkeletalMeshComponent*>& InParts);

    UFUNCTION(BlueprintCallable, Category="Motion|Shared")
    void SetCurrentOutfit(FName InOutfitProfile);

    /** Caller must have completed gameplay authority checks and adult context authorization. */
    UFUNCTION(BlueprintCallable, Category="Motion|Shared")
    bool PlayAction(FName GameplayAction, FName Context, bool bAdultContextAuthorized = false,
        int32 ParticipantCount = 1, FName ParticipantRole = NAME_None);

    /** Accepted combat presentation is queued once per real action and battle.
     * Ordinary interaction playback keeps its own source/authorization contract. */
    UFUNCTION(BlueprintCallable,Category="Motion|Combat")
    bool EnqueueCombatAction(FName GameplayAction,const FOGEntityId& BattleId,const FOGEntityId& ActionId);
    UFUNCTION(BlueprintCallable,Category="Motion|Combat")
    void CancelCombatActions(const FOGEntityId& BattleId);
    /** Accepted real-time casts begin now; their physical contact clock must not wait behind queued cues. */
    bool StartImmediateCombatAction(FName GameplayAction,const FOGEntityId& BattleId,const FOGEntityId& ActionId);
    void CancelCombatAction(const FOGEntityId& BattleId,const FOGEntityId& ActionId);
    void CompleteCombatAction(const FOGEntityId& BattleId,const FOGEntityId& ActionId);
    bool IsLoopingAction() const { return bLooping; }
    /** A body swap is not a way to consume or cancel a live contact, queued
     * combat receipt, scene clock or authoritative movement. */
    bool IsIndependentAppearanceBoundary() const;
    /** Stage a contact-free presentation on a hidden replacement controller.
     * Never transfer a combat receipt, synchronized scene or root motion. */
    bool StagePresentationContinuity(const UOGSharedMotionControllerComponent& Previous,bool& bResumed,FString& Error);
    double GetSourcePlaybackSeconds() const { return bPlaying ? static_cast<double>(ElapsedSeconds) * PlaybackRate : 0.; }
    float GetSourceDurationSeconds() const { return bPlaying ? SequenceSeconds : 0.f; }
    /** A visual HP-result cue. Its deduplication ID never enters canonical gameplay state. */
    bool EnqueueCombatCue(FName Cue,const FOGEntityId& BattleId,const FOGEntityId& ActionId,const FOGEntityId& SubjectId);

    /** Every installed source is available by stable identity; no character clip copies. */
    UFUNCTION(BlueprintCallable, Category="Motion|Library")
    bool PlaySharedSourceMotion(FName SourceId, bool bLoop = false);

    UFUNCTION(BlueprintPure, Category="Motion|Library")
    TArray<FName> GetSharedSourceMotionIds() const;

    /** Character-side rig aliases, authored once for the actual rig. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Motion|Character")
    TMap<FName, FName> SharedSourceBoneAliases;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Motion|Character")
    TMap<FName,double> SharedSourceSegmentLengths;

    /** Configure an actual staged part before native registration. Only explicitly authored
     * omissions are permitted, and complete playback must cover every original track. */
    bool ConfigurePartSourceRig(USkeletalMeshComponent* Part,const TMap<FName,FName>& Aliases,
        const TMap<FName,double>& Lengths,const TArray<FName>& Excluded,FString& Error);
    const TMap<FName,FName>& PartSourceAliases(const USkeletalMeshComponent* Part) const;
    const TMap<FName,double>& PartSourceLengths(const USkeletalMeshComponent* Part) const;
    const TArray<FName>* PartExcludedTracks(const USkeletalMeshComponent* Part) const;
    FName ResolvePartSourceBone(const USkeletalMeshComponent* Part,FName Source) const;
    bool HasPartSourceRig(const USkeletalMeshComponent* Part) const;
    uint64 GetNativeRigRevision() const { return NativeRigRevision; }

    /** Pure preflight for synchronized scene start. No actor or animation state changes. */
    UFUNCTION(BlueprintCallable, Category="Motion|Shared")
    bool CanPlayAction(FName GameplayAction, FName Context,
        bool bAdultContextAuthorized = false, int32 ParticipantCount = 1,
        FName ParticipantRole = NAME_None) const;

    /** Pure real-turn preflight: actual source contact or expressly declared
     * natural completion, with compatible authentic rig playback. */
    bool CanResolveTurnContactAction(FName GameplayAction) const;
    bool IsCurrentNaturalCompletionContact() const
    { return bPlaying && bNaturalCompletionContact; }
    bool IsCurrentSourceAuthoredContact() const
    { return bPlaying && bHasContact; }

    /** Pure source query under the no-root policy used by staged interactions. */
    bool PreviewStagedSource(FName Action,FName Context,bool Authorized,int32 Count,
        FName Role,FName& OutSource,FName& OutScene) const;
    /** Empty selects one eligible original; a retained binding must reopen exactly. */
    bool SelectStagedPerformance(FName Action,FName Context,bool Authorized,int32 Count,
        FName Role,FOGSharedMotionSelection& Selection) const;
    /** No-root staged playback only, subject to all ordinary source/rig leases. */
    bool PlayStagedPerformance(FName Action,FName Context,bool Authorized,int32 Count,
        FName Role,const FOGSharedMotionSelection& Selection,float ResumeSeconds=0.f);

    /** Scene preflight: exposes original source identity, never a guessed role match. */
    UFUNCTION(BlueprintCallable, Category="Motion|Shared")
    bool PreviewSourceClipId(FName GameplayAction, FName Context,
        bool bAdultContextAuthorized, int32 ParticipantCount,
        FName ParticipantRole, FName& OutSourceClipId) const;

    /** Authored scene group, not the individual source clip ID. Required to
     * prove synchronized roles are from the SAME genuine source scene. */
    UFUNCTION(BlueprintCallable, Category="Motion|Scene")
    bool PreviewAuthoredSceneId(FName GameplayAction, FName Context,
        bool bAdultContextAuthorized, int32 ParticipantCount,
        FName ParticipantRole, FName& OutSceneId) const;

    /** One global time origin for every participant. Each actor remains independently animated. */
    UFUNCTION(BlueprintCallable, Category="Motion|Shared")
    void SynchronizeToWorldTime(float SceneStartTime);
    /** Resume presentation at an existing source phase without replaying old contact cues. */
    bool RestorePlaybackPhase(float ElapsedGameplaySeconds);

    /** Changes presentation speed continuously without changing authored timing.
     * Zero pauses only this action; canonical World time continues. */
    UFUNCTION(BlueprintCallable, Category="Motion|Shared")
    bool SetExternalPacing(float Rate);

    UFUNCTION(BlueprintPure, Category="Motion|Shared")
    float GetExternalPacing() const { return ExternalPacing; }

    /** An authored facial/secondary morph layer that does not replace body animation. */
    UFUNCTION(BlueprintCallable, Category="Motion|Layers")
    bool SetMorphLayer(FName Layer, FName Morph, float Weight);
    /** Source expression channels connect once to real morph names on a rig. */
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="Motion|Rig") TMap<FName,FName> SharedSourceMorphAliases;
    FName ResolveSourceMorph(FName SourceMorph) const;
    bool HasSourceMorph(FName SourceMorph) const;
    bool SetSourceMorphLayer(FName Layer,FName SourceMorph,float Weight);
    /** Atomically replace one compositing layer over the ordered native parts.
     * Each map is scoped to its exact part, even for equal morph names. */
    bool ReplacePartMorphLayer(FName Layer,TArray<TMap<FName,float>>&& Weights);
    void ReleasePartMorphLayer(FName Layer);

    UFUNCTION(BlueprintCallable, Category="Motion|Layers")
    void ClearMorphLayer(FName Layer);

    UFUNCTION(BlueprintCallable, Category="Motion|Shared")
    void StopAction();

    UFUNCTION(BlueprintPure, Category="Motion|Shared")
    bool IsPlayingAction() const { return bPlaying; }
    uint64 GetPlaybackGeneration() const { return PlaybackGeneration; }
    bool IsSceneTimeLocked() const { return bSceneTimeLocked; }
    FOGEntityId GetActiveCombatReceipt() const { return ActiveCombatReceipt; }
    FOGEntityId GetFinishingCombatReceipt() const { return FinishingCombatReceipt; }
    bool IsDispatchingCombatAuthoredContact(const FOGEntityId& Receipt,FName MotionId) const
    {
        return bPlaying && bHasContact && Receipt.IsValid() && Receipt==ActiveCombatReceipt &&
            MotionId==CurrentMotionId && AuthoredContactGeneration.IsSet() &&
            AuthoredContactGeneration.GetValue()==PlaybackGeneration;
    }
    bool IsDispatchingNaturalCombatPlaybackEnd(const FOGEntityId& Receipt,FName MotionId,
        TOptional<uint64> ExpectedSourceGeneration=TOptional<uint64>()) const
    {
        return Receipt.IsValid() && Receipt==FinishingCombatReceipt &&
            !MotionId.IsNone() && MotionId==NaturalCombatCompletionMotion &&
            NaturalCombatCompletionGeneration.IsSet() &&
            NaturalCombatCompletionGeneration.GetValue()==PlaybackGeneration &&
            (!ExpectedSourceGeneration.IsSet() || ExpectedSourceGeneration.GetValue()==NaturalCombatSourceGeneration);
    }
    bool IsDispatchingNativeMotionCompletion(FName MotionId,uint64 ExpectedSourceGeneration) const
    {
        return !MotionId.IsNone() && MotionId==NaturalCombatCompletionMotion &&
            NaturalCombatCompletionGeneration.IsSet() && NaturalCombatCompletionGeneration.GetValue()==PlaybackGeneration &&
            ExpectedSourceGeneration==NaturalCombatSourceGeneration;
    }
    bool IsDispatchingNaturalCombatCompletion(const FOGEntityId& Receipt,FName MotionId) const
    {
        return bDispatchingAuthoredNaturalContact && IsDispatchingNaturalCombatPlaybackEnd(Receipt,MotionId);
    }
    bool IsCombatMotionPending(const FOGEntityId& Receipt) const;

    UFUNCTION(BlueprintPure, Category="Motion|Shared")
    int32 GetNativePartCount() const { return RegisteredParts.Num(); }
    /** The exact other participant while both original scene tracks are live. */
    UOGSharedMotionControllerComponent* ResolveSceneRole(FName Role) const;
    const TArray<TObjectPtr<USkeletalMeshComponent>>& GetNativeParts() const { return RegisteredParts; }

protected:
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
    virtual void OnComponentDestroyed(bool bDestroyingHierarchy) override;
    virtual void TickComponent(float DeltaSeconds, ELevelTick TickType,
        FActorComponentTickFunction* ThisTickFunction) override;

private:
    friend class UOGCharacterAppearanceComponent;
    friend class UOGNativeNarrativePresenter;
    friend class AOGGate12CharacterPreviewStage;
    friend struct FOGNativeClimbExit;
    // A withdrawn native body cannot be restarted by a stale scene, combat
    // callback or content Blueprint. Its successor has its own controller.
    bool bAppearanceRetired=false;
    void RetireAppearance();
    friend struct FOGSharedSceneLifecycleTestAccess;
    friend struct FOGSharedAnimationRouteLifetimeTestAccess;
    friend class UOGSharedAnimationReceiver;
    friend class FOGSharedMotionMatcher;
    friend class UOGSharedMotionSceneComponent;
    friend class UOGFoundationInteractionHost;
    struct FPartner
    {
        TWeakObjectPtr<UOGSharedMotionControllerComponent> Motion;
        uint64 Generation=0;
    };
    TMap<FName,FPartner> ScenePartners;
    friend class AOGContentPlayableCharacter;
    friend class AOGLuminousV3PlayableCharacter;
    void StopOwnedPresentationAction(uint64 ExpectedGeneration);
    const FOGDefinitionConsumerLease* NativeAssetAuthority=nullptr;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> ActiveMotionLeases;
    TWeakObjectPtr<UOGGameCoreSubsystem> MotionCore;
    FOGOptionalPackageHost* GetMotionHost() const;
    const UOGSharedMotionLibrary* ResolveExplicitLibrary(TUniquePtr<FOGDefinitionConsumerLease>& Lease) const;
    void ObserveMotionLifetime();
    void ReleaseMotionLifetime();
    void HandleCanonicalRuntimeReleasing();
    UPROPERTY(Transient)
    TArray<TObjectPtr<USkeletalMeshComponent>> RegisteredParts;

    UPROPERTY(Transient)
    TArray<TObjectPtr<USkeletalMeshComponent>> PlayingParts;

    /** Only actual animated drivers; followers never replay an extra clip. */
    UPROPERTY(Transient)
    TArray<TObjectPtr<USkeletalMeshComponent>> PlayingDriverParts;

    UPROPERTY(Transient)
    TObjectPtr<USkeletalMeshComponent> CurrentLeader;

    UPROPERTY(Transient)
    TObjectPtr<UAnimSequence> CurrentSequence;

    UPROPERTY(Transient)
    TArray<TObjectPtr<UAnimSequence>> PlayingSequences;

    TArray<float> PlayingSequenceLengths;
    struct FCookedPartRestore
    {
        TWeakObjectPtr<USkeletalMeshComponent> Part;
        TWeakObjectPtr<USkeletalMesh> Mesh;
        TWeakObjectPtr<UOGSharedCookedMotionAnimInstance> Instance;
        TWeakObjectPtr<USkinnedMeshComponent> Leader;
        TStrongObjectPtr<UClass> PreviousClass;
        TStrongObjectPtr<UAnimationAsset> PreviousAsset;
        uint64 Generation=0;
        uint8 Mode=0;
        float Rate=1,Position=0;
        bool bLoop=false,bWasPlaying=false;
    };
    struct FCookedFollowerRestore
    {
        TWeakObjectPtr<USkeletalMeshComponent> Part;
        TWeakObjectPtr<USkeletalMesh> Mesh;
        TWeakObjectPtr<USkinnedMeshComponent> Previous,Assigned;
    };
    TArray<FCookedPartRestore> CookedRestores;
    TArray<FCookedFollowerRestore> CookedFollowers;
    bool StartCookedPart(USkeletalMeshComponent* Part,UAnimSequence* Sequence,float Rate);
    void AttachCookedFollower(USkeletalMeshComponent* Part,USkeletalMeshComponent* Leader);
    void RestoreCookedPose();

    struct FQueuedCombatMotion { FName Action; FOGEntityId Receipt; };
    TArray<FQueuedCombatMotion> CombatQueue;
    // Presentation-only history. Exactly one original source take is selected
    // per whole-character action; combat and authored scenes never use it.
    TMap<FName, FName> LastPresentationSourceByAction;
    TSet<FOGEntityId> CombatReceipts;
    FOGEntityId CombatScope;
    FOGEntityId ActiveCombatReceipt;
    FOGEntityId FinishingCombatReceipt;
    bool bPreserveCombatQueue=false;
    bool bPlayingQueuedCombat=false;
    bool StartNextCombatMotion();
    bool bPlaying = false;
    bool bPortablePresentation=false;
    /** Never clone an audio-owned pause as though it were a portable idle. */
    bool bObservedPerformanceClock=false;
    FName CurrentContext=NAME_None;
    bool bLooping = false;
    bool bHasContact = false;
    bool bNaturalCompletionContact = false;
    float SourceContactSeconds = -1.f;
    float ElapsedSeconds = 0.f;
    float SequenceSeconds = 0.f;
    float PlaybackRate = 1.f;
    int32 LastContactCycle = -1;
    uint64 PlaybackGeneration = 0;
    bool bRetiringPlayback=false;
    TOptional<uint64> AuthoredContactGeneration;
    TOptional<uint64> NaturalCombatCompletionGeneration;
    FName NaturalCombatCompletionMotion;
    uint64 NaturalCombatSourceGeneration=0;
    bool bDispatchingAuthoredNaturalContact=false;
    bool bApplyingRootMotion = false;
    // The pose, markers and completion can advance only as far as the
    // movement component has actually swept. Keep unprocessed source time.
    double RootSourceClock=0.;
    double RootPendingSeconds=0.;
    TSharedPtr<FOGNativeClimbExit> ClimbExit;
    bool bSceneTimeLocked = false;
    float SceneWorldStartTime = 0.f;
    float SceneAnchorElapsed = 0.f;
    float ExternalPacing = 1.f;

    struct FMorphOverlay
    {
        FName Layer = NAME_None;
        FName Morph = NAME_None;
        float Weight = 0.f;
    };
    TArray<FMorphOverlay> MorphOverlays;
    TMap<FName,TArray<TMap<FName,float>>> PartMorphLayers;
    TSet<FName> AppliedMorphs;
    struct FMorphBaseline
    {
        TWeakObjectPtr<USkeletalMeshComponent> Part;
        TWeakObjectPtr<USkeletalMesh> Mesh;
        FName Morph;
        float Weight=0;
    };
    TArray<FMorphBaseline> MorphBaselines;
    void RestoreMorphBaselines();
    TArray<FOGSharedMorphTrack> AuthoredMorphTracks;

    struct FReferencePartRestore
    {
        TWeakObjectPtr<USkeletalMeshComponent> Part;
        TWeakObjectPtr<USkeletalMesh> Mesh;
        TWeakObjectPtr<UOGSharedReferenceAnimInstance> Instance;
        TWeakObjectPtr<USkinnedMeshComponent> Leader;
        TStrongObjectPtr<UClass> PreviousClass;
        TStrongObjectPtr<UAnimationAsset> PreviousAsset;
        uint8 Mode = 0;
        float Rate = 1, Position = 0;
        bool bLoop = false, bWasPlaying = false;
        // Only motion-matched playback retains the two local samples needed
        // for an interrupted transition, before applying IK or pose layers.
        TArray<FTransform> EarlierSample, LatestSample;
        double EarlierSeconds=-1, LatestSeconds=-1;
    };
    struct FPartSourceRig
    {
        TMap<FName,FName> Aliases;
        TMap<FName,double> Lengths;
        TArray<FName> Excluded;
        TWeakObjectPtr<USkeletalMesh> Mesh;
    };
    TMap<TWeakObjectPtr<USkeletalMeshComponent>,FPartSourceRig> PartSourceRigs;
    uint64 NativeRigRevision=0;
    TArray<FOGReferenceRigAdapter> ReferenceRigs;
    TArray<TArray<FOGReferenceBoneConnection>> ReferenceMappings;
    TArray<FReferencePartRestore> ReferenceRestores;
    TSharedPtr<const FOGReferenceMotionClip, ESPMode::ThreadSafe> ReferenceClip;
    struct FMatchedStart
    {
        float Resume=0;
        double Duration=0;
        TArray<TArray<FTransform>> Outgoing, Earlier;
        TArray<double> Intervals;
    };
    bool bMatchedReference=false;
    TArray<TArray<FTransform>> ReferenceTransitionPoses,ReferenceEarlierPoses;
    TArray<double> ReferenceIntervals;
    double ReferenceTransitionElapsed=0,ReferenceTransitionDuration=0;
    bool PlayMatchedReference(FName Action,FName Context,const FOGSharedMotionSelection& Required,
        double SourceSeconds,double TransitionSeconds);
    static bool ReadActualNativePose(USkeletalMeshComponent* Part,TArray<FTransform>& Out);
    bool PrepareReference(const FOGReferenceMotionClip&, TArray<TArray<FOGReferenceBoneConnection>>&, FString&) const;
    bool FindReference(FName Action, FName Context, int32 Count, FName Role,
        FOGSharedMotionEntry&, TSharedPtr<const FOGReferenceMotionClip, ESPMode::ThreadSafe>&,
        TArray<TArray<FOGReferenceBoneConnection>>&, FString&,
        FName RequiredSourceClip = NAME_None,
        FName AvoidPreviousPresentation = NAME_None,
        TArray<TUniquePtr<FOGDefinitionConsumerLease>>* OutLeases=nullptr,
        FOGSharedMotionAcquisition* Automatic=nullptr) const;
    bool StartReference(const FOGSharedMotionEntry&,
        TSharedPtr<const FOGReferenceMotionClip, ESPMode::ThreadSafe>,
        TArray<TArray<FOGReferenceBoneConnection>>&&,
        TArray<TUniquePtr<FOGDefinitionConsumerLease>>&& Leases,FMatchedStart* Match=nullptr);
    void UpdateReferencePose();
    void RestoreReferencePose();

    // Resolve ONE authentic original SourceClipId for the complete character,
    // checking every distinct real skeleton before playback or contact starts.
    // Never choose incompatible takes independently for separate wardrobe parts.
    bool ResolveCoherentNativeAction(const UOGSharedMotionLibrary* Library,
        FName Action, FName Context, bool bAuthorizedAdult,
        int32 ParticipantCount, FName ParticipantRole, FName RequiredSourceClip,
        TOptional<bool> RootPolicy,
        const TArray<USkeletalMeshComponent*>& RigDrivers,
        TArray<UAnimSequence*>& OutSequences,
        TArray<FOGSharedMotionEntry>& OutEntries,
        FName AvoidPreviousPresentation = NAME_None,
        TArray<TUniquePtr<FOGDefinitionConsumerLease>>* OutLeases=nullptr) const;
    bool ResolveNativeRigAction(FName Action, FName Context, bool bAuthorizedAdult,
        int32 ParticipantCount, FName ParticipantRole, FName RequiredSourceClip, TOptional<bool> RootPolicy,
        TArray<USkeletalMeshComponent*>& OutRigDrivers, TArray<int32>& OutRigDriverForPart,
        TArray<UAnimSequence*>& OutSequences, TArray<FOGSharedMotionEntry>& OutEntries,
        FName AvoidPreviousPresentation = NAME_None,
        TArray<TUniquePtr<FOGDefinitionConsumerLease>>* OutLeases=nullptr) const;
    bool PreviewResolvedSource(FName Action, FName Context, bool bAuthorizedAdult,
        int32 ParticipantCount, FName ParticipantRole, TOptional<bool> RootPolicy,
        FName& OutSourceClipId, FName& OutAuthoredSceneId) const;
    bool CanPlayResolvedAction(FName Action, FName Context, bool bAuthorizedAdult,
        int32 ParticipantCount, FName ParticipantRole, FName RequiredSourceClip,
        TOptional<bool> RootPolicy = {}) const;
    bool PlayResolvedAction(FName Action, FName Context, bool bAuthorizedAdult,
        int32 ParticipantCount, FName ParticipantRole, FName RequiredSourceClip,bool bContinuityOnly=false,
        const FOGSharedMotionSelection* Expected=nullptr,float ResumeSeconds=0.f,
        FOGSharedMotionAcquisition* Automatic=nullptr,TSharedPtr<FOGNativeClimbExit> Grant={});
    bool SelectPerformance(FName Action,FName Context,bool Authorized,int32 Count,FName Role,
        FName RequiredClip,bool Staged,FOGSharedMotionSelection& Out) const;
    void ListSceneSources(FName Action,FName Context,int32 Count,FName Role,
        TMap<FName,TMap<FName,int32>>& Out) const;
    void ApplyMorphOverlays();
    bool ResolveForPart(const UOGSharedMotionLibrary* Library,
        USkeletalMeshComponent* Part, FName Action, FName Context,
        bool bAuthorizedAdult, int32 ParticipantCount, FName ParticipantRole,
        UAnimSequence*& OutSequence, FOGSharedMotionEntry& OutEntry,
        TUniquePtr<FOGDefinitionConsumerLease>& OutLease,
        FName RequiredSourceClip = NAME_None, TOptional<bool> RootPolicy = {},bool bRequireRoot=false) const;
    bool AdvanceAuthoredRootMotion(float DeltaSeconds,float& AcceptedSourceTime);

    static bool HaveIdenticalReferencePose(const USkeletalMeshComponent* A,
        const USkeletalMeshComponent* B);
};
