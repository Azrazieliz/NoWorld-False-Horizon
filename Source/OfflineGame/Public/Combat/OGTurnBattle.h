#pragma once

#include "CoreMinimal.h"
#include "Combat/OGCombatIdentityRules.h"
#include "Combat/OGCombatLog.h"
#include "Combat/OGCombatRankHooks.h"
#include "Combat/OGCombatTriggerRuntime.h"
#include "Combat/OGCombatTypes.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGNativeCombatPassive.h"
#include "Combat/OGWorldAbilityDefinition.h"
#include "Rules/OGRulePriority.h"
#include "Combat/OGWorldEncounterFlow.h"
#include "Combat/OGNativeCombatField.h"
#include "OGTurnBattle.generated.h"

class UOGRulerTurnCommand;
class UOGGameCoreSubsystem;
class FJsonObject;
struct FOGPlayerTurnRule;
struct FOGTeamSequenceReview;
struct FOGDomainConstructedPower;

UENUM(BlueprintType)
enum class EOGTurnBattleStatus : uint8
{
    NotStarted,
    Running,
    Completed
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGTurnSuccessionLane
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int32 LaneIndex = 0;

    /** Preferred order: opening unit -> second-wave -> third-wave. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<FOGEntityId> OrderedUnitIds;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGTurnTeamState
{
    GENERATED_BODY()

    static constexpr int32 MaxRosterSize = 18;
    static constexpr int32 MaxActiveSize = 6;
    static constexpr int32 MaxLaneSize = 3;
    static constexpr int32 MaxLaneCount = 6;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int32 TeamIndex = 0;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<FOGTurnSuccessionLane> Lanes;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGEntityId LeaderUnitId;

    int32 GetRosterSize() const
    {
        int32 Count = 0;
        for (const FOGTurnSuccessionLane& Lane : Lanes)
        {
            Count += Lane.OrderedUnitIds.Num();
        }
        return Count;
    }
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGTurnBattleState
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGEntityId BattleId;
    UPROPERTY(BlueprintReadOnly) FOGContentId EncounterDefinitionId;
    /** Real authored role assignments survive history/recovery. Empty on older
     * encounters; no rematch invents a lost assignment from a display label. */
    UPROPERTY() TMap<FOGEntityId,FName> ParticipantRoles;

    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGCombatExecutionMode ExecutionMode=EOGCombatExecutionMode::Turn;
    /** Local gameplay milliseconds; menu/offline calendar time cannot silently advance an active cast. */
    UPROPERTY(BlueprintReadOnly) int64 WorldElapsedMilliseconds=0;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    EOGTurnBattleStatus Status = EOGTurnBattleStatus::NotStarted;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<FOGTurnTeamState> Teams;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<FOGCombatUnitState> Units;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int64 CurrentActionValue = 0;

    UPROPERTY(BlueprintReadOnly) TArray<FOGContentId> RulerCommandSlots;
    UPROPERTY(BlueprintReadOnly) TMap<FOGContentId, int32> RulerCommandUses;
    UPROPERTY(BlueprintReadOnly) TMap<FOGContentId, int64> RulerCommandReadyAt;
    UPROPERTY(BlueprintReadOnly) int64 ResolvedOrdinaryTurns = 0;

    /** Immediate World party is canonical encounter state; the bodies are native projections. */
    UPROPERTY(BlueprintReadOnly) FOGEntityId WorldPartyRulerId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId WorldPartyControlledId;
    /** Exact encounter-authorized immediate return/delayed-death condition. */
    UPROPERTY(BlueprintReadOnly) FOGContentId WorldPartyRulerContinuationEffect;
    UPROPERTY(BlueprintReadOnly) bool bWorldPartyRulerDefeatTerminal=false;
    UPROPERTY(BlueprintReadOnly) TArray<FOGEntityId> WorldPartyMembers;
    /** A reserve member is present only for this exact accepted QTE cast. */
    UPROPERTY(BlueprintReadOnly) TMap<FOGEntityId, FOGEntityId> WorldPartyAssistCasts;
    UPROPERTY() TMap<FOGEntityId,FOGWorldWithdrawalRequest> WorldWithdrawalRequests;

    /** Ordinary field reserves do not sustain World combat; immediate party members do. */
    bool KeepsTeamInContention(const FOGCombatUnitState& Unit) const
    {
        return ExecutionMode==EOGCombatExecutionMode::World ? (!(bWorldPartyRulerDefeatTerminal && WorldPartyMembers.Contains(Unit.UnitEntityId)) && (Unit.IsLivingFieldTarget() ||
            (WorldPartyMembers.Contains(Unit.UnitEntityId) && Unit.Presence!=EOGCombatPresence::Removed && Unit.IsAlive())))
            : (Unit.Presence!=EOGCombatPresence::Removed && Unit.IsAlive());
    }
};

/**
 * An effect instance already validated by the registered mechanic engine.
 * Source-provenance, authoritative potency and spatial checks are performed
 * by the engine supplying this event, NEVER by a user-controlled JSON flag.
 */
enum class EOGLuminousFieldRule : uint8
{
    BaseNocturneSeverance, BaseRekindlingEdict, BaseLastRose,
    BaseBoundaryCollision, AlterBloodReversal, AlterThornUnbinding,
    AlterMirrorDebt, AlterBoundaryDecree
};
struct FOGLuminousRegisteredEffectContest
{
    EOGLuminousFieldRule Rule = EOGLuminousFieldRule::BaseNocturneSeverance;
    FOGEntityId OwnerManifestationId;
    FOGEntityId TargetUnitId;
    FOGContentId RegisteredEffectId;
    // Exact runtime instance; a content definition alone is not a removable effect.
    FOGEntityId RegisteredEffectInstanceId;
    FOGEntityId EffectSourceId;
    FOGRulePriority AttackingPriority;
    FOGRulePriority DefendingPriority;
    // These statements must originate from registered typed content/state;
    // UI JSON must never be accepted as a substitute.
    bool bRegisteredTemporaryEffect = false;
    bool bSpecificEffectFamilyEligible = false;
    bool bPerceptuallyObserved = false;
    bool bInAuthorizedFieldFootprint = false;
    bool bProjectionCopyNotOriginal = false;
    bool bPreviouslyRecordedSameContentEffect = false;
    bool bCooldownElapsed = false; // actual World ms deadline (not inferred)
    bool bBoundaryOverlapSegment = false;
};
using FOGLuminousAcceptedFieldEligibility = TFunction<
    bool(const FOGCombatUnitState&,const FOGContentId&,FString&)>;

// Registered native source of truth only. Never parse client-provided claims
// of blood anatomy, susceptibility, soul continuity or superior Authority.
using FOGLuminousNativeBloodEligibility = TFunction<bool(
    const FOGCombatUnitState& Attacker,
    const FOGCombatUnitState& Target,
    const FOGContentId& RegisteredStatusFamily)>;
using FOGLuminousNativeRevivalEligibility = TFunction<bool(
    const FOGCombatUnitState& RestoringManifestation,
    const FOGCombatUnitState& IncapacitatedTarget,
    bool bAllyCovenant)>;

using FOGLuminousRegisteredEffectRemoval = TFunction<
    bool(const FOGLuminousRegisteredEffectContest&,FString&)>;
// Read-only native effect/provenance/spatial/priority proof, not caller flags.
using FOGLuminousRegisteredContestEvidence = TFunction<
    bool(const FOGLuminousRegisteredEffectContest&,FString&)>;

