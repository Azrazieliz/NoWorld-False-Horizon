#pragma once
#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Animation/OGSharedMotionLibrary.h"
#include "Runtime/OGFoundationCharacterRuntime.h"
#include "Runtime/OGOptionalAssetRuntime.h"
#include "World/OGWorldStateRecords.h"
#include "World/OGItemKnowledgeCharacterRecords.h"
#include "Interaction/OGInteractionExecutionRequirements.h"
#include "Interaction/OGInteractionPerformance.h"

class AActor;
class APlayerController;
class USceneComponent;
class UCharacterMovementComponent;
class UPrimitiveComponent;
struct FOGInteractionSupportWitness;
class UWorld;
class IOGWorldStore;
class FJsonObject;
class UAnimInstance;
class UAnimMontage;
struct FOGTurnBattleState;
struct FOGWorldEvent;

/** Read-only native control ownership, captured before combat's durable write.
 * Position and velocity always come from the actual current combat body. */
struct OFFLINEGAME_API FOGInteractionCombatBodyWitness
{
    FOGEntityId SessionId,ParticipantId;
    TWeakObjectPtr<AActor> Actor;
    bool bRestoreMovement=false;
    uint8 MovementMode=0,CustomMovementMode=0;
    bool bRestoreHidden=false,bHidden=false;
};
struct OFFLINEGAME_API FOGInteractionCombatRecoveryWitness
{
    TArray<FOGEntityId> SessionIds;
    TArray<FOGInteractionCombatBodyWitness> Bodies;
};

/** Context labels are extensible; they are provenance, not access gates. */
struct OFFLINEGAME_API FOGInteractionParticipant
{
    FOGFoundationCharacterContext Character;
    FName Role = NAME_None;
    /** Distinguishes an explicit source role from the legacy generic participant selector. */
    bool bExplicitSourceRole=false;
    FOGContentId RigFamilyId;
    TWeakObjectPtr<AActor> Actor;
};
struct OFFLINEGAME_API FOGInteractionAnimationBinding
{
    FName Role;
    FOGContentId RigFamilyId;
    // Empty means shared; a nonempty ID is an exact current Manifestation override.
    FOGEntityId ManifestationId;
    FOGContentId VersionId;
    FOGOptionalAssetReference Animation;
    // Game-wide native semantic motion, resolved by actual rig and shared
    // SourceClipId, never by character Version or wardrobe display name.
    // Optional package clips remain valid when these fields are empty.
    FName SharedGameplayAction = NAME_None;
    FName SharedGameplayContext = NAME_None;
    // Only populated by an authored 2+ participant scene role. This is
    // a source-track role, distinct from the canonical world participant role.
    FName SharedSceneRole = NAME_None;
    FOGOptionalAssetReference Expression;
    FOGOptionalAssetReference Reaction;
    /** Original facial/secondary channels, shared by every compatible rig. */
    TArray<FOGSharedMorphTrack> ExpressionTracks;
    bool ValidateExpressionTracks(double Duration,FString& Error) const;
};
/** Sparse completion-time changes. Role must resolve to exactly one canonical
 * participant. Objects merge recursively; other JSON values replace, including
 * null (no deletion). An unset optional ID preserves the current selection. */
