#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Persistence/OGWorldStore.h"
#include "Combat/OGLuminousCanonicalAuthorityBinding.h"
#include "Combat/OGCombatRewardDefinition.h"
#include "Combat/OGCombatHistory.h"
#include "Combat/OGCanonicalRematch.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Combat/OGCombatRecoveryProvider.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGPlayerTurnTactics.h"
#include "Gacha/OGAcquisitionPlan.h"
#include "Runtime/OGPerformanceTelemetry.h"
#include "Runtime/OGApplicationLifecycleState.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "Runtime/OGFoundationStrategicRuntime.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "Runtime/OGOptionalPackageHost.h"
#include "Runtime/OGPlayerRetainedContentRevision.h"
#include "Runtime/OGPresentationModeSubsystem.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "OGGameCoreSubsystem.generated.h"

struct FOGCombatPhaseTransitionWitness;
struct FOGExistentialContinuityView;

struct FOGWorldPhysicalContact;

class FOGLocallyInstalledPackageProvider;
class UOGNativeEncounterDefinition;
class UOGTurnContactActionComponent;
class UOGRulerTurnCommand;
struct FOGResolvedEncounterParticipant;
struct FOGTrustedOptionalPackageInstall;
struct FOGPlayerProfileSettings;
struct FOGRulerTurnCommandView;
struct FOGPreparedEarnedKitBoundary;
class FOGPreparedVersionTransition;
class FOGNativeBattlefieldTransaction;
class UOGNativeWorldProjectileSubsystem;
class AOGWorldPrototypeCharacter;
class FJsonObject;

DECLARE_MULTICAST_DELEGATE(FOGCanonicalRuntimeReleasing);
// Presentation-only signal AFTER an authentic, successful native turn action.
// No gameplay executor may infer a hit or award a resource from this event.
DECLARE_MULTICAST_DELEGATE_TwoParams(
    FOGLuminousCombatActionResolvedEvent,const FOGEntityId&,const FOGContentId&);
DECLARE_MULTICAST_DELEGATE_OneParam(FOGNativeCombatActionResolvedEvent, const FOGResolvedCombatAction&);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOGNativeBattleStateCommittedEvent,
    const FOGTurnBattleState&,const FOGEntityId&);

/** Read-only provenance of the last successfully journaled native combat action.
 * EventId is the actual canonical ledger ID, not the action or battle ID.
 * BattleStatus is the executor's status AFTER that recorded action. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeCombatEventProvenance
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly) FOGEntityId EventId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId BattleId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId OwningRulerId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId ActionId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId SourceUnitId;
    UPROPERTY(BlueprintReadOnly) TArray<FOGEntityId> TargetUnitIds;
    UPROPERTY(BlueprintReadOnly) FOGContentId SkillId;
    UPROPERTY(BlueprintReadOnly) int64 WorldTick = -1;
    UPROPERTY(BlueprintReadOnly) EOGTurnBattleStatus BattleStatus = EOGTurnBattleStatus::NotStarted;
};

/**
 * Application-level owner of the authoritative game-core lifetime.
 *
 * Presentation systems may query/command the core through services exposed from
 * here, but World Mode actors and Ruler Mode widgets must not become sources of
 * authoritative state.
 */
class UOGNativeTurnAgentComponent;

UCLASS()
class OFFLINEGAME_API UOGGameCoreSubsystem : public UGameInstanceSubsystem
{
    GENERATED_BODY()

public:
    FOGCanonicalRuntimeReleasing OnCanonicalRuntimeReleasing;
    FOGWorldStoreCommittedEvents OnCanonicalWorldEventsCommitted;
    /** Entity-scoped delivery avoids broadcasting every World event to every actor. */
    TSharedPtr<FOGWorldStoreCommittedEvents> GetEntityEventFeed(const FOGEntityId& Entity);
    FOGLuminousCombatActionResolvedEvent OnLuminousCombatActionResolved;
    // Full accepted branch/target context for generic native character presentation.
    FOGNativeCombatActionResolvedEvent OnNativeCombatActionResolved;
    /** Actual battle state, once per successful durable root transaction/opening. */
    FOGNativeBattleStateCommittedEvent OnNativeBattleStateCommitted;
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;

    UFUNCTION(BlueprintPure, Category = "OfflineGame|Core")
    bool IsCoreReady() const { return bCoreReady; }

    UFUNCTION(BlueprintCallable, Category = "OfflineGame|Diagnostics")
    bool GenerateDiagnosticsBundle(
        FString& OutBundlePath,
        FString& OutError);

    bool CreateManualRecoverySnapshot(
        FString& OutSnapshotPath,
        FString& OutError);

    bool ExportCanonicalWorldBackup(
        const FString& DestinationBackupPath,
        FString& OutBackupId,
        FString& OutError);

    /** Returns true only if replacement commits and gameplay resumes. The commit receipt
     * is independent: replacement can commit before runtime startup refuses. */
    bool ImportCanonicalWorldBackup(
        const FString& SourceBackupPath,
        FString& OutPreservedWorldPath,
        FString& OutError,
        const FString& ExpectedSourceHash = FString(),
        bool* OutCanonicalReplacementCommitted = nullptr);

    bool ClearCanonicalWorld(
        bool bDeleteBackups,
        FString& OutError,
        bool* OutPriorWorldRetired = nullptr);