class FOGTurnBattle;
struct FOGLegacyLuminousCombatState;
class IOGWorldStore;
struct FOGNativeTacticalAssessment;
struct FOGWorldEvent;
struct FOGNativeEarnedKitAdmission;
class UOGCharacterVersionTransitionDefinition;
USTRUCT()
struct OFFLINEGAME_API FOGNativeKitAdmissionSnapshot
{
    GENERATED_BODY()
    UPROPERTY() FOGResolvedSkillSet Skills;
    UPROPERTY() FString AuthorityJson;
    // V31 checkpoint suffix. Keep the two original reflected properties
    // unchanged for v18-v30 snapshots and serialize these links separately.
    // Only the exact outgoing edge of a continuing Version owns this proof.
    FOGContentId VersionRuleId;
    FOGEntityId TransitionId,CombatReceiptId,PriorCombatReceiptId,TransitionLifeId;
    int64 TransitionSequence=-1,TransitionRevision=-1;
};
/** Successful query distinguishes an absent capability from unavailable canonical authority. */
using FOGCombatSourceCapabilityResolver=TFunction<bool(const FOGCombatUnitState&,const TArray<FName>&,bool&,FString&)>;
using FOGCombatSkillAuthorityResolver=TFunction<bool(const FOGCombatUnitState&,const FOGContentId&,bool&,FString&)>;
using FOGCombatCanonicalConditionResolver=TFunction<bool(const FOGCombatUnitState&,const FOGCombatUnitState&,
    EOGNativeConditionSubject,const FString&,bool&,FString&)>;
/** Native geometry/actor evidence is rebound by the owning Core. It cannot be
 * supplied as a command argument or serialized executable callback. */
using FOGCombatFieldWitnessResolver=TFunction<bool(const FOGTurnBattleState&,
    const FOGNativeCombatFieldSpecification&,FOGNativeFieldInstance&,FString&)>;
using FOGCombatSpatialConditionResolver=TFunction<bool(const FOGTurnBattleState&,
    const FOGCombatUnitState&,const FOGCombatUnitState&,const FOGNativeConditionNode&,bool&,FString&)>;
/** Canonical operation execution is bound only to the owner's active action transaction. */
using FOGCombatCanonicalOperationExecutor=TFunction<bool(const FOGEntityId&,const FOGResolvedCombatAction&,
    const FOGCombatUnitState&,FOGCombatUnitState&,const FOGNativeAbilityEffectOperation&,int32,FOGEntityId&,FString&)>;
/** Fresh native authority supplied by installed code, never deserialized executable callbacks. */
struct OFFLINEGAME_API FOGCombatRecoveryBindings
{
    FOGIdentityExclusivityContext Identity;
    FOGCombatConditionEvaluator Conditions;
    FOGRankSuppressionResolver Rank;
    TFunction<bool(FOGTurnBattle&,FString&)> RebindSpecialized;
    FOGCombatSourceCapabilityResolver SourceCapabilities;
    FOGCombatSkillAuthorityResolver SkillAuthority;
    FOGCombatCanonicalConditionResolver CanonicalConditions;
    FOGCombatFieldWitnessResolver FieldWitnesses;
    FOGCombatSpatialConditionResolver SpatialConditions;
    FOGCombatCanonicalOperationExecutor CanonicalOperations;
};

class OFFLINEGAME_API FOGTurnBattle
{
public:
    bool Initialize(
        const FOGTurnBattleState& InitialState,
        FString& OutError);

    bool Initialize(
        const FOGTurnBattleState& InitialState,
        TArray<FOGCombatTriggerBinding> TriggerBindings,
        FOGCombatConditionEvaluator ConditionEvaluator,
        FString& OutError);

    bool Initialize(
        const FOGTurnBattleState& InitialState,
        TArray<FOGCombatTriggerBinding> TriggerBindings,
        FOGCombatConditionEvaluator ConditionEvaluator,
        FOGIdentityExclusivityContext IdentityContext,
        FOGRankSuppressionResolver RankResolver,
        FString& OutError);

    bool Initialize(const FOGTurnBattleState& InitialState,TArray<FOGCombatTriggerBinding> TriggerBindings,
        FOGCombatConditionEvaluator Conditions,FOGIdentityExclusivityContext Identity,
        FOGRankSuppressionResolver Rank,TArray<FOGNativePassiveBinding> Passives,FString& Error);
    /** Complete opening reactions after native ability/resource admission. Atomic on failure. */
    bool ResolveNativeOpeningReactions(FString& Error);
    /** Project already committed inventory healing into this encounter. Does not execute a second action. */
    bool ReconcileCommittedHealth(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 LastActionTick,
        int64 WorldTick,bool& Changed,FString& Error,const FOGWorldEvent* InventoryEvent=nullptr);
    /** Re-read canonical effective Rank through the already admitted suppression authority. */
    bool ReconcileCommittedRank(IOGWorldStore& Store,int64 WorldTick,FString& Error);
    const TArray<FOGNativeReactionRecord>& GetLastNativeReactions() const { return LastNativeReactions; }
    bool CanAdmitNativeAbility(const FOGCombatUnitState& Source,const FOGContentId& Skill) const;
    /** Exact settled runtime image. Presentation and native callback closures are not persisted. */
    bool ExportNativeCheckpoint(TArray<uint8>& Out,FString& Error) const;
    bool RestoreNativeCheckpoint(const TArray<uint8>& Bytes,FOGRankSuppressionResolver Rank,FString& Error);
    bool RestoreNativeCheckpointWithBindings(const TArray<uint8>& Bytes,FOGCombatRecoveryBindings Bindings,FString& Error);
    bool ReadWorldCastRecovery(const FOGEntityId& Cast,FOGResolvedCombatAction& Root,
        FOGWorldAbilitySpecification& Specification,TSet<int32>& Completed,int64& Started) const;
    const FOGTurnBattleState& GetState() const { return State; }
    /** Trusted installed C++ mechanisms access only their encounter-local state.
     * Save content and Blueprint input cannot manufacture extension factories. */
    FOGNativeCombatExtensionState* FindMechanismState(FName Id);
    const FOGNativeCombatExtensionState* FindMechanismState(FName Id) const;
    FOGNativeCombatExtensionState* EnsureMechanismState(FName Id,FString& Error);
    const FOGCombatLog& GetLog() const { return Log; }

    // Explicit bridge from the already-authoritative, per-Manifestation
    // ultimate-charge resolver. Never infer a free global team charge.
    bool SetResolvedLuminousUltimateCharge(
        const FOGEntityId& ManifestationId,
        int32 ChargePercent,
        FString& OutError);
    int32 GetResolvedLuminousUltimateCharge(
        const FOGEntityId& ManifestationId) const;

    // Compatibility entry points used by the legacy installed authority.
    void BindLuminousAuthoritativeStatusGates(FOGLuminousNativeBloodEligibility InBlood,
        FOGLuminousNativeRevivalEligibility InRevival,FOGContentId InAcceptedBleedFamilyId);
    void BindApprovedLuminousFieldEligibility(FOGLuminousAcceptedFieldEligibility InGate);
    void BindLuminousRegisteredContestEvidence(FOGLuminousRegisteredContestEvidence InValidator);

    // Registered effect engine supplies one concrete effect instance and a
    // lawful on-success removal callback; no global immunity suppression.
    bool TryResolveLuminousRegisteredFieldContest(
        const FOGLuminousRegisteredEffectContest& Contest,
        const FOGLuminousRegisteredEffectRemoval& RemoveOneEligibleEffect,
        bool& bOutWonSpecificContest,
        FString& OutError);

    int32 SelectNextActingUnitIndex() const;
    const TArray<FOGQueuedTriggeredAction>& GetPendingTriggeredActions() const { return PendingTriggeredActions; }

    /** Expands authored AoE abilities to every eligible living active field
     * ally/enemy. Caller-selected primary keeps any primary-specific bonuses.
     * Applied AGAIN inside the authoritative executor: UI cannot omit units. */
    bool ExpandApprovedFieldTargets(const FOGResolvedCombatAction& Original,
        FOGResolvedCombatAction& Expanded, bool& bOutArea,
        FString& OutError) const;