struct OFFLINEGAME_API FOGInteractionPresentationPatch
{
    FName Role = NAME_None;
    TOptional<FOGContentId> SelectedSkinId;
    FString OutfitMergeJson = TEXT("{}");
    FString VariantMergeJson = TEXT("{}");
};
struct OFFLINEGAME_API FOGInteractionAdultContextPatch
{
    FName Role = NAME_None;
    TOptional<FOGContentId> CurrentProfileVariantId;
    FString MutableContextMergeJson = TEXT("{}");
};
/** Original source role offset/orientation; actor body scale stays canonical. */
struct OFFLINEGAME_API FOGInteractionRolePlacement
{
    FName Role = NAME_None;
    FTransform RelativeToAnchor = FTransform::Identity;
};
struct OFFLINEGAME_API FOGInteractionAuthoredConsequences
{
    TArray<FOGKnowledgeFactRecord> Knowledge;
    TArray<FOGSemanticMemoryRecord> Memories;
    TArray<FOGManifestationPresentationStateRecord> Presentation;
    TArray<FOGWorldPresenceRecord> Presence;
    TArray<FOGInteractionPresentationPatch> PresentationPatches;
    TArray<FOGInteractionAdultContextPatch> AdultContextPatches;
};
struct FOGInteractionParticipantState;
struct OFFLINEGAME_API FOGInteractionActionNode
{
    FName NodeId;
    FOGContentId ActionId;
    double DurationSeconds = 1.0;
    TArray<FName> RequiredRoles;
    TArray<FName> NextNodes;
    TArray<FOGInteractionAnimationBinding> AnimationBindings;
    // Original authored shared scene; the participant's individual rig role
    // is provided by AnimationBindings[].SharedSceneRole.
    // Empty means ordinary single-actor interaction playback.
    FName SharedSceneAction = NAME_None;
    FName SharedSceneContext = NAME_None;
    TArray<FOGInteractionConstraint> Constraints;
    TArray<FOGInteractionFaceLayer> FaceLayers;
    FOGInteractionAuthoredConsequences Consequences;
    FName EnvironmentAnchorTag = NAME_None;
    FString DisplayName;
    TArray<FOGInteractionRolePlacement> RolePlacements;
    FString ConditionJson=TEXT("{\"constant\":true}");
    TArray<FOGInteractionRoleRequirement> PhysicalRequirements;
    FName SupportBodyTag=NAME_None;
    FName SupportSocket=NAME_None;
    bool UsesSupportFrame() const { return !SupportBodyTag.IsNone() || !SupportSocket.IsNone(); }
    /** One source selector shared by solo playback, synchronized playback and compatibility reporting. */
    bool ResolveAnimationBinding(const FOGInteractionParticipantState& Participant,
        const FOGInteractionAnimationBinding*& Out,FString& Error) const;
    bool ValidateNativePerformance(const TSet<FName>& Roles,bool Installed,FString& Error) const;
    bool UsesNativePerformance() const
    {
        return UsesSupportFrame() || !FaceLayers.IsEmpty() || Constraints.ContainsByPredicate([](const auto& C){return C.IsNative();});
    }
};
struct OFFLINEGAME_API FOGInteractionActionGraph
{
    FOGContentId GraphId;
    FName StartNode;
    TArray<FOGInteractionActionNode> Nodes;
    FString DisplayName;
    FString Description;
    // Source classification/privacy hint only, including nonsexual mature
    // categories. Never a mutable permission or participant eligibility gate.
    bool bMaturePresentation = false;
    FString SourceRevision;
    /** Fingerprint of the actual installed native definition, including source nodes. */
    FString SourceContractHash;
};
struct OFFLINEGAME_API FOGInteractionEntry
{
    FName Context = FName(TEXT("world")); // roster/ruler/world/event/npc/post_combat/extension
    FOGEntityId ContextEventId;
    FOGEntityId LocationId;
    TArray<FOGInteractionParticipant> Participants;
    TWeakObjectPtr<UWorld> World;
    TWeakObjectPtr<APlayerController> ReturnController;
    FVector PreferredLocation = FVector::ZeroVector;
    bool bPrivacyPresentation = false;
};
struct OFFLINEGAME_API FOGInteractionParticipantState
{
    FOGInteractionParticipant Binding;
    FOGFoundationCharacterProjection Character;
    FTransform StagingTransform;
    /** Disposable native evidence. A restored session reacquires the source
     * environment through staging, never by deserializing an actor pointer. */
    TWeakObjectPtr<AActor> StagingAnchor;
    TSharedPtr<const FOGInteractionSupportWitness> StagingSupport;
    /** Empty until this occurrence actually selects native presentation. */
    FOGSharedMotionSelection OriginalMotion;
    /** Live canonical proof, never a request flag. Only the exact suspended
     * occurrence may consume a new target route for the same measured take. */
    FOGEntityId AdmittedLife,VerifiedVersionTransition;
    bool bRetargetOriginal=false;
    bool bActionRelevant = false;
    bool bCameraRelevant = false;
    bool bAnimationCompatible = false;
    bool bHasOptionalPresentation = false;
    FString PresentationReason;
};

/** Presentation consumers may implement actual rig-specific IK/expression hooks.
 * Ordinary character significance is fed through this same bridge, without
 * removing logical participants or changing their current Manifestations. */