    /** Spoiler-safe state of the actual local protagonist, independent of the
     * currently selected owned body. No terminal state is inferred from 0 HP. */
    bool ReadLocalContinuity(FOGExistentialContinuityView& Out,FString& Error) const;
    /** Explicit terminal-only new World flow. The ended World is exported to a
     * nonrotating protected history before the existing retirement path runs. */
    bool StartWorldAfterTerminal(const FOGEntityId& ExpectedTerminalReceipt,
        FString& OutArchive,FString& Error,bool* OutPriorWorldRetired=nullptr);

    UFUNCTION(BlueprintPure, Category = "OfflineGame|Performance")
    FOGPerformanceTelemetrySnapshot GetPerformanceTelemetry() const
    {
        return PerformanceTelemetry.Snapshot();
    }

    UFUNCTION(BlueprintCallable, Category = "OfflineGame|Performance")
    void SetPerformanceProfile(EOGPerformanceProfile Profile)
    {
        PerformanceTelemetry.SetProfile(Profile);
    }

    IOGWorldStore* GetWorldStore() const { return WorldStore.Get(); }

    UFUNCTION(BlueprintCallable, Category="OfflineGame|Luminous|Combat")
    bool StartApprovedLuminousEncounter(const FOGTurnBattleState& State,
        const FOGEntityId& RulerId,FString& OutError);

    UFUNCTION(BlueprintCallable, Category="OfflineGame|Luminous|Combat")
    bool ApplyApprovedLuminousResolvedAction(
        const FOGResolvedCombatAction& Action,FString& OutError);

    UFUNCTION(BlueprintPure, Category="OfflineGame|Luminous|Combat")
    FOGTurnBattleState GetApprovedLuminousEncounterState() const;

    /** Resolve the exact version's full 3A/6P kit from owned WorldStore data
     * without creating a new character, changing equipment or inventing Rank. */
    UFUNCTION(BlueprintCallable, Category="OfflineGame|Luminous|Combat")
    bool ReadOwnedApprovedLuminousSkills(
        const FOGEntityId& ManifestationId,const FOGEntityId& RulerId,
        FOGResolvedSkillSet& OutSkills,FString& OutError) const;


    /** Resolve any installed shared kit for an existing active, actually owned Manifestation. */
    UFUNCTION(BlueprintCallable,Category="OfflineGame|Characters")
    bool ReadOwnedCharacterSkills(const FOGEntityId& ManifestationId,const FOGEntityId& RulerId,
        FOGResolvedSkillSet& OutSkills,FString& Error) const;

    /** Production encounter integration: bind the EXISTING FOGTurnBattle to
     * real Registry, World and soul/blood providers. No fabricated defaults. */
    bool BindOwnedLuminousCombatAuthority(
        FOGTurnBattle& Battle,
        const FOGEntityId& RulerId,
        FOGLuminousCanonicalSources TrustedProviders,
        FString& OutError);