    /** Read-only command readiness: same expansion, actor/timeline and approved preflight used on submission. */
    bool ValidateResolvedAction(const FOGResolvedCombatAction& Action,
        FOGResolvedCombatAction& Expanded, FString& OutError, bool* AuthorityFailed=nullptr) const;
    bool ReadMechanismCommandResources(const FOGEntityId& UnitId,
        int32& Resource,int32& Charge,int32& OwnerActions) const;
    /** Exact owner-action projection; legacy int32 overload fails when not representable. */
    bool ReadMechanismCommandResources(const FOGEntityId& UnitId,
        int32& Resource,int32& Charge,int64& OwnerActions) const;
    // Historical API retained for existing Blueprint/native presentation callers.
    bool ReadLuminousCommandResources(const FOGEntityId& UnitId,
        int32& Resource, int32& Charge, int32& OwnerActions) const
    { return ReadMechanismCommandResources(UnitId,Resource,Charge,OwnerActions); }

    /** Production sessions require an actual executor; isolated timeline/replay adapters opt in explicitly. */
    void RequireNativeActionExecutors(bool Required) { bRequireNativeExecutors=Required; }
    bool ConfigureNativeResource(const FOGEntityId& UnitId,const FOGCombatResourceSpecification& Specification,FString& Error);
    bool CanApplyEarnedKitAdmission(const FOGEntityId& Owner,FString& Error) const;
    bool ApplyEarnedKitAdmission(const FOGNativeEarnedKitAdmission& Admission,FString& Error);
    /** Installed read-only authority; executable callbacks are never loaded from a save. */
    void BindSourceCapabilities(FOGCombatSourceCapabilityResolver Resolver) { SourceCapabilities=MoveTemp(Resolver); }
    void BindSkillAuthority(FOGCombatSkillAuthorityResolver Resolver) { SkillAuthority=MoveTemp(Resolver); }
    void BindCanonicalConditions(FOGCombatCanonicalConditionResolver Resolver) { CanonicalConditions=MoveTemp(Resolver); }
    void BindSpatialConditions(FOGCombatSpatialConditionResolver Resolver) { SpatialConditions=MoveTemp(Resolver); }
    bool RegisterNativeAbility(const FOGNativeAbilityDefinition& Definition,FString& Error);
    bool HasNativeActionExecutor(const FOGCombatUnitState& Source,const FOGContentId& Skill,FString& Error) const;
    FName ResolveNativeAbilityMotion(const FOGCombatUnitState& Source,const FOGContentId& Skill) const;
    bool RegisterWorldAbility(const FOGWorldAbilitySpecification& Specification,FString& Error,
        const FOGContentId& DefinitionId={});
    const FOGWorldAbilitySpecification* FindWorldAbility(const FOGCombatUnitState& Unit,const FOGContentId& Skill) const;
    bool IsWorldDamagingStep(const FOGCombatUnitState& Unit,const FOGContentId& Skill,int32 Step) const;
    bool FilterWorldContacts(const FOGResolvedCombatAction& Root,const TArray<FOGEntityId>& Raw,TArray<FOGEntityId>& Out,FString& Error) const;
    bool SetExecutionMode(EOGCombatExecutionMode Mode,FString& Error);
    bool CanBeginWorldAbility(const FOGResolvedCombatAction& Root,FString& Error) const;
    bool BeginWorldAbility(const FOGResolvedCombatAction& Root,FString& Error);
    bool ApplyWorldAbilityStep(const FOGEntityId& CastId,int32 StepIndex,const TArray<FOGEntityId>& Contacts,FString& Error);
    bool CancelWorldAbility(const FOGEntityId& CastId,FString& Error);
    bool AdvanceWorldCombatClock(int64 TargetMilliseconds,FString& Error);
    bool ConfigureWorldParty(const FOGEntityId& Ruler,const TArray<FOGEntityId>& Members,
        const FOGEntityId& Controlled,const FOGContentId& RulerContinuationEffect,FString& Error);
    bool SwitchWorldParty(const FOGEntityId& Target,FString& Error);
    bool CanBeginWorldPartyAssist(const FOGResolvedCombatAction& Action,FString& Error) const;
    bool ValidateWorldPartyState(FString& Error) const;
    bool RequestWorldWithdrawal(const FOGEntityId& Initiator,const FOGWorldDisengagementRule& Rule,FString& Error);
    bool ObserveWorldWithdrawal(const FOGEntityId& Initiator,bool bPhysicalConditionsHold,FString& Error);
    bool CancelWorldWithdrawal(const FOGEntityId& Initiator,FString& Error);
    bool ValidateWorldWithdrawalState(FString& Error) const;

    bool ReadWorldCast(const FOGEntityId& CastId,FOGWorldAbilityCastView& Out) const;
    static FOGEntityId WorldProjectileId(const FOGEntityId& Cast,int32 Step,int32 Delivery=0);
    int32 GetWorldProjectileLaunchCount(const FOGEntityId& Cast,int32 Step) const;
    bool ReadWorldProjectile(const FOGEntityId&,FOGWorldProjectileView&) const;
    void GetWorldProjectiles(TArray<FOGWorldProjectileView>& Out) const;
    void GetNativeKitAdmissionSnapshots(const FOGEntityId& Unit,TArray<FOGNativeKitAdmissionSnapshot>& Out) const
    { const auto* History=NativeKitAdmissionHistory.Find(Unit); Out=History?*History:TArray<FOGNativeKitAdmissionSnapshot>(); }
    bool ReadWorldProjectileRecovery(const FOGEntityId&,FOGResolvedCombatAction&,
        FOGWorldAbilitySpecification&,FString& Error) const;
    FOGContentId FindWorldAbilityDefinitionId(const FOGWorldAbilitySpecification&) const;
    bool LaunchWorldProjectile(const FOGEntityId& Cast,int32 Step,const FVector& Origin,const FVector& Direction,FString&,int32 Delivery=0);
    bool ApplyWorldProjectileContact(const FOGEntityId&,const TArray<FOGEntityId>& Contacts,FString&);
    bool RetireWorldProjectile(const FOGEntityId&,FName Reason,FString&);
    bool FilterWorldProjectileContacts(const FOGEntityId&,const TArray<FOGEntityId>&,
        TArray<FOGEntityId>& Out,FString&) const;
    bool ReconcileWorldProjectiles(FString&);
    bool HasIndependentWorldProjectiles() const { return !WorldProjectiles.IsEmpty(); }
    bool IsWorldProjectileDamagingStep(const FOGEntityId& Projectile) const;
    bool TryInterceptWorldProjectile(const FOGEntityId& Projectile,const FOGEntityId& Field,bool& Intercepted,FString&);
    /** Read-only direction-rate from the current committed geometry and original
     * delivery/field sources. Native custody independently authenticates the
     * actual volumes before using the result; no contact is asserted. */
    bool QueryWorldProjectileSteering(const FOGEntityId& Projectile,const FVector& Point,FVector& DirectionRate,FString& Error) const;
    FOGEntityId GetUnitWorldCast(const FOGEntityId& UnitId) const;
    int64 GetWorldAbilityReadyAt(const FOGEntityId& UnitId,const FOGContentId& Skill) const;
    void GetWorldCasts(TArray<FOGWorldAbilityCastView>& Out) const
    {
        Out.Reset(); for (const auto& Pair:WorldCasts) { FOGWorldAbilityCastView View; if (ReadWorldCast(Pair.Key,View)) Out.Add(View); }
        Out.Sort([](const auto& A,const auto& B){return A.CastId.ToString()<B.CastId.ToString();});
    }
    bool HasPendingWorldCasts() const { return !WorldCasts.IsEmpty(); }
    bool RegisterNativeEffect(const FOGNativeEffectDefinition& Definition,FString& Error);
    bool RegisterNativeField(const FOGNativeCombatFieldSpecification& Definition,FString& Error);
    void BindFieldWitnesses(FOGCombatFieldWitnessResolver Resolver) { NativeFieldWitnesses=MoveTemp(Resolver); }
    void GetNativeFields(TArray<FOGNativeFieldInstance>& Out) const;
    void GetNativeFieldDefinitions(TArray<FOGNativeCombatFieldSpecification>& Out) const;
    const FOGNativeCombatFieldSpecification* FindNativeFieldDefinition(const FOGContentId& Id) const
    { return NativeFieldDefinitions.Find(Id); }
    /** Recovery verifies saved membership instead of replaying entry/exit. */
    bool RefreshNativeFields(FString& Error,bool bRecovery=false);
    FOGCombatStats GetNativeEffectiveStats(const FOGEntityId& UnitId) const;
    // Current-state magnitude only; no prediction of later before-effects, RNG, or settlement.
    bool TryPreviewNativePacketMagnitude(const FOGNativeAbilityPacket& Packet,const FOGCombatUnitState& Source,
        const FOGCombatUnitState& Target,FOGLargeNumber& Amount) const;
    /** Actual admitted encounter/canonical state, without mutation or RNG. */
    bool EvaluateNativeMechanicalCondition(const FOGNativeMechanicalCondition& Condition,
        const FOGCombatUnitState& Source,const FOGCombatUnitState& Target,bool& Pass,FString& Error,
        const FOGEntityId* RequiredOtherAlly=nullptr) const;
    bool AssessNativeTacticalAction(const FOGResolvedCombatAction& Action,FOGNativeTacticalAssessment& Out,FString& Error) const;
    bool ReviewTeamSequence(const FOGPlayerTurnRule& Rule,FOGTeamSequenceReview& Out,FString& Error) const;
    bool EvaluateNativeTacticalRuleConditions(const FOGPlayerTurnRule& Rule,const FOGCombatUnitState& Source,
        const FOGCombatUnitState& Focus,bool& Match,FString& Error) const;
    /** Shared typed rule conflict; native adapters may use the same Authority
     * resolver with their actual damage category and authored incoming claim. */
    bool ResolveNativeDamageRules(const FOGCombatUnitState& Source,const FOGCombatUnitState& Target,
        const FOGContentId& Skill,EOGBaseDamageType Type,const FOGRulePriority& Incoming,
        const FOGLargeNumber& Amount,FOGLargeNumber& Resolved,bool& ConvertsToHealing,
        FOGEntityId& RuleInstance,FString& Error,bool bAuthoredHpLoss=false,int32* RuleIndex=nullptr,bool bSurvivalStage=false) const;
    const FOGNativeAbilityDefinition* ReadNativeAbilityDefinition(const FOGCombatUnitState& Source,const FOGContentId& Skill) const
    { return FindNativeAbility(Source,Skill); }
    bool HasNativeEffect(const FOGEntityId& UnitId,const FOGContentId& Id,bool Family=false) const;
    const FOGNativeEffectDefinition* FindNativeEffectDefinition(const FOGContentId& Id) const
    { return NativeEffectDefinitions.Find(Id); }
    FString DescribeNativeEffects(const FOGEntityId& UnitId) const;
    int64 GetNativeAbilityRevision() const { return NativeAbilityRevision; }