class OFFLINEGAME_API IOGSystemicInteractionPresentation
{
public:
    virtual ~IOGSystemicInteractionPresentation() = default;
    virtual void ApplyCharacter(const FOGInteractionParticipantState&) = 0;
    virtual bool SupportsNativePerformance() const { return false; }
    virtual bool SelectNativeSources(const FOGInteractionActionNode&,
        const TArray<FOGInteractionParticipantState>&,TArray<FOGSharedMotionSelection>&,FString&) const { return false; }
    /** Pure native-source preparation; no playback or canonical state changes. */
    virtual bool PrepareActionPresentation(const FOGInteractionActionNode&,
        const TArray<FOGInteractionParticipantState>&,bool,FString&) { return true; }
    /** Uses the action's paced clock; false prevents an unavailable native action from completing. */
    virtual bool AdvanceActionPresentation(const FOGInteractionActionNode&,
        const TArray<FOGInteractionParticipantState>&,double,bool,FString&) { return true; }
    virtual void SetSignificance(const FOGEntityId&, bool bActionRelevant, bool bCameraRelevant) = 0;
    virtual void ApplyConstraint(const FOGInteractionConstraint&, const TArray<FOGInteractionParticipantState>&) = 0;
    virtual void ApplyAnimation(const FOGEntityId&, UObject* Animation) = 0;
    // Native semantic playback is presentation-only: the authored action graph
    // and persisted world consequences remain the sole gameplay authority.
    virtual bool PlaySharedAction(const FOGEntityId&, FName, FName) { return false; }
    virtual bool PlaySharedScene(const FOGInteractionActionNode&,
        const TArray<FOGInteractionParticipantState>&) { return false; }
    virtual void StopSharedScene() {}
    // Release action-scoped solo clips, reactions and constraints while keeping
    // session/character presentation ownership. Default preserves old bridges.
    virtual void EndAction() {}
    virtual void ApplyReaction(const FOGEntityId&, UObject* Expression, UObject* Reaction) = 0;
    virtual void SetPrivacy(bool bPrivacy) = 0;
    virtual void RestoreGameplay() = 0;
};

/** Content-neutral native runtime. All consequences use the existing world Store.
 * Host advances the canonical clock normally, even while Pacing is zero.
 * UWorld and actors are optional for logical Ruler/event execution. */
struct OFFLINEGAME_API FOGInteractionRecoveryView
{
    FOGEntityId Session,Frontier;
    FOGContentId GraphId;
    FString SourceRevision,SourceContractHash;
    int64 UpdatedTick=-1;
    int32 ParticipantCount=0;
};