    /** Real GameCore-owned turn session. Requires registered formations,
     * triggers, installed effect providers and native World truth. */
    bool StartOwnedLuminousTurnBattle(
        const FOGTurnBattleState& InitialState,
        TArray<FOGCombatTriggerBinding> RegisteredTriggers,
        FOGCombatConditionEvaluator NativeConditions,
        FOGIdentityExclusivityContext IdentityContext,
        FOGRankSuppressionResolver RankResolver,
        const FOGEntityId& RulerId,
        FOGLuminousCanonicalSources TrustedProviders,
        FString& OutError,FName RecoveryProvider=NAME_None);
    /** General encounter transaction. Authority is provided by installed execution
     * families, with explicitly trusted overrides only when required. */
    bool StartOwnedMechanismEncounter(const FOGTurnBattleState& InitialState,
        TArray<FOGCombatTriggerBinding> RegisteredTriggers,FOGCombatConditionEvaluator NativeConditions,
        FOGIdentityExclusivityContext IdentityContext,FOGRankSuppressionResolver RankResolver,
        const FOGEntityId& RulerId,FOGNativeCombatAuthorityOverrides AuthorityOverrides,
        FString& OutError,FName RecoveryProvider=NAME_None);
    /** Admit only installed authored assets for one existing participant, atomically. No command JSON can register effects. */
    bool ConfigureOwnedNativeAbilities(const FOGEntityId& UnitId,
        const TArray<UOGNativeCombatAbility*>& Abilities,const TArray<FOGContentId>& RequiredSkills,FString& Error);
    bool ApplyOwnedLuminousTurnAction(const FOGResolvedCombatAction& Action,
        FString& OutError);
    bool ResolveOwnedLuminousRegisteredContest(
        const FOGLuminousRegisteredEffectContest& Contest,
        const FOGLuminousRegisteredEffectRemoval& RemoveExactRegisteredInstance,
        bool& bOutWon, FString& OutError);
    /** Native extensions register their actual callback factory once; assets/saves cannot install code. */
    bool RegisterCombatRecoveryProvider(FOGCombatRecoveryProvider Provider,FString& Error);
    bool UnregisterCombatRecoveryProvider(FName Provider,FString& Error);
    /** Restores an existing committed encounter; never reruns costs/opening/rewards. */
    bool RestoreOwnedNativeEncounter(const FOGEntityId& Ruler,bool& Restored,FString& Error);
    bool CheckpointOwnedNativeEncounter(FString& Error);
    bool IsNativeEncounterAwaitingWorldRebind() const { return bNativeRecoveryAwaitingWorld; }
    bool IsRestoredNativeEncounter() const { return bNativeEncounterRestored; }
    /** Rebind notification is presentation-only and releases no gameplay event/reward. */
    bool CompleteNativeWorldRecovery(FString& Error);
    UPROPERTY(BlueprintReadOnly,Category="OfflineGame|Combat|Recovery") FString NativeEncounterRecoveryStatus;
    /** The one admitted native encounter, independent of character or content. */
    const FOGTurnBattle* GetOwnedNativeEncounter() const { return OwnedLuminousTurnBattle.Get(); }
    /** Historical API retained for existing receiver compatibility. */
    const FOGTurnBattle* GetOwnedLuminousTurnBattle() const { return GetOwnedNativeEncounter(); }
    /** Generic definition-based entry; resolved participants retain their existing canonical identities. */
    bool StartOwnedNativeEncounter(const UOGNativeEncounterDefinition& Definition,
        const TArray<FOGResolvedEncounterParticipant>& Participants,const FOGEntityId& Ruler,
        FOGIdentityExclusivityContext IdentityContext,FString& Error,FName RecoveryProvider=NAME_None);
    bool ReadCombatHistory(TArray<FOGCombatHistoryView>& Out,FString& Error) const;
    bool ReadCombatHistoryEntry(const FOGEntityId& Battle,FOGCombatHistoryView& Out,FString& Error) const;
    bool ReadCombatHistoryPage(const FOGWorldEventCursor& Before,int32 Limit,TArray<FOGCombatHistoryView>& Out,
        FOGWorldEventCursor& Next,FString& Error) const;
    bool ReadCombatHistoryRecordPage(const FOGEntityId& Battle,const FOGCombatRecordCursor& Before,
        int32 ReceiptBudget,FOGCombatRecordPage& Out,FString& Error) const;
    bool OpenHistoricalCombatReplay(const FOGEntityId& Battle,EOGHistoricalTeamMode Mode,FString& Error);
    bool ReadSavedHistoricalExercises(TArray<FOGHistoricalExerciseView>& Out,FString& Error) const;
    bool ReadSavedHistoricalExercisesPage(const FOGHistoricalExerciseCursor& Before,int32 Limit,
        TArray<FOGHistoricalExerciseView>& Out,FOGHistoricalExerciseCursor& Next,FString& Error) const;
    bool ResumeHistoricalExercise(const FOGEntityId& Session,FString& Error,const FString& ExpectedHash=FString());
    bool RemoveSavedHistoricalExercise(const FOGEntityId& Session,FString& Error,const FString& ExpectedHash=FString());
    void CloseHistoricalCombatReplay();
    const FOGHistoricalCombatReplay* GetHistoricalCombatReplay() const { return HistoricalCombatReplay.Get(); }
    bool SubmitHistoricalReplayCommand(const FOGEntityId& Source,const FOGContentId& Skill,
        const TArray<FOGEntityId>& Targets,FString& Error);
    bool SubmitHistoricalReplayReview(const FOGHistoricalActionReview& Review,FString& Error);
    bool AdvanceHistoricalReplayOpponent(FString& Error);
    bool PreviewCanonicalRematch(const FOGEntityId& History,FOGCanonicalRematchPreview& Out,FString& Error) const;
    bool StartCanonicalRematch(const FOGEntityId& History,const FString& Confirmation,FString& Error);
    bool SetOwnedCombatExecutionMode(const FOGContentId& PhaseEdgeId,FString& Error);
    bool CanSetOwnedCombatExecutionMode(const FOGContentId& PhaseEdgeId,FString& Error) const;
    bool CancelOwnedWorldAbility(const FOGEntityId& CastId,FString& Error);
    bool AdvanceOwnedWorldCombatTime(FString& Error);
    bool ConfigureOwnedWorldParty(const TArray<FOGEntityId>& Members,const FOGEntityId& Controlled,FString& Error);
    bool SwitchOwnedWorldParty(const FOGEntityId& Target,FString& Error);
    UFUNCTION(BlueprintCallable,Category="OfflineGame|Combat|World")
    bool RequestOwnedWorldWithdrawal(const FOGContentId& RuleId,FString& Error);
    UFUNCTION(BlueprintCallable,Category="OfflineGame|Combat|World")
    bool CancelOwnedWorldWithdrawal(FString& Error);
    bool RequestNativeWorldWithdrawal(UOGNativeTurnAgentComponent& Agent,FName PolicyRule,FString& Error);
    bool CancelNativeWorldWithdrawal(UOGNativeTurnAgentComponent& Agent,FString& Error);
    const FOGNativeBattleOutcome& GetLastNativeBattleOutcome() const { return LastNativeBattleOutcome; }
    FOGEntityId GetLastNativeBattleReceipt() const { return LastNativeBattleReceipt; }
    /** Commit actually earned canonical grants at a settled native boundary
     * before a player or policy freezes the next physical action. */
    bool SynchronizeOwnedEarnedKits(FString& Error);
    bool IsNativeCombatHandoffPending() const { return PendingNativeCombatPublication.IsSet(); }
    UPROPERTY(BlueprintReadOnly,Category="OfflineGame|Combat") FString NativeCombatHandoffStatus;
    bool IsNativeOpeningPresentationCurrent() const { return !IsNativeCombatHandoffPending() && LastNativeOpeningReceipt.IsValid() && LastNativeOpeningReceipt==LastNativeBattleReceipt; }
    FOGEntityId GetOwnedBattleRulerId() const { return OwnedLuminousTurnBattle ? ActiveCombatRulerId : FOGEntityId(); }
    // Player command preference for the current encounter, not a second battle state.
    bool IsPlayerTurnAutoEnabled() const;
    bool ReadRulerTurnCommands(const FOGEntityId& Participant, const FOGEntityId& Focus,
        TArray<FOGRulerTurnCommandView>& Out, FString& Error) const;
    bool SubmitRulerTurnCommand(const FOGEntityId& Participant, const FOGEntityId& Focus,
        const FOGContentId& Id, FString& Error);
    bool IsNativeTurnInspectionPaused() const;
    bool IsRulerTurnCommandStaged() const;
    bool SetNativeTurnInspection(UObject* Owner, bool bPause, FString& Error);
    void SetPlayerTurnAutoEnabled(bool bEnabled);
    const FOGPlayerTurnTactics& GetPlayerTurnTactics() const { return PlayerTurnTactics; }
    bool ReadOwnedBattleTeam(int32 TeamIndex, TArray<FOGEntityId>& Out, FString& Error) const;
    bool TryIsPlayerBattleParticipant(const FOGEntityId& UnitId,bool& bOwned,FString& Error) const;