    bool ApplyResolvedAction(
        const FOGResolvedCombatAction& Action,
        FString& OutError,bool bRequireExactTargets=false);

    bool ApplyDamage(
        const FOGEntityId& SourceUnitId,
        const FOGEntityId& TargetUnitId,
        const FOGLargeNumber& Amount,
        const FOGContentId& SkillId,
        FString& OutError,
        bool bPeriodicContribution = false);

    /** Exactly the HP lost by the most recently resolved damage event,
     * after barriers and overkill but before any defeat-triggered revival.
     * Never infer actual HP loss by inspecting HP after an OnDefeat reaction. */
    FOGLargeNumber GetLastEffectiveHpDamage(
        const FOGEntityId& TargetId) const
    {
        return LastEffectiveHpDamage.FindRef(TargetId);
    }

    bool ApplyHealing(
        const FOGEntityId& SourceUnitId,
        const FOGEntityId& TargetUnitId,
        const FOGLargeNumber& Amount,
        const FOGContentId& SkillId,
        FString& OutError);

    bool ChangePresence(
        const FOGEntityId& UnitId,
        EOGCombatPresence NewPresence,
        FString& OutError);

    /**
     * Finalizes a completed action after all OnDefeat/revival actions have been
     * resolved. Direct successors are preferred. Any still-empty battlefield
     * lane is then filled from other surviving reserves when possible.
     */
    bool ResolvePendingReplacements(FString& OutError);

    /** Triggered actions are resolved by the normal effect/action layer. */
    TArray<FOGQueuedTriggeredAction> DrainTriggeredActions();

    bool ResolveRankSuppressionMultiplier(
        const FOGEntityId& SourceUnitId,
        const FOGEntityId& TargetUnitId,
        FName ChannelId,
        int32& OutMultiplierBps,
        FString& OutError) const;