class OFFLINEGAME_API FOGSystemicInteractionRuntime
{
public:
    FOGSystemicInteractionRuntime(IOGWorldStore& Store, const FOGEntityId& CanonicalRulerId,
        FOGOptionalPackageHost* OptionalPackageHost = nullptr);
    ~FOGSystemicInteractionRuntime();
    bool SetOptionalPackageHost(FOGOptionalPackageHost* Host, FString& Error)
    {
        if (bActive) { Error = TEXT("Exit interaction before replacing its optional package host."); return false; }
        if (!OptionalAssets.SetContainerHost(Host, Error)) return false;
        BoundPackageHost=Host; return true;
    }
    bool Enter(const FOGInteractionEntry&, const FOGInteractionActionGraph&, int64 WorldTick, FString&);
    bool Resume(const FOGEntityId& SavedSession,const FOGInteractionEntry&,
        const FOGInteractionActionGraph&,int64 WorldTick,FString&);
    bool Checkpoint(int64 WorldTick,FString&);
    bool Suspend(FName Reason,int64 WorldTick,FString&);
    /** Combat takes only its actual canonical participants. A failed journal
     * keeps the existing coordinator, cursor, claims and leases for retry. */
    static bool HandoffActiveSessionsForCombat(IOGWorldStore&,const FOGTurnBattleState&,
        const FOGEntityId& Receipt,int64 WorldTick,FString&,bool* ReleasedAny=nullptr,
        TArray<FOGEntityId>* ReleasedBodyIds=nullptr);
    static bool CaptureCombatHandoffRecovery(IOGWorldStore&,const FOGTurnBattleState&,
        FOGInteractionCombatRecoveryWitness&,FString&);
    static bool SuspendSavedSessionsForCombat(IOGWorldStore&,const FOGTurnBattleState&,
        const FOGEntityId& Receipt,int64 WorldTick,const TArray<FOGEntityId>& SessionIds,FString&);
    bool HasCombatParticipants(const FOGTurnBattleState&) const;
    bool SuspendForCombat(const FOGTurnBattleState&,const FOGEntityId& Receipt,int64 WorldTick,FString&,
        TArray<FOGEntityId>* ReleasedBodyIds=nullptr);
    /** Shared entry/resume gate, including while an admitted combat body awaits rebind. */
    bool ValidateCombatAvailability(const FOGInteractionEntry&,FString&) const;
    bool IsHandingOffToCombat() const;
    bool IsCombatTakeoverBody(const FOGEntityId&) const;
    bool ReadRecoverablePresentation(const FOGEntityId&,int64,FOGInteractionRecoveryView&,FString&) const;
    bool ReadActionProgress(double& Fraction) const;
    bool AbandonSavedSession(const FOGEntityId& SavedSession,int64 WorldTick,FString&);
    static bool ListRecoverableSessions(IOGWorldStore&,const FOGEntityId& Ruler,TArray<FOGEntityId>&,FString&);
    static bool CheckpointActiveSessions(IOGWorldStore&,int64 WorldTick,FString&);
    /** Refuse canonical teardown while a live session cannot retain its exact suspension. */
    static bool SuspendActiveSessions(IOGWorldStore&,int64 WorldTick,FString&);
    const FOGEntityId& GetSessionId() const { return SessionId; }
    int64 GetActionOccurrence() const { return ActionOccurrence; }
    double GetActionElapsedSeconds() const { return Elapsed; }
    bool SelectAction(FName NodeId, FString&);
    bool SetSequence(const TArray<FName>& NodeIds, FString&);
    bool SetPacing(double Rate, FString&);
    bool Advance(double DeltaSeconds, int64 WorldTick, FString&);
    bool Restage(const FVector& PreferredLocation, FString&);
    bool SetCamera(const FTransform& CameraTransform, FString&,TOptional<float> HorizontalFieldOfView={});
    void SetPrivacyPresentation(bool bPrivacy);
    void SetPresentationBridge(IOGSystemicInteractionPresentation* Bridge) { Presentation = Bridge; }
    bool Exit(FName Reason, int64 WorldTick, FString&);
    bool IsActive() const { return bActive; }
    bool IsAwaitingAction() const { return bActive && CurrentNode.IsNone(); }
    FName GetCurrentNode() const { return CurrentNode; }
    TArray<FName> GetAvailableActions() const;
    const TArray<FName>& GetSequence() const { return Sequence; }
    const TArray<FName>& GetQueuedActions() const { return Sequence; }
    double GetPacing() const { return Pacing; }
    const TArray<FOGInteractionParticipantState>& GetParticipants() const { return Participants; }
    static FOGInteractionActionGraph MakeNeutralDiagnosticGraph();
private:
    struct FActorRestore
    {
        TWeakObjectPtr<AActor> Actor;
        TWeakObjectPtr<USceneComponent> NativeRoot;
        TWeakObjectPtr<UCharacterMovementComponent> FrozenMovement;
        FTransform Transform;
        FTransform OwnedTransform;
        FVector Velocity = FVector::ZeroVector;
        uint8 MovementMode = 0;
        uint8 CustomMovementMode = 0;
        bool bOwnsMovementFreeze = false;
        bool bHidden = false;
        bool bOwnsPrivacyMask = false;
        bool bHasPresence = false;
        FOGWorldPresenceRecord Presence;
        bool StillOwnsPose(UWorld* World) const;
    };
    const FOGInteractionActionNode* FindNode(FName Id) const;
    bool RefreshCharacters(FString&);
    bool ValidateActualParticipants(FString&) const;
    bool ValidatePerformedStaging(const FOGInteractionActionNode&,FString&) const;
    bool PrepareOriginalPerformance(const FOGInteractionActionNode&,FString&);
    bool EvaluateActionRequirements(const FOGInteractionActionNode&,int64,bool&,FString&,
        TSharedPtr<FJsonObject>* Evidence=nullptr) const;
    bool SolveStaging(const FVector&, const FOGInteractionActionNode*, FString&, bool bPreferAuthoredAnchor = true);
    bool AcquireStagingControls(FString&);
    bool ValidateStagingControls(FString&) const;
    bool PlaceStagingBodies(TArray<FTransform>& Before,bool bSweep,FString&,const UPrimitiveComponent* MovingSupport=nullptr);
    bool FollowSupportFrame(const FOGInteractionActionNode&,FString&);
    void RollbackStagingBodies(const TArray<FTransform>& Before);
    bool StartNode(FName, FString&,bool bRestoreOccurrence=false,bool bAdmittedPlacement=false);
    bool InterruptCurrentAction(FName Reason,int64 WorldTick,FString&);
    bool ReadSavedSession(const FOGEntityId&,int64,TSharedPtr<FJsonObject>&,FString&) const;
    bool RestoreSavedCursor(const TSharedPtr<FJsonObject>&,FString&);
    bool ValidateSessionFrontier(bool bEntering,FString&) const;
    TSharedRef<FJsonObject> MotionCursor(FName Type) const;
    bool RestoreMotionCursor(const FJsonObject& Record,FString&);
    bool RestorePerformedBodies(const FJsonObject& Record,bool Suspended,FString&);
    bool ProvePerformedVersion(FOGInteractionParticipantState&,const FOGContentId& PreviousVersion,
        const FOGContentId& PreviousRig,const FOGWorldEvent& Frontier,FString&);
    bool WriteSessionSnapshot(const FOGWorldEvent&,const TSharedRef<FJsonObject>& Cursor,FString&);
    bool RetainParticipantClaims(bool bActive,const FOGEntityId& Receipt,int64,FString&);
    static bool HasLiveSession(IOGWorldStore&,const FOGEntityId&);
    bool CaptureCombatHandoffRecovery(const FOGTurnBattleState&,FOGInteractionCombatRecoveryWitness&,FString&) const;
    bool AppendCombatHandoffEvidence(FOGWorldEvent&,const TSharedRef<FJsonObject>&,int64,FString&) const;
    bool ReconcileCurrentCombat(int64 WorldTick,bool& HandedOff,FString&);
    bool ClaimLiveSession(FString&);
    void ReleaseLiveSession();
    static FOGEntityId SessionEventId(const FOGEntityId&,int64);
    bool CommitEvent(FName Type, FName Reason, int64 Tick,
        const FOGInteractionAuthoredConsequences* Consequences, FString&);
    bool ApplyStatePatches(const FOGInteractionAuthoredConsequences&, int64 Tick, FString&);
    void StopActionPresentation();
    void RestoreGameplay(int64 Tick, FString& Error);
    void UpdatePresentation(const FOGInteractionActionNode&);
    bool LoadOptional(const FOGOptionalAssetReference&, UObject*&, FString&);
    void UpdateSignificance(const FOGInteractionActionNode&);
    IOGWorldStore& Store;
    FOGEntityId RulerId;
    FOGEntityId SessionId;
    FOGEntityId SessionFrontier;
    int64 SessionJournalSequence=-1;
    int64 ActionOccurrence=0;
    TSharedPtr<FJsonObject> PendingRecovery;
    FOGFoundationCharacterRuntime Characters;
    FOGOptionalAssetRuntime OptionalAssets;
    FOGOptionalPackageHost* BoundPackageHost=nullptr;
    TMap<FString, TWeakObjectPtr<UObject>> SessionAssets;
    FOGInteractionEntry Entry;
    FOGInteractionActionGraph Graph;
    TArray<FOGInteractionParticipantState> Participants;
    TArray<FActorRestore> Restore;
    TArray<FName> Sequence;
    FName CurrentNode;
    FName LastCompletedNode;
    bool bCompletionRefreshPending = false;
    FString LastPresentationError;
    double Elapsed = 0;
    double Pacing = 1;
    bool bActive = false;
    bool bCommittingEvent = false;
    bool bStagingNativePresentation = false;
    int64 LastWorldTick = -1;
    struct FMontagePlayback
    {
        TWeakObjectPtr<UAnimInstance> Animation;
        TWeakObjectPtr<UAnimMontage> Montage;
        int32 InstanceId=INDEX_NONE;
    };
    TMap<TWeakObjectPtr<AActor>,FMontagePlayback> PlayedMontages;
    struct FCombatHandoff
    {
        const FOGTurnBattleState* State=nullptr;
        FOGEntityId Receipt;
        TArray<FOGEntityId> Participants;
        TSet<TWeakObjectPtr<AActor>> PhysicalBodies;
    };
    TOptional<FCombatHandoff> CombatHandoff;
    bool bInputSuppressed = false;
    bool bMoveSuppressed = false;
    bool bLookSuppressed = false;
    TWeakObjectPtr<APawn> ReturnControllerPawn;
    TWeakObjectPtr<AActor> ReturnViewTarget;
    TWeakObjectPtr<AActor> CameraActor;
    FRotator ReturnControlRotation;
    IOGSystemicInteractionPresentation* Presentation = nullptr;
};