    /** Available before the existing resolved-action notifications fire. Empty
     * until an actual journal append succeeds; cleared on canonical release
     * and successful encounter replacement. Failed actions preserve the last
     * successfully recorded event. Shared by World and Ruler combat entry paths. */
    UFUNCTION(BlueprintPure, Category="OfflineGame|Combat|Provenance")
    FOGEntityId GetLastNativeCombatEventId() const { return LastNativeCombatEvent.EventId; }

    UFUNCTION(BlueprintPure, Category="OfflineGame|Combat|Provenance")
    FOGNativeCombatEventProvenance GetLastNativeCombatEventProvenance() const { return LastNativeCombatEvent; }

    UFUNCTION(BlueprintPure, Category = "OfflineGame|Core")
    int64 GetCanonicalWorldTick() const
    {
        return (bCoreReady || (bReleasingCanonicalRuntime && bCanonicalReleaseCallInProgress)) && CanonicalClock ? CanonicalClock->GetCanonicalWorldTick() : -1;
    }

    FOGCanonicalClockRuntime* GetCanonicalClockRuntime() const
    {
        return (bCoreReady || (bReleasingCanonicalRuntime && bCanonicalReleaseCallInProgress)) ? CanonicalClock.Get() : nullptr;
    }

    FOGFoundationStrategicRuntime* GetFoundationStrategicRuntime() const
    {
        return bCoreReady ? StrategicRuntime.Get() : nullptr;
    }
    FOGWorldStrategicRuntime* GetWorldStrategicRuntime() const
    {
        return bCoreReady ? WorldStrategicRuntime.Get() : nullptr;
    }

    /** Strategic intent is issued by the bound stored Ruler at the live clock boundary. */
    UFUNCTION(BlueprintCallable, Category = "OfflineGame|World|Strategy")
    bool ExecuteWorldStrategicCommand(const FOGWorldStrategicCommand& Command,
        FOGWorldStrategicCommandResult& OutResult, FString& OutError);

    bool PreviewAcquisitionPlan(const FOGAcquisitionPlanRequest&,FOGAcquisitionPlanPreview&,FString&) const;
    bool StartAcquisitionPlan(const FOGAcquisitionPlanRequest&,const FString& ConfirmationToken,FOGAcquisitionPlanView&,FString&);
    bool AdvanceAcquisitionPlan(const FOGEntityId& Plan,int64 ExpectedCompleted,FOGAcquisitionPlanView&,
        TArray<FOGGachaPullResult>&,FString&);
    bool ReadAcquisitionPlans(TArray<FOGAcquisitionPlanView>&,FString&) const;
    bool ReadAcquisitionResults(const FOGEntityId& Plan,int64 ThroughOrdinal,int32 Limit,
        FOGAcquisitionResultPage& Out,FString& Error) const;
    bool PreviewAcquisitionContinuation(const FOGEntityId& Plan,FOGAcquisitionPlanPreview& Out,FString& Error) const;
    bool ChangeAcquisitionPlanState(const FOGEntityId& Plan,bool bCancel,FOGAcquisitionPlanView&,FString&,
        const FString& ReviewedContinuation=FString());