    /**
     * Call after a queued triggered action has fully applied its effects.
     * The last completed defeat-trigger action automatically closes the revival
     * window and performs succession/rebalancing.
     */
    bool CompleteTriggeredAction(
        int64 QueueSequence,
        FString& OutError);

private:
    friend class FOGNativeCombatCheckpointCodec;
    friend class FOGCombatPersonalExperience;
    friend class FOGPreparedVersionTransition;
    bool ApplyPreparedKitAdmission(const FOGNativeEarnedKitAdmission& Admission,
        const UOGCharacterVersionTransitionDefinition* Change,FString& Error);
    void CompactSettledHistory(bool bCheckpoint);
    // Narrow read-only intelligence adapter; rejects external/native state
    // before copying and never publishes a candidate over this live battle.
    friend class FOGCombatCandidateEvaluation;
    // Historical exercises own a detached native battle and no World writer.
    friend class FOGHistoricalCombatReplay;
#if WITH_DEV_AUTOMATION_TESTS
    friend class FOGWorldCheckpointCastAuthorityTest;
    friend struct FOGCombatSequenceBoundaryFixture;
#endif
    // Transient only. Installed callbacks may update the existing detached
    // candidate in place, never publish another candidate over borrowed units.
    bool bCombatMutationCandidate=false;
    bool bExternalCombatStateBorrowed=false;
    bool CanBeginRootCombatMutation(FString& Error) const;
    bool ValidateCombatSequenceAdmission(FString& Error) const;
    bool CommitCombatCandidate(FOGTurnBattle&& Candidate,FString& Error);
    bool ApplyDamageMutating(const FOGEntityId& SourceUnitId,const FOGEntityId& TargetUnitId,
        const FOGLargeNumber& Amount,const FOGContentId& SkillId,FString& OutError,bool bPeriodicContribution=false,
        FOGLargeNumber* OutExactHpLoss=nullptr);
    bool ApplyHealingMutating(const FOGEntityId& SourceUnitId,const FOGEntityId& TargetUnitId,
        const FOGLargeNumber& Amount,const FOGContentId& SkillId,FString& OutError,
        const FOGLargeNumber* AuthoredRestorationLimit=nullptr,FOGLargeNumber* OutExactHpRestored=nullptr);
    bool ChangePresenceMutating(const FOGEntityId& UnitId,EOGCombatPresence NewPresence,FString& OutError);
    friend class UOGGameCoreSubsystem;
    bool ApplyRulerCommand(const FOGEntityId& Ruler, const UOGRulerTurnCommand& Definition,
        const TArray<FOGEntityId>& Targets, const FOGCombatUnitState* PowerSource, FString& Error);
    bool ApplyRulerFieldAttack(const UOGRulerTurnCommand& Definition, const FOGCombatUnitState& PowerSource,
        const TArray<FOGEntityId>& Targets, FString& Error);
    static uint64 BuildWorldCastSeed(const FOGEntityId& Battle,const FOGEntityId& Unit,const FOGContentId& Skill,int64 Sequence);
    bool BindWorldTransitionTurnSlots(FString& Error);
    bool SetExecutionModeMutating(EOGCombatExecutionMode Mode,FString& Error);
    bool CancelWorldWithdrawalMutating(const FOGEntityId& Initiator,FString& Error);
    struct FNativePassiveRule { FOGEntityId OwnerUnitId; FOGContentId PassiveSkillId; FOGNativePassiveTrigger Rule; };
    TMap<FString,FNativePassiveRule> NativePassiveRules;
    struct FNativeOwnerActivation { int64 Epoch=-1; int32 Count=0; };
    TMap<FOGEntityId,int64> NativeOwnerActionEpochs;
    TMap<FString,FNativeOwnerActivation> NativeOwnerActivationCounts;
    bool BeginNativeOwnerAction(const FOGEntityId& Unit,FString& Error);
    TSet<FString> NativePassiveActionOwners;
    FOGCombatConditionEvaluator NativeFallbackConditions;
    TOptional<FOGQueuedTriggeredAction> NativeReactionProof;
    // One owning canonical action can settle field observations before and
    // after its ordinary executor without renewing authored reaction budgets.
    TMap<FString,int32>* NativeRootActivationBudget=nullptr;
    TArray<FOGNativeReactionRecord> LastNativeReactions;
    static FString NativePassiveKey(const FOGEntityId& Owner,const FOGContentId& Id);
    bool InitializeNativePassives(const TArray<FOGNativePassiveBinding>& Passives,
        TArray<FOGCombatTriggerBinding>& Bindings,FString& Error);
    bool AppendNativePassives(const TArray<FOGNativePassiveBinding>& Passives,FString& Error);
    bool IsNativePassiveCurrentlyOwned(const FOGEntityId& Owner,const FOGContentId& Passive) const;
    bool EvaluateNativePassiveCondition(const FOGCombatTriggerBinding& Binding,
        const FOGConditionDefinition& Condition,const FOGCombatTriggerContext& Context) const;
    bool IsNativeAbilityAuthorized(const FOGCombatUnitState& Source,const FOGContentId& Skill) const;
    bool HasNativeReactionProof(const FOGCombatUnitState& Source,const FOGContentId& Skill) const;
    bool AllowsNativeReactionSource(const FOGCombatUnitState& Source,const FOGResolvedCombatAction& Action) const;
    bool IsTurnTeamLeader(const FOGCombatUnitState& Unit) const;
    bool DoesLeaderReactionReachReserves(const FOGCombatUnitState& Unit, const FOGResolvedCombatAction& Action) const;
    bool ResolveNativeReactions(FString& Error,TMap<FString,int32>* RootActivations=nullptr);
    bool HasAdmittedReactionExecutor(const FOGCombatUnitState& Owner,const FOGNativePassiveTrigger& Rule,const FOGContentId& Action) const;
    static FOGEntityId NativeReactionActionId(const FOGEntityId& BattleId,int64 QueueSequence);
    bool SelectNativeReactionTarget(const FOGQueuedTriggeredAction& Queued,const FNativePassiveRule& Rule,
        FOGResolvedCombatAction& Action,FString& Error,bool& AuthorityFailed) const;
    struct FWorldCast
    {
        FOGResolvedCombatAction Root;
        FOGContentId AcceptedVersion;
        FString AcceptedAbilityKey;
        FOGWorldAbilitySpecification Specification;
        int64 StartedAt=0;
        uint64 Seed=0;
        TSet<int32> CompletedSteps;
        TSet<int32> DispatchedProjectileSteps;
        TMap<int32,int32> ProjectileLaunchCounts;
        TMap<FString,int32> Activations;
        bool bCostsPaid=false;
        bool bHadContact=false;
        TSet<FOGEntityId> BeforeEffectTargets;
        TArray<FOGEntityId> ContactTargets;
        TArray<FOGEntityId> TransferredContactTargets;
    };
    static FString NativeAbilityStorageKey(const FOGNativeAbilityDefinition& Definition);
    const FOGNativeAbilityDefinition* FindAcceptedWorldCastAbility(const FWorldCast& Cast,const FOGCombatUnitState& Owner) const;
    bool HasCurrentWorldCastAbility(const FWorldCast& Cast,const FOGCombatUnitState& Owner,FString& Error) const;
    bool QueryNativeCapabilities(const FOGCombatUnitState& Source,const TArray<FName>& Required,bool& Allowed,FString& Error) const;
    TMap<FOGContentId,FOGWorldAbilitySpecification> WorldAbilities;
    TMap<FOGEntityId,FWorldCast> WorldCasts;
    struct FWorldDeliveryRoot
    {
        FWorldCast Cast;
        bool bCompletedNormally=false;
        bool bAfterEffectsSettled=false;
    };
    TMap<FOGEntityId,FWorldDeliveryRoot> WorldDeliveryRoots;
    TMap<FOGEntityId,FOGWorldProjectileView> WorldProjectiles;
    TOptional<FOGWorldProjectileView> NativeProjectileProof;
    bool bSettlingIndependentDelivery=false;
    const FWorldCast* FindWorldDeliveryCast(const FOGEntityId&) const;
    FWorldCast* FindMutableWorldDeliveryCast(const FOGEntityId&);
    bool WorldCastDispatchComplete(const FWorldCast&) const;
    bool HasNativeProjectileProof(const FOGCombatUnitState&,const FOGContentId&) const;
    const FOGNativeAbilityDefinition* FindNativeProjectileAbility(const FOGCombatUnitState&,const FOGContentId&) const;
    bool QueryWorldProjectileSource(const FOGWorldProjectileView&,bool& Allowed,FString&) const;
    bool RetireWorldProjectileMutating(const FOGEntityId&,FName Reason,FString&);
    bool ReconcileWorldProjectilesMutating(FString&);
    bool SettleWorldDeliveryRoot(const FOGEntityId&,FString&);
    bool RetainWorldDeliveryRoot(const FWorldCast&,bool CompletedNormally,FString&);
    bool RecordWorldProjectile(EOGCombatLogEventType,const FOGWorldProjectileView&,FName Reason,FString&,int64 ContactObservation=-1,const TArray<FOGEntityId>* ContactTargets=nullptr);
    /** Called only by the native custodian's already-issued collision witness. */
    bool SettleFieldInterception(const FOGEntityId&,const FOGEntityId&,const struct FOGNativeProjectileHitWitness*,bool&,bool&,FString&);
    bool SettleWorldBodyContact(const FOGEntityId&,const TArray<FOGEntityId>&,const struct FOGNativeProjectileHitWitness*,FString&);
    bool DeflectInCandidate(const FOGEntityId&,const FString&,bool,const FVector&,const FVector&,int64,bool&,FString&,const FOGNativeFieldInstance* TransferField=nullptr);
    bool TryDeflectWorldProjectile(const FOGEntityId&,const FString& PhysicalMaterial,bool HasCombatBody,
        const FVector& Incoming,const FVector& Normal,int64 ObservationOrdinal,bool& Deflected,FString&);
    int64 GetNextWorldProjectileTime() const;
    TMap<FString,int64> WorldAbilityReadyAt;
    /** Exact remaining fraction belongs to the accepted source. Absolute
     * deadlines still use the existing native clocks and readiness maps. */
    struct FNativeCooldownClock
    {
        FOGEntityId SourceUnitId,OriginActionId;
        FOGContentId SkillId,AcceptedVersion,WorldDefinitionId;
        FString AcceptedAbilityKey;
        EOGCombatExecutionMode Mode=EOGCombatExecutionMode::Turn;
        int64 RemainingUnits=0,AnchorWorldMilliseconds=0,AnchorOwnerActions=0,LastSequence=-1;
    };
    TMap<FString,FNativeCooldownClock> NativeCooldownClocks;
    bool ArmNativeCooldownClock(const FOGResolvedCombatAction&,const FOGCombatUnitState&,
        const FOGNativeAbilityDefinition&,const FOGContentId& AcceptedVersion,int64 OwnerActionAnchor,FString&);
    bool ReadNativeCooldownRemaining(const FNativeCooldownClock&,int64& Remaining,FString&) const;
    bool ConvertNativeCooldownClocks(EOGCombatExecutionMode Destination,FString&);
    bool ValidateNativeCooldownClock(const FString& Key,const FNativeCooldownClock&,FString&) const;
    bool RecordNativeCooldownClock(FNativeCooldownClock&,EOGCombatLogEventType,int64 PreviousSequence,FString&);
    TOptional<FOGResolvedCombatAction> WorldExecutionProof;
    bool ValidateNativeResource(const FOGCombatUnitState& Unit,const FOGCombatResourceValue& Value,FString& Error) const;
    bool SpendNativeAbilityCosts(const FOGResolvedCombatAction&,FOGCombatUnitState&,FString&);
    bool GrantNativeAbilityResources(const FOGResolvedCombatAction&,FOGCombatUnitState&,FString&);
    bool ExecuteNativePacketSlices(const FOGResolvedCombatAction&,FOGCombatUnitState&,const TArray<FOGNativeAbilityPacketSlice>&,FOGDeterministicRng&,FString&);
    bool FinishWorldAbility(const FOGEntityId& CastId,FString& Error);
    bool CancelWorldAbilityMutating(const FOGEntityId& CastId,FString& Error);
    bool PrepareWorldPartyAssist(const FOGResolvedCombatAction& Action,FString& Error);
    bool RetireWorldPartyAssist(const FOGEntityId& Cast,FString& Error);
    bool ResolveWorldPartyDefeatFallback(FString& Error);