    // The installation host supplies byte/provenance and external-residency authority.
    // Imported world/package metadata cannot authorize physical mounting.
    bool ConfigureOptionalPackageHost(FOGOptionalPackageHostCallbacks Callbacks, FString& OutError);
    // Native installer boundary: Expected comes from trusted authored/authenticated
    // installation data, never from an imported world/package record.
    bool InstallVerifiedOptionalPackage(const FOGTrustedOptionalPackageInstall& Expected,
        const FString& SourcePak, FString& OutInstallUri, FString& OutError);
    /** Untrusted delivery entry: signature, exact installed APK and cooked registry are required. */
    bool InstallAuthenticatedOptionalPackage(const FString& Envelope,const FString& SourcePak,
        FString& OutInstallUri,FString& OutError);
    /** Restore a retained native-authorized revision and its dependency declaration; no save replacement. */
    bool RestoreVerifiedOptionalPackageRevision(const FOGTrustedOptionalPackageInstall& Expected,
        FString& OutInstallUri,FString& OutError);
    bool ListPlayerRetainedPackageRevisions(const FOGContentId& PackageId,
        TArray<FOGPlayerRetainedRevision>& Out,FString& Error) const;
    bool RestorePlayerRetainedPackageRevision(const FOGContentId& PackageId,
        const FOGPlayerRetainedRevision& Reviewed,FString& Error);
    /** Repair an exact, inactive, already authenticated revision from a user-selected file.
     * The file supplies bytes, never the trusted expected identity or manifest. */
    bool RepairPlayerRetainedPackageFile(const FOGContentId& PackageId,
        const FOGPlayerRetainedRevision& Reviewed,const FString& SourcePak,FString& Error);
    /** Explicit activation, independent of byte installation and owned history. */
    bool ActivateInstalledDefinitionPackage(const FOGContentId& PackageId,FString& OutError);
    bool DeactivateInstalledDefinitionPackage(const FOGContentId& PackageId,FString& OutError);
    /** Re-check the current canonical record and native receipt before file export or relocation. */
    bool ResolveInstalledPackageFile(const FOGContentId& PackageId,FString& OutPath,FString& OutError,
        FOGContentPackageRecord* OutVerifiedSource=nullptr);
    bool MoveInstalledPackageStorage(const FOGContentId& PackageId,const FString& DestinationRoot,
        FName DestinationStorageClass,FString& OutNewUri,FString& OutError);
    /** Packages that could not be re-admitted on reopening; canonical records are preserved. */
    const TMap<FOGContentId,FString>& GetDefinitionPackageRestoreFailures() const { return DefinitionPackageRestoreFailures; }
    FOGOptionalPackageHost* GetOptionalPackageHost() const
    {
        return (bCoreReady || bReleasingCanonicalRuntime) ? OptionalPackageHost.Get() : nullptr;
    }

private:
    friend class FOGAndroidDeliveryCopy;
    bool ResolvePlayerRetainedRepair(const FOGContentId& PackageId,
        const FOGPlayerRetainedRevision& Reviewed,FOGTrustedOptionalPackageInstall& Out,FString& Error) const;
    bool PrepareAcquisitionCommand(FOGEntityId& Ruler,FString& Error);
    bool bSubmittingAcquisitionPlan=false;
    friend class UOGNativeWorldProjectileSubsystem;
    friend class FOGPreparedVersionTransition;
    bool LaunchNativeWorldProjectile(UOGNativeWorldProjectileSubsystem& Owner,AOGNativeWorldProjectile& Actor,FString& Error);
    bool ResolveNativeWorldProjectileContact(UOGNativeWorldProjectileSubsystem& Owner,AOGNativeWorldProjectile& Actor,FString& Error);
    bool RetireNativeWorldProjectile(UOGNativeWorldProjectileSubsystem& Owner,AOGNativeWorldProjectile& Actor,FName Reason,FString& Error);
    void CheckpointPendingNativeProjectileAfterFailure(UOGNativeWorldProjectileSubsystem& Owner,const FOGEntityId& Projectile);
    bool bSettlingNativeProjectile=false;
    friend class UOGWorldAbilityExecutionComponent;
    bool PreviewOwnedWorldAbilityReplacement(const UOGWorldAbilityExecutionComponent& Runner,
        const FOGResolvedCombatAction& Replacement,FString& Error);
    bool DeferCommittedWorldStart(UOGWorldAbilityExecutionComponent& Runner,const FOGEntityId& Cast,FString& Error);
    bool BeginOwnedWorldAbility(const UOGWorldAbilityExecutionComponent& Runner,
        const FOGResolvedCombatAction& Root,FString& Error);
    bool ApplyOwnedWorldAbilityStep(const UOGWorldAbilityExecutionComponent& Runner,const FOGEntityId& CastId,
        int32 Step,const TArray<FOGWorldPhysicalContact>& Contacts,FString& Error);
    friend class UOGTurnContactActionComponent;
    bool ApplyOwnedTurnActionTransaction(const FOGResolvedCombatAction& Action,
        const UOGTurnContactActionComponent* Contact,FString& OutError);
    bool CommitRulerTurnCommand(const FOGEntityId& Participant, const FOGEntityId& Focus, const FOGContentId& Id,
        const UOGTurnContactActionComponent* Contact, const FOGResolvedCombatAction* Proof, FString& Error);
    bool ReadRulerFieldSource(AActor*& OutBody, FOGCombatUnitState& Out, FString& Error) const;
    TWeakObjectPtr<UOGTurnContactActionComponent> StagedRulerCommand;
    int64 StagedRulerDefinitionRevision = -1;
    FOGPlayerTurnTactics PlayerTurnTactics;
    void RefreshPlayerTurnRules(const FOGPlayerProfileSettings& Settings);
    TMap<FName,FOGCombatRecoveryProvider> CombatRecoveryProviders;
    FName PendingNativeRecoveryProvider;
    FName ActiveNativeRecoveryProvider;
    struct FPendingNativeRecoveryRetry
    {
        FOGEntityId Ruler;
        FOGEntityId Receipt;
        FName Provider;
        int32 Version=0;
    };
    FPendingNativeRecoveryRetry PendingNativeRecoveryRetry;
    bool RestoreOwnedNativeEncounterForReceipt(const FOGEntityId& Ruler,const FOGEntityId& ExpectedReceipt,
        bool& Restored,FString& Error);
    bool CaptureCombatRecoveryProvider(FName Provider,const FOGTurnBattle& Battle,const FOGEntityId& Ruler,
        int32& Version,FString& Payload,FString& Error) const;
    bool RestoreCombatRecoveryProvider(FName Provider,int32 Version,const FString& Payload,const FOGEntityId& Ruler,
        FOGCombatRecoveryBindings& Bindings,FString& Error);
    bool bPendingNativeRecovery=false;
    bool bActiveNativeRecovery=false;
    bool bNativeRecoveryAwaitingWorld=false;
    bool bNativeRecoveryBodiesRestored=false;
    bool bNativeEncounterRestored=false;
    FOGWorldEncounterPresentationCheckpoint NativeWorldRecoveryPresentation;
    FString PendingNativeRankRecovery;
    FString ActiveNativeRankRecovery;
    bool PersistNativeEncounter(const FOGTurnBattle& Candidate,const FOGEntityId& Ruler,
        const FOGWorldEvent& Receipt,const FOGResolvedCombatAction* Root,bool Opening,FString& Error,
        const TArray<TUniquePtr<FOGDefinitionConsumerLease>>* PreparedConsumers=nullptr,
        const FOGPreparedVersionTransition* VersionChange=nullptr);
    bool bSubmittingNativeAction=false;
    // True only while resolving a detached candidate in this Core's own
    // enclosing canonical action transaction; never an actor/UI permission.
    bool bEvaluatingCanonicalCombatTransaction=false;
    struct FPendingNativeCombatPublication
    {
        IOGWorldStore* Store=nullptr;
        FOGEntityId FrontierReceipt;
        FOGEntityId Ruler;
        FOGTurnBattleState State;
        FOGWorldEvent Event;
        TArray<FOGResolvedCombatAction> Actions;
        TSharedPtr<FOGNativeBattlefieldTransaction> Fields;
        TMap<FOGEntityId,TWeakObjectPtr<AOGWorldPrototypeCharacter>> PerfectDodgeBodies;
        TWeakObjectPtr<UOGWorldAbilityExecutionComponent> DeferredRunner;
        FOGEntityId DeferredCast;
        bool bRecoveryRefreshRequired=false;
        bool bReleaseCompletedDefinitions=true;
    };
    TOptional<FPendingNativeCombatPublication> PendingNativeCombatPublication;
    bool RequireNativeCombatHandoffReady(FString& Error) const;
    void QueueNativeCombatPublication(const FOGWorldEvent& Event,TArray<FOGResolvedCombatAction> Actions,
        FOGNativeBattlefieldTransaction* Fields=nullptr,bool ReleaseCompletedDefinitions=true,
        const TMap<FOGEntityId,TWeakObjectPtr<AOGWorldPrototypeCharacter>>* PerfectDodgeBodies=nullptr);
    bool CompletePendingNativeCombatHandoff(FString& Error);
    bool RefreshNativeCombatHandoffCheckpoint(FString& Error);
    bool SettleRetainedNativeCombatHandoff(bool& RequiresCheckpoint,FString& Error);
    bool bInteractionHandoffSettledForCheckpoint=false;
    TSet<FOGEntityId> CommittedNativeActionIds;
    void SetCommittedNativeCombatProvenance(const FOGWorldEvent& Event,const FOGTurnBattleState& Accepted,
        const FOGResolvedCombatAction* Action);
    void PublishNativeAction(const FOGResolvedCombatAction& Action,const FOGWorldEvent& Event,const FOGTurnBattleState& Accepted);
#if WITH_DEV_AUTOMATION_TESTS
    friend class FOGNativeCombatEventProvenanceTest;
#endif
    bool InitializeCanonicalClock(FString& OutError);
    bool PumpCanonicalClock(FString& OutError);
    bool FlushCanonicalClockBoundary(FString& OutError);
    bool TickCanonicalClock(float DeltaSeconds);
    bool ReleaseCanonicalRuntime(FString* OutError = nullptr);