    bool CompleteWorldOwnerAction(const FOGResolvedCombatAction& Root,FString& Error,bool bCompletedCast,
        TMap<FString,int32>* RootActivations=nullptr, const FOGContentId& AcceptedVersion=FOGContentId());
    void RecordNativeCompletedSkill(const FOGResolvedCombatAction& Action,int64 Sequence,const FOGContentId& AcceptedVersion);
    TMap<FOGContentId,FOGNativeEffectDefinition> NativeEffectDefinitions;
    TMap<FOGContentId,FOGNativeCombatFieldSpecification> NativeFieldDefinitions;
    TMap<FOGEntityId,FOGNativeFieldInstance> NativeFields;
    bool PulseNativeField(const FOGEntityId& Instance,const TCHAR* Reason,FString& Error);
    FOGCombatFieldWitnessResolver NativeFieldWitnesses;
    TMap<FOGEntityId,TArray<FOGNativeEffectModifier>> FieldStatProjections;
    TMap<FOGEntityId,TArray<FOGNativeContextualRule>> FieldRuleProjections;
    bool bRefreshingNativeFields=false;
    bool ExecuteNativeFieldOperation(const FOGResolvedCombatAction&,const FOGNativeAbilityEffectOperation&,
        int32 Index,const FOGEntityId& Target,FString& Error);
    bool RecordNativeField(EOGCombatLogEventType Type,const FOGNativeFieldInstance&,const FOGEntityId& Participant,
        const TCHAR* Reason,FString& Error);
    bool RemoveNativeField(const FOGEntityId& Id,const TCHAR* Reason,FString& Error);
    bool AdvanceNativeFieldOwnerAction(const FOGEntityId& Owner,FString& Error);
    const FOGNativeContextualRule* FindNativeContextualRule(const FOGEntityId& Recipient,const FOGEntityId& Instance) const;
    /** Derived from canonical Domain authority at the owning action boundary, rebuilt on recovery. */
    friend class FOGDomainPowerExecution;
    TMap<FOGEntityId,TArray<FOGNativeEffectModifier>> DomainStatProjections;
    TMap<FOGEntityId,TArray<FOGNativeContextualRule>> DomainRuleProjections;
    TSet<FOGContentId> DomainConditionEffectIds;
    /** Retains actual source revisions for the life of this derived native
     * projection. Recovery rebuilds it from the canonical construction receipt. */
    TArray<TSharedPtr<FOGDomainConstructedPower>> DomainConstructedPowerConsumers;
    FString DomainProjectionEvidenceJson;
    static bool IsNativeEffectExclusivelyOwned(const FOGNativeEffectDefinition& Definition,
        const FOGNativeEffectInstance& Effect,const FOGEntityId& Owner);
    bool ExecuteNativeEffects(const FOGResolvedCombatAction& Action,bool BeforePackets,FOGDeterministicRng& Rng,FString& Error,uint8 Scope=0);
    bool ApplyNativeEffect(const FOGNativeEffectDefinition& Definition,const FOGNativeAbilityEffectOperation& Operation,
        const FOGResolvedCombatAction& Action,const FOGEntityId& TargetId,int32 OperationIndex,FString& Error,
        const FOGNativeEffectInstance* Inherited=nullptr,const FOGEntityId& InheritedHolder={},bool* bApplied=nullptr);
    bool ExecuteNativeEffectComposition(const FOGResolvedCombatAction& Action,const FOGNativeAbilityEffectOperation& Operation,
        int32 Index,const FOGEntityId& Target,FOGDeterministicRng& Rng,FString& Error);
    bool ExecuteNativeEffectDetonation(const FOGResolvedCombatAction& Action,const FOGNativeAbilityEffectOperation& Operation,
        int32 Index,const FOGEntityId& Target,FOGDeterministicRng& Rng,FString& Error);
    bool ProcessNativeEffectOwnerAction(const FOGResolvedCombatAction& Action,const FOGContentId& AcceptedVersion,
        bool bCompleted,FString& Error);
    bool InitializeNativeEffectClock(FOGNativeEffectInstance& Instance,const FOGNativeEffectDefinition& Definition,
        const FOGNativeAbilityEffectOperation& Operation,const FOGNativeEffectInstance* Inherited,FString& Error);
    bool ProjectNativeEffectClock(FOGNativeEffectInstance& Instance,const FOGNativeEffectDefinition& Definition,
        EOGCombatExecutionMode Mode,int64 WorldFrontier,FString& Error) const;
    bool ValidateNativeEffectClock(const FOGCombatUnitState& Holder,const FOGNativeEffectInstance& Instance,
        const FOGNativeEffectDefinition& Definition,FString& Error) const;
    bool ConvertNativeEffectClocks(EOGCombatExecutionMode Destination,FString& Error);
    bool AdvanceNativeEffectTurnClock(FOGNativeEffectInstance& Instance,const FOGNativeEffectDefinition& Definition,
        bool& bPulse,FString& Error) const;
    bool AdvanceNativeEffectWorldClock(FOGNativeEffectInstance& Instance,const FOGNativeEffectDefinition& Definition,
        int64 Elapsed,int64 WorldFrontier,FString& Error) const;
    bool ConsumeNativeEffectWorldPulse(FOGNativeEffectInstance& Instance,const FOGNativeEffectDefinition& Definition,FString& Error) const;
    void CollectNativeWorldFrozenEffects(const FOGCombatUnitState& Holder,TSet<FOGContentId>& Out) const;
    /** Advance only the shared World frontier, retaining each frozen status's
     * exact remaining lifetime and interval. Other encounter clocks keep running. */
    bool AdvanceNativeWorldEffectFrontier(int64 At,FString& Error);
    int64 GetNextNativeWorldEffectTime() const;
    bool ProcessNativeWorldEffectClock(int64 Target,FString& Error);
    bool ValidateNativeWorldEffectTiming(const FOGNativeEffectDefinition& Definition,FString& Error) const;
    void RemoveNativeEffectsOnDefeat(const FOGEntityId& Target);
    void ClearNativeEncounterEffects();
    void RecordNativeEffect(EOGCombatLogEventType Type,const FOGEntityId& Source,const FOGEntityId& Target,
        const FOGContentId& Skill,const FOGNativeEffectInstance& Instance,const TCHAR* Reason,
        const FOGEntityId* ApplicationAction=nullptr,int32 OperationIndex=INDEX_NONE,int32 RequestedStacks=0,int32 PriorStacks=0,
        const FOGNativeEffectInstance* CompositionSource=nullptr,
        const TSharedPtr<FJsonObject>& DetonationEvidence={});
    bool AbsorbNativeBarriers(const FOGEntityId& Target,FOGLargeNumber& Amount,FOGLargeNumber& Absorbed,FString& Error);
    bool ConsumeNativeVitalityLayers(const FOGEntityId& Target,bool bOverflow,FOGLargeNumber& Amount,
        FOGLargeNumber& Consumed,FString& Error);
    bool AllocateNativeOverhealing(const FOGEntityId& Target,const FOGLargeNumber& Received,const FOGLargeNumber& NormalRestored,
        FOGLargeNumber& OverflowHealing,FOGLargeNumber& BarrierGranted,FString& Error);
    struct FNativeWideRates { int64 Speed=0,DamageDealt=0,DamageTaken=0,Hit=0,Dodge=0,DefensePenetration=0; };
    bool ResolveNativePacketMagnitude(const FOGNativeAbilityPacket& Packet,const FOGCombatStats& Attacker,
        const FOGCombatUnitState* Source,const FOGCombatUnitState& Target,FOGCombatStats& Defender,
        FNativeWideRates& DefenderRates,FOGLargeNumber& Amount,FString& Error,const FOGContentId& Skill=FOGContentId()) const;
    bool ResolveNativeReactionMagnitude(const FOGCombatUnitState& Source,const FOGContentId& Skill,
        EOGNativeReactionMagnitude Kind,FOGLargeNumber& Amount,FString& Error) const;
    bool CollectNativeReactionInputs(const FOGNativeAbilityDefinition& Definition,
        TArray<EOGNativeReactionMagnitude>& Inputs,FString& Error) const;
    bool ValidateNativeReactionInputDefinitions(const FOGCombatUnitState& Source,
        const FOGNativeAbilityDefinition& Definition,FString& Error) const;
    bool ValidateNativeReactionInputs(const FOGCombatUnitState& Source,const FOGNativeAbilityDefinition& Definition,
        FString& Error,bool* AuthorityFailed) const;
    bool ResolveNativeEffectMagnitude(const FOGNativeEffectDefinition& Definition,const FOGResolvedCombatAction& Action,
        FOGLargeNumber& Amount,FString& Error) const;
    FOGCombatStats GetNativeEffectiveStatsWithRates(const FOGEntityId& UnitId,FNativeWideRates& Rates) const;
    FOGCombatStats ProjectNativeStatsWithRates(const FOGCombatUnitState& Unit,
        const TArray<FOGNativeEffectModifier>* ContextualModifiers,FNativeWideRates& Rates) const;
    bool NativeEffectActionDelay(const FOGCombatUnitState& Source,int64 Delay,int64& OutDelay,FString& Error) const;
    bool bRequireNativeExecutors=false;
    bool TryAdvanceNativeAbilityRevision();
    // Transient failure of the detached root; never serialized or published.
    bool bNativeAbilityRevisionFailure=false;
    int64 NativeAbilityRevision=0;
    TMap<FString,FOGNativeAbilityDefinition> NativeAbilities;
    /** Exact installed source paths for direct authored ability admissions. */
    TMap<FString,FString> NativeAbilityAssetPaths;
    TMap<FOGEntityId,TArray<FOGNativeKitAdmissionSnapshot>> NativeKitAdmissionHistory;
    FOGCombatSourceCapabilityResolver SourceCapabilities;
    FOGCombatSkillAuthorityResolver SkillAuthority;
    FOGCombatCanonicalConditionResolver CanonicalConditions;
    FOGCombatCanonicalOperationExecutor CanonicalOperations;
    FOGCombatSpatialConditionResolver SpatialConditions;
    bool ResolveNativePacketDamageType(const FOGCombatUnitState& Source,const FOGNativeAbilityPacket& Packet,
        EOGBaseDamageType& Type,FString& Error) const;
    bool ValidateNativePacketCapabilities(const FOGCombatUnitState& Source,const FOGContentId& Skill,FString& Error) const;
    bool ExecuteNativeEffectOperation(const FOGResolvedCombatAction& Action,
        const FOGNativeAbilityEffectOperation& Operation,int32 Index,const FOGEntityId& Target,
        FOGDeterministicRng& Rng,FString& Error,bool bConditionEvaluated=false);
    bool ExecuteNativeEffectProgram(const FOGResolvedCombatAction& Action,
        const TArray<FOGNativeCompositionNode>& Program,bool BeforePackets,uint8 Scope,
        FOGDeterministicRng& Rng,FString& Error);
    bool ExecuteNativeResourceOperation(const FOGResolvedCombatAction& Action,
        const FOGNativeAbilityEffectOperation& Operation,int32 Index,const FOGEntityId& Target,FString& Error);
    bool ResolveNativeEffectRules(const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Target,
        const FOGNativeEffectDefinition& Incoming,bool& Prevented,FOGEntityId& RuleInstance,FString& Error,int32* RuleIndex=nullptr) const;
    bool ReadNativeRuleBudget(const FOGEntityId& Target,const FOGEntityId& Instance,int32 RuleIndex,
        FOGNativeRuleBudgetState& Budget,FString& Key,bool& Available,FString& Error) const;
    bool ConsumeNativeRuleBudget(const FOGEntityId& Target,const FOGEntityId& Instance,int32 RuleIndex,FString& Error);
    static FString NativeRuleBudgetKey(const FOGNativeRuleBudgetState& Budget);
    TMap<FString,FOGNativeRuleBudgetState> NativeRuleBudgets;
    struct FNativeDamageRuleContext
    {
        FOGResolvedCombatAction Action;
        FOGCombatUnitState Source;
        FOGEntityId TargetId;
        EOGBaseDamageType Type=EOGBaseDamageType::Physical;
        FOGRulePriority Priority;
        bool bAuthoredHpLoss=false;
    };
    TOptional<FNativeDamageRuleContext> NativeDamageRuleContext;
    TArray<FOGEntityId> NativeDamageRecipientPath;
    struct FNativeDamageRedirect
    {
        FOGEntityId RecipientId,RuleInstanceId;
        int32 RuleIndex=INDEX_NONE;
        FOGLargeNumber Basis,Retained,Shared;
    };
    bool ResolveNativeDamageRedirection(const FOGCombatUnitState& Source,const FOGCombatUnitState& Target,
        const FOGContentId& Skill,EOGBaseDamageType Type,const FOGRulePriority& Priority,const FOGLargeNumber& Amount,
        EOGNativeDamageSplitStage Stage,bool bAuthoredHpLoss,FNativeDamageRedirect& Out,FString& Error) const;
    bool ApplyNativeDamageRedirection(const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Source,
        const FOGEntityId& Target,EOGBaseDamageType Type,const FOGRulePriority& Priority,FOGLargeNumber& Amount,
        EOGNativeDamageSplitStage Stage,bool bPeriodic,bool bAuthoredHpLoss,FString& Error);
    bool AssessNativeTacticalDefinition(const FOGResolvedCombatAction& Action,const FOGNativeAbilityDefinition& Definition,
        FOGNativeTacticalAssessment& Out,FString& Error) const;
    bool ApplyNativeDamageWithRules(const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Source,
        const FOGEntityId& Target,const FOGLargeNumber& Amount,EOGBaseDamageType Type,const FOGRulePriority& Priority,
        FString& Error,bool bPeriodic=false,FOGLargeNumber* ExactHpLoss=nullptr,bool bAuthoredHpLoss=false,
        const FOGContentId& IncomingEffect=FOGContentId());
    bool RecordNativeRuleResolution(const FOGResolvedCombatAction& Action,const FOGEntityId& Target,
        const FOGEntityId& RuleInstance,const FOGContentId& IncomingEffect,const FOGLargeNumber& Before,
        const FOGLargeNumber& After,bool Healing,FString& Error,int32 RuleIndex,
        const FOGEntityId& RedirectRecipient=FOGEntityId(),const FOGLargeNumber& Redirected=FOGLargeNumber(),
        EOGNativeDamageSplitStage RedirectStage=EOGNativeDamageSplitStage::Unspecified);
    bool QueryNativeSourceCapabilities(const FOGCombatUnitState& Source,const FOGContentId& Skill,bool& Allowed,FString& Error) const;
    TMap<FString,FOGCombatResourceSpecification> NativeResourceSpecifications;
    TMap<FOGEntityId,int64> NativeOwnerActions;
    // Most recent real completion witness per actually executed Unit/Skill.
    TMap<FOGEntityId,TMap<FOGContentId,int64>> NativeCompletedSkills;
    TMap<int64,FOGContentId> NativeCompletionVersions;
    int64 NativePhaseStartSequence=0;
    TMap<FString,int64> NativeAbilityReadyActions;
    const FOGNativeAbilityDefinition* FindNativeAbility(const FOGCombatUnitState& Source,const FOGContentId& Skill) const;
    /** Shared living-target/allegiance rule; only a proven reserve reaction may target its own source. */
    static bool MatchesNativeAbilityTargetIdentity(const FOGCombatUnitState& Source,const FOGCombatUnitState& Target,
        const FOGNativeAbilityDefinition& Definition);
    bool IsNativeAbilityTarget(const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Source,
        const FOGCombatUnitState& Target,const FOGNativeAbilityDefinition& Definition) const;
    bool ValidateNativeAbility(const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Source,FString& Error,
        bool* AuthorityFailed=nullptr) const;
    bool ExecuteNativeAbility(const FOGResolvedCombatAction& Action, FOGCombatUnitState& Source,
        TArray<FOGCombatTimelineChange>& TimelineChanges, FString& Error);
    bool ExpandNativeAbilityTargets(const FOGResolvedCombatAction& Original,FOGResolvedCombatAction& Expanded,
        bool& Handled,bool& Area,FString& Error) const;
    // Atomic action transaction: the currently committed Battle must never
    // retain partial HP, resource, trigger or log changes from a rejected
    // authored multi-hit or revival action.
    bool ApplyResolvedActionMutating(
        const FOGResolvedCombatAction& Action,
        FString& OutError);