    UFUNCTION()
    void HandlePresentationModeChanged(EOGPresentationMode NewMode);

    bool TickPerformanceTelemetry(float DeltaSeconds);
    void HandleApplicationWillDeactivate();
    void HandleApplicationHasReactivated();
    void HandleApplicationWillEnterBackground();
    void HandleApplicationHasEnteredForeground();
    bool PrepareCanonicalRecoveryCapture(FString& OutError);
    bool ClearCanonicalWorldInternal(bool DeleteBackups,FString& Error,bool* Retired,
        const FOGEntityId& TerminalReceipt,FString* OutArchive);
    bool PreserveTerminalHistory(const FOGEntityId& TerminalReceipt,int64 Tick,
        FString& OutArchive,FString& Error);
    bool bStartingTerminalWorld=false;
    TUniquePtr<FOGHistoricalCombatReplay> HistoricalCombatReplay;
    bool bSubmittingHistoricalReplay=false;
    FOGEntityId PendingCanonicalRematchHistory;
    FString PendingCanonicalRematchConfirmation;
    bool CreateSettledManualRecoverySnapshot(FString& OutSnapshotPath, FString& OutError);
    bool CheckpointPlayerWorldState(FString& OutError);
    bool CheckpointForLifecycleBoundary(const TCHAR* BoundaryName);
    void EnterApplicationSuspension(EOGApplicationSuspensionReason Reason,const TCHAR* BoundaryName);
    void LeaveApplicationSuspension(EOGApplicationSuspensionReason Reason,const TCHAR* BoundaryName);
    void QueueAutomaticExternalBackup();
    void VerifyCoreAfterResume(const TCHAR* BoundaryName);