    TMap<FName,FOGNativeCombatExtensionSlot> MechanismStates;
    bool InitializeMechanismStates(FString& Error);
    bool ValidateMechanismStateClosure(FString& Error) const;
    FOGLegacyLuminousCombatState& LegacyLuminousState();
    const FOGLegacyLuminousCombatState& LegacyLuminousState() const;
    bool AssessLuminousTacticalAction(const FOGResolvedCombatAction& Action,FOGNativeTacticalAssessment& Out,FString& Error) const;
    bool IsLuminousBloodStatusEligible(const FOGEntityId& AttackerId,const FOGEntityId& TargetId,
        const FOGContentId& StatusFamily) const;
    bool IsLuminousRevivalEligible(const FOGEntityId& RestoringId,const FOGEntityId& TargetId,bool bAlly) const;
    bool TryActivateLuminousAuthoredField(
        const FOGCombatUnitState& Unit,
        const FOGContentId& ExactFantasmId,
        FString& OutError);

    TMap<FOGEntityId,FOGLargeNumber> LastEffectiveHpDamage;
    void GetApprovedDawnBlessingBps(
        const FOGEntityId& BeneficiaryId,
        int32& OutAttackBonusBps,
        int32& OutSpeedBonusBps,
        int32& OutHealingReceivedBonusBps,
        int32& OutDamageReductionBps) const;