    TUniquePtr<IOGWorldStore> WorldStore;
    // Owned solely by canonical GameCore; torn down before replacing Store.
    TUniquePtr<FOGTurnBattle> OwnedLuminousTurnBattle;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> ActiveEncounterDefinitionConsumers;
    struct FEarnedKitAttempt
    {
        const IOGWorldStore* Store=nullptr;
        FOGCanonicalReadStamp Stamp;
        FOGEntityId Battle;
        FOGEntityId Receipt;
        int64 DefinitionRevision=-1;
        int64 WorldTick=-1;
        TSet<FOGEntityId> BoundaryDeferredOwners;
    };
    TOptional<FEarnedKitAttempt> LastEarnedKitAttempt;
    bool PrepareOwnedEarnedKits(FOGTurnBattle& Candidate,FOGPreparedEarnedKitBoundary& Prepared,
        TArray<TUniquePtr<FOGDefinitionConsumerLease>>& NewConsumers,FString& Error);
    bool IsOwnedKitBoundarySettled(const FOGEntityId& Owner,FString& Reason) const;
    bool ShouldPrepareOwnedEarnedKits(bool& Should,FString& Error) const;
    void RememberOwnedEarnedKitAttempt(const FOGPreparedEarnedKitBoundary& Prepared);
    bool AttachEarnedKitAdmissionEvidence(const FOGPreparedEarnedKitBoundary& Prepared,
        FOGWorldEvent& Event,FString& Error) const;
    FOGCombatSourceCapabilityResolver MakeCanonicalCombatCapabilityResolver();
    FOGCombatSkillAuthorityResolver MakeCanonicalCombatSkillResolver();
    FOGCharacterKitMutationBoundary MakeCharacterKitMutationBoundary();
    FOGCombatCanonicalConditionResolver MakeCanonicalCombatConditionResolver();
    FOGCombatCanonicalOperationExecutor MakeCanonicalCombatOperationExecutor();
    FOGCombatFieldWitnessResolver MakeCanonicalCombatFieldWitnessResolver();
    friend class UOGNativeBattlefieldSubsystem;
    bool bObservingNativeFields=false;
    bool SettleNativeCombatFieldObservations(FOGTurnBattle& Candidate,FString& Error);
    bool ObserveOwnedNativeFields(FString& Error);
    bool IsNativeBoundaryReceiptSuccessor(const FOGEntityId& Ruler,const FOGEntityId& Battle,const FOGEntityId& Sponsor,
        const FOGEntityId& Frontier,FString& Error) const;
    FOGCombatSpatialConditionResolver MakeCanonicalCombatSpatialResolver();
    bool AttachCanonicalCombatEvidence(const FOGTurnBattle& Candidate,int64 FirstSequence,FOGWorldEvent& Event,FString& Error) const;
    bool ValidateCanonicalEncounterParticipants(const FOGTurnBattleState& State,
        const FOGEntityId& Ruler,int64 WorldTick,FString& Error) const;
    bool ReconcileOwnedActionBaseline(FOGTurnBattle& Candidate,FString& Error) const;
    bool ReadRulerTurnCommandsFor(const FOGTurnBattle& Battle,const FOGEntityId& Participant,
        const FOGEntityId& Focus,TArray<FOGRulerTurnCommandView>& Out,FString& Error) const;
    bool PinEncounterDefinitions(const FOGTurnBattle& Battle,
        TArray<TUniquePtr<FOGDefinitionConsumerLease>>& Out,FString& Error);
    bool EncodeEncounterDefinitionClosure(const TArray<TUniquePtr<FOGDefinitionConsumerLease>>& Consumers,
        FString& Out,FString& Error) const;
    bool EncodeEncounterDefinitionSources(const TArray<TUniquePtr<FOGDefinitionConsumerLease>>& Consumers,
        FString& Out,FString& Error) const;
    void ReleaseCompletedEncounterDefinitions();
    FOGEntityId ActiveCombatRulerId;
    FOGEntityId PlayerTurnAutoBattleId;
    // Transient authority for one uninterrupted use of Turn Auto. Never restored.
    FGuid PlayerTurnAutoGrant;
    FOGEntityId TurnInspectionBattleId;
    TWeakObjectPtr<UObject> TurnInspectionOwner;
    bool HasStagedTurnMotion(const FOGTurnBattleState& State) const;
    FOGNativeCombatEventProvenance LastNativeCombatEvent;
    FOGEntityId LastNativeBattleReceipt;
    FOGEntityId LastNativeOpeningReceipt;
    struct FLiveTurnSetupWitness
    {
        FOGEntityId Battle;
        FOGCanonicalReadStamp Stamp;
        int64 DefinitionRevision=-1;
    };
    TOptional<FLiveTurnSetupWitness> LiveTurnSetupWitness;
    FGuid PlayerTurnSetupGeneration;
    void CaptureLiveTurnSetupWitness(const FOGEntityId& Battle,const FOGCanonicalReadStamp& Transaction,
        int64 DefinitionRevision,const FGuid& Generation,bool bAdmitted);
    FOGNativeBattleOutcome LastNativeBattleOutcome;
    struct FNativeProjectileCommitEvidence
    {
        FOGWorldProjectileView Projectile;
        TSharedPtr<FJsonObject> PhysicalWitness;
        TSharedPtr<FJsonObject> EquipmentUse;
        TMap<FOGEntityId,TWeakObjectPtr<AOGWorldPrototypeCharacter>> PerfectDodgeBodies;
        bool bAcceptedBodyContact=false;
    };
    bool ExecuteWorldCombatMutation(FName Operation,const FOGResolvedCombatAction* Cause,
        int32 StepIndex,bool PublishRootMotion,TFunctionRef<bool(FOGTurnBattle&,FString&)> Execute,FString& Error,
        const FOGCombatPhaseTransitionWitness* PhaseWitness=nullptr,
        const FNativeProjectileCommitEvidence* ProjectileEvidence=nullptr);
    bool ResolveOwnedCombatPhaseEdge(const FOGTurnBattle& Battle,const FOGContentId& PhaseEdgeId,
        EOGCombatExecutionMode& OutMode,FString& Error,FOGCombatPhaseTransitionWitness* OutWitness=nullptr) const;
    struct FAuthoredPhaseRequest
    {
        FOGEntityId Battle,Receipt,Boss;
        FOGContentId Edge,Skill;
        int64 FirstSequence=-1,Completion=-1,Phase=-1;
    };
    TOptional<FAuthoredPhaseRequest> PendingAuthoredPhaseRequest;
    bool FindCommittedAuthoredPhaseRequest(const FOGTurnBattle& Battle,const FOGEntityId& Receipt,
        int64 FirstSequence,FAuthoredPhaseRequest& Out) const;
    bool AttachAuthoredPhaseRequest(const FOGTurnBattle& Candidate,int64 FirstSequence,FOGWorldEvent& Event,FString& Error) const;
    bool ReadAuthoredPhaseRequest(const FOGTurnBattle& Battle,const FOGWorldEvent& Event,
        TOptional<FAuthoredPhaseRequest>& Request,FString& Error) const;
    static FOGEntityId AuthoredPhaseClaimId(const FOGEntityId& Sponsor);
    bool VerifyAuthoredPhaseSponsorFrontier(const FAuthoredPhaseRequest& Request,FString& Error) const;
    bool TryClaimAuthoredPhaseRequest(const FAuthoredPhaseRequest& Request,FString& Error);
    void QueueCommittedAuthoredPhaseRequest(const FOGWorldEvent& Event);
    void DispatchCommittedAuthoredPhaseRequest();
    bool SetOwnedCombatExecutionModeInternal(const FOGContentId& PhaseEdgeId,const FAuthoredPhaseRequest* Request,FString& Error);
    bool ValidateOwnedWorldParticipants(const FOGTurnBattleState& State,const FOGEntityId& Ruler,FString& Error) const;
    bool TickWorldCombat(float DeltaSeconds);
    bool AdvanceWorldWithdrawals(FString& Error);
    bool CommitWorldPartyPresenceTransfer(const FOGTurnBattleState& Before,
        const FOGTurnBattleState& After,FString& Error);
    bool CommitWorldCombatDeparturePresence(const FOGTurnBattleState& Before,
        const FOGTurnBattleState& After,FString& Error);
    FString LastWorldCombatClockError;
    TSharedPtr<FOGWorldStoreCommittedEvents> ObservedWorldEventFeed;
    TMap<FOGEntityId,TSharedPtr<FOGWorldStoreCommittedEvents>> EntityEventFeeds;
    FDelegateHandle WorldEventFeedHandle;
    uint64 WorldEventFeedGeneration=0;
    TArray<FOGWorldEvent> QueuedCommittedWorldEvents;
    bool bFlushingCommittedWorldEvents=false;
    void BindWorldEventFeed();
    void ReleaseWorldEventFeed();
    void QueueCommittedWorldEvents(const TArray<FOGWorldEvent>& Events,uint64 Generation);
    void FlushCommittedWorldEvents();
    FTSTicker::FDelegateHandle WorldCombatTickerHandle;
    TWeakObjectPtr<UWorld> WorldCombatClockWorld;
    double LastWorldCombatSeconds=-1;
    double WorldCombatFractionalMilliseconds=0;
    TMap<FOGEntityId,FOGResolvedCombatAction> NativeWorldCastRequests;
    TUniquePtr<FOGCanonicalClockRuntime> CanonicalClock;
    TUniquePtr<FOGFoundationStrategicRuntime> StrategicRuntime;
    TUniquePtr<FOGWorldStrategicRuntime> WorldStrategicRuntime;
    TSharedPtr<FOGLocallyInstalledPackageProvider> InstalledPackageProvider;
    TUniquePtr<FOGOptionalPackageHost> OptionalPackageHost;
    TMap<FOGContentId,FString> DefinitionPackageRestoreFailures;
    bool RestoreActivatedDefinitionPackages(FString& Error, bool bRetryFailedOnly = false);
    void PublishReleasedDefinitionPackages();
    bool bReleasedDefinitionPublicationPending=false;
    bool bPublishingReleasedDefinitions=false;
    FOGOptionalPackageHostCallbacks OptionalPackageCallbacks;
    bool bOptionalPackageHostConfigured = false;
    FOGPerformanceTelemetry PerformanceTelemetry;
    FTSTicker::FDelegateHandle PerformanceTickerHandle;
    FTSTicker::FDelegateHandle CanonicalClockTickerHandle;
    FDelegateHandle WillDeactivateHandle;
    FDelegateHandle HasReactivatedHandle;
    FDelegateHandle WillEnterBackgroundHandle;
    FDelegateHandle HasEnteredForegroundHandle;
    bool bCoreReady = false;
    // Retained across a failed teardown: no live simulation until the old runtime is fully released.
    bool bReleasingCanonicalRuntime = false;
    bool bCanonicalReleaseCallInProgress = false;
    FOGApplicationLifecycleState ApplicationLifecycle;
    bool bLifecycleCheckpointPending = false;
    bool bSkipNextPerformanceSample = false;
    bool bCanonicalClockNeedsCatchup = false;
};