    bool GrantAuthoredDawnOverhealBarrier(
        const FOGEntityId& OwnerId,
        const FOGEntityId& BeneficiaryId,
        const FOGLargeNumber& ExcessHealing,FString& Error);

    bool ExecuteApprovedLuminousAlterAction(
        const FOGResolvedCombatAction& Action,
        FOGCombatUnitState& Source,
        FString& OutError);
    void TryResolveApprovedLuminousAlterRevival(
        const FOGEntityId& UnitId);

    // Normal healing cannot revive defeated units; only installed authorized
    // resurrection handlers enter this narrow restoration scope.
    bool bAuthorizedRevivalHealInProgress = false;
    bool ApplyAuthorizedRevivalHealing(
        const FOGEntityId& SourceId,
        const FOGEntityId& DefeatedTargetId,
        const FOGLargeNumber& Amount,
        const FOGContentId& ResurrectionSkill,
        FString& OutError);

    // Compatibility adapter owns these character-specific algorithms, not shared dispatch.
    friend struct FOGLegacyLuminousCombatMechanism;
    bool ReadLuminousResourceProjection(const FOGEntityId& UnitId,int32& Resource,int32& Charge,int64& OwnerActions) const;
    void ApplyLuminousBeforeSchedule(const FOGResolvedCombatAction& Action,FOGCombatUnitState& Source,int64& Delay);
    void ApplyLuminousAfterOwnerAction(const FOGResolvedCombatAction& Action,FOGCombatUnitState& Source);
    void ObserveLuminousAction(const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Source,const FOGCombatUnitState& Observer);
    bool ApplyLuminousDamageModifiers(const FOGEntityId& Target,FOGLargeNumber& Amount,FOGLargeNumber& Absorbed,FString& Error);
    void ApplyLuminousHealingModifiers(const FOGEntityId& Target,FOGLargeNumber& Amount) const;
    void ApplyLuminousOffensiveModifiers(const FOGEntityId& Source,FOGCombatStats& Stats) const;
    void ResolveLuminousDefeat(const FOGEntityId& Target);
    bool ExpandLuminousFieldTargets(const FOGResolvedCombatAction& Original,
        FOGResolvedCombatAction& Expanded,bool& bOutArea,FString& OutError) const;

    // Dry legal-action check before writing any timeline, battle log or HP.
    bool PrevalidateLuminousActionWithoutSideEffects(
        const FOGResolvedCombatAction& Action,
        const FOGCombatUnitState& Source,
        FString& OutError) const;

    bool ExecuteApprovedLuminousBaseAction(
        const FOGResolvedCombatAction& Action,
        FOGCombatUnitState& Source,
        FString& OutError);
    void TryResolveApprovedLuminousBaseRevival(
        const FOGEntityId& UnitId);
    void TryResolveApprovedLuminousAllyCovenant(
        const FOGEntityId& TargetUnitId);

    bool ShiftNativeActionValue(FOGCombatUnitState& Target, int64 SignedDelta,
        TArray<FOGCombatTimelineChange>& Changes,FString& Error);
    FOGCombatUnitState* FindMutableUnit(const FOGEntityId& UnitId);
    const FOGCombatUnitState* FindUnit(const FOGEntityId& UnitId) const;
    const FOGTurnTeamState* FindTeam(int32 TeamIndex) const;
    const FOGTurnSuccessionLane* FindOriginLane(
        int32 TeamIndex,
        const FOGEntityId& UnitId,
        int32& OutUnitDepth) const;

    bool NormalizeOpeningLanes(FString& OutError);
    FOGCombatUnitState* FindPreferredDirectSuccessor(
        const FOGCombatUnitState& Defeated);
    FOGCombatUnitState* FindFallbackReserve(
        int32 TeamIndex);
    bool HasAuthoredTurnLane(int32 TeamIndex,int32 BattlefieldLane) const;
    bool IsBattlefieldLaneOccupied(
        int32 TeamIndex,
        int32 BattlefieldLane) const;
    bool PromoteIntoLane(
        FOGCombatUnitState& Unit,
        int32 BattlefieldLane,
        const TCHAR* Reason,FString& Error);
    bool ResolvePendingReplacementsMutating(FString& Error);
    bool CompleteTriggeredActionMutating(int64 QueueSequence,FString& Error);

    void QueueTriggerEvent(
        FName EventType,
        const FOGEntityId& SourceUnitId,
        const FOGEntityId& TargetUnitId,
        const FOGContentId& SkillId,
        int64 SourceSequence);

    void FlushTriggerRuntimeQueueToBattleQueue();
    void EvaluateBattleCompletion();
    bool ValidateInitialState(FString& OutError,bool ValidateOccupiedLanes=false) const;

    FOGTurnBattleState State;
    FOGCombatLog Log;
    FOGCombatTriggerRuntime TriggerRuntime;
    FOGIdentityExclusivityContext IdentityContext;
    FOGRankSuppressionResolver RankSuppressionResolver;
    TArray<FOGQueuedTriggeredAction> PendingTriggeredActions;
    TSet<int64> OutstandingTriggeredActionSequences;
    TArray<FOGEntityId> PendingDefeatedUnitIds;
};
