#pragma once
#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Math/OGLargeNumber.h"
#include "Effects/OGEffectDefinition.h"
#include "Combat/OGNativeMechanicalCondition.h"
#include "Combat/OGNativeReactionEvidence.h"
#include "Combat/OGReturnedEffectAuthority.h"
#include "OGNativeEffectTypes.generated.h"

UENUM(BlueprintType)
enum class EOGNativeEffectMechanic : uint8 { StatModifier, Barrier, PeriodicDamage, PeriodicHealing, OverflowHp, OverhealBarrier, RuleModifier, ClockIsolation };
UENUM(BlueprintType)
enum class EOGNativeEffectStacking : uint8 { Refresh, AddAndRefresh, Independent };
UENUM(BlueprintType)
enum class EOGNativeEffectClock : uint8 { SourceActions, TargetActions };
UENUM(BlueprintType)
enum class EOGNativeEffectClockBoundary : uint8 { Unspecified, NextNativeBoundary };
UENUM(BlueprintType)
enum class EOGNativeEffectStat : uint8
{
    Attack, Defense, Speed, CritRate, CritDamage, CritRateResistance, CritDamageResistance,
    Hit, Dodge, BlockRate, BlockReduction, DefensePenetration, DamageDealt, DamageTaken, TrueDamageResistance
};
UENUM(BlueprintType)
enum class EOGNativeEffectOperation : uint8 { Apply, DispelEffect, DispelFamily, CanonicalOperation, ResourceChange, ResourceConversion, ReplaceEffect, PropagateEffect, BeginField, EndField, TransferEffect, StealEffect, DetonateEffect };
UENUM(BlueprintType)
enum class EOGNativeEffectMagnitudeInheritance : uint8 { Unspecified, AuthoredDefinition, SourceSnapshot };
UENUM(BlueprintType)
enum class EOGNativeDetonationPulsePolicy : uint8 { Unspecified, ExplicitCount, RemainingScheduled };
UENUM(BlueprintType)
enum class EOGNativeDetonationCredit : uint8 { Unspecified, OriginalEffectSource, ActingSource };
UENUM(BlueprintType)
enum class EOGNativeEffectLifetimeInheritance : uint8 { Unspecified, AuthoredDefinition, SourceRemainingCapped };
UENUM(BlueprintType)
enum class EOGNativeDispelSelection : uint8 { Any, Beneficial, Harmful };
UENUM(BlueprintType)
enum class EOGNativeRuleResponse : uint8 { PreventEffect, PreventDamage, MultiplyDamage, DamageBecomesHealing, CapDamage, PreserveNominalHp, RedirectDamage };
UENUM(BlueprintType)
enum class EOGNativeRuleDamageScope : uint8 { Physical, TrueDamage, AllExplicit, AuthoredHpLoss };
UENUM(BlueprintType)
enum class EOGNativeRuleBudgetScope : uint8 { Recipient, Source, Instance };
UENUM(BlueprintType)
enum class EOGNativeDamageSplitStage : uint8 { Unspecified, BeforeBarriers, AfterBarriers, NominalHp };

/** An authored conflict claim carried by a real active effect instance. Its
 * priority is the effect's existing Authority/specificity/Rank priority. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeEffectRule
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeRuleResponse Response=EOGNativeRuleResponse::PreventEffect;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeMechanicalCondition Condition;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> IncomingSkills;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> IncomingEffects;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> IncomingEffectFamilies;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bHarmfulEffectsOnly=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeRuleDamageScope DamageScope=EOGNativeRuleDamageScope::Physical;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber DamageMultiplier=FOGLargeNumber::FromInt64(1);
    /** A packet cap is applied before barriers. A survival floor is applied
     * only to remaining nominal HP loss after barriers and temporary HP. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 DamageCapMaxHpBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber NominalHpFloor;
    /** Zero means no limit in that dimension. A shared authored BudgetId
     * survives effect expiry/reapplication until this encounter ends. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId BudgetId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeRuleBudgetScope BudgetScope=EOGNativeRuleBudgetScope::Recipient;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeEffectClock BudgetClock=EOGNativeEffectClock::SourceActions;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 MaximumUsesPerEncounter=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 MaximumUsesPerOwnerAction=0;
    /** Redirect to the effect's actual source participant (the actual
     * controller for a contextual Domain rule). No body/contact is spawned.
     * The recipient uses its ordinary incoming-rule/barrier/HP settlement;
     * damage is not hit/crit/DEF-rolled a second time. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeDamageSplitStage RedirectStage=EOGNativeDamageSplitStage::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 RedirectBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber RedirectAmount;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRedirectRequiresSameTeam=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRedirectRecipientMustAct=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowReserveRedirectRecipient=false;
    /** Here Source is the protected unit and Target is the real recipient. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeMechanicalCondition RedirectRecipientCondition;
    bool Validate(FString& Error) const;
    bool operator==(const FOGNativeEffectRule& Other) const;
};

/** Durable use of an authored rule, independent of temporary effect presence. */
struct OFFLINEGAME_API FOGNativeRuleBudgetState
{
    FOGEntityId SourceId,RecipientId,InstanceId,ClockUnitId;
    FOGContentId EffectId;
    int32 RuleIndex=INDEX_NONE;
    FOGNativeEffectRule Terms;
    int64 Epoch=0;
    int64 EncounterUses=0,EpochUses=0;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeEffectModifier
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeEffectStat Stat=EOGNativeEffectStat::Attack;
    /** Flat points (basis points for percentage stats), then a multiplier relative to the unmodified stat. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Flat=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 AdditiveMultiplierBps=0;
    bool operator==(const FOGNativeEffectModifier& V) const
    { return Stat==V.Stat && Flat==V.Flat && AdditiveMultiplierBps==V.AdditiveMultiplierBps; }
};

/** Executable mechanics shared by every source kit. No implicit elemental or character rules. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeEffectDefinition
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGEffectDefinition Effect;
    /** Explicit family membership for status-synergy queries only; not a stack/cleanse alias. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> SynergyFamilies;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText DisplayName;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeEffectMechanic Mechanic=EOGNativeEffectMechanic::StatModifier;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeEffectStacking Stacking=EOGNativeEffectStacking::Refresh;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeEffectClock Clock=EOGNativeEffectClock::TargetActions;
    /** A source may count only a particular kind of ordinary completed
     * owner action. Empty lists accept any; when supplied both must match
     * the action as it was accepted, not its owner's resulting form. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> OwnerActionSkills;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> OwnerActionVersions;
    /** Zero preserves existing periodic definitions (once per eligible
     * owner action). A larger interval keeps its unspent phase. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 TurnPulseIntervalActions=0;
    /** Explicitly keep an action clock in World instead of elapsed time.
     * No invented conversion or parallel World deadline. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bUseOwnerActionClockInWorld=false;
    /** The cast must independently count its cancellation as an owner
     * action. This switch never manufactures a completed skill. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAdvanceOnCancelledWorldAction=false;
    /** Exact World counterpart for Turns. Zero requires source timing before World admission. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 WorldDurationMilliseconds=0;
    /** Required for periodic World packets; never inferred from turn count or frame rate. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 WorldTickIntervalMilliseconds=0;
    /** Optional original rule for carrying a live clock between modes. The
     * exact ratio is World milliseconds / owner actions. Both zero leaves
     * finite cross-mode conversion unavailable. No global turn duration is
     * inferred. Fractions survive switches; events settle at the explicitly
     * authored next native boundary. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ClockWorldMillisecondsNumerator=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ClockOwnerActionsDenominator=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeEffectClockBoundary ClockConversionBoundary=EOGNativeEffectClockBoundary::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bPerSource=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bBeneficial=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bDispellable=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRemoveOnDefeat=true;
    /** Original effect may explicitly advance while its target occupies a Turn reserve. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAdvanceInTurnReserve=false;
    /** Exact other effect types on this holder whose Turn clock is frozen while this status is present at a boundary. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> FreezeOtherTurnEffectIds;
    /** Exact other effect types on this holder whose World lifetime and periodic
     * clocks pause together while this actual status is present. No inferred
     * Turn-to-World conversion; the two authored freeze scopes are independent. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> FreezeOtherWorldEffectIds;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRefillBarrierOnRefresh=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeEffectModifier> Modifiers;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeEffectRule> Rules;
    /** Captured at application from effective source stats; periodic packets never reroll scaling. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber FlatMagnitude;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 AttackScalingBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 DefenseScalingBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaxHpScalingBps=0;
    /** Optional exact causal receipt input, captured once at the real
     * reaction application. A propagated source snapshot retains its
     * captured amount without requiring a second triggering event. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeReactionMagnitude ReactionMagnitude=EOGNativeReactionMagnitude::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 ReactionScalingBps=0;
    /** Periodic damage is an explicitly authored HP-loss packet, rank-scaled, then barriers. */
    bool Validate(FString& Error) const;
    bool HasClockConversion() const { return ClockWorldMillisecondsNumerator>0 && ClockOwnerActionsDenominator>0; }
    int64 OwnerPulseInterval() const { return TurnPulseIntervalActions>0?TurnPulseIntervalActions:1; }
    bool CountsOwnerAction(const FOGContentId& Skill,const FOGContentId& Version,bool bCompleted) const
    {
        return (bCompleted || bAdvanceOnCancelledWorldAction) &&
            (OwnerActionSkills.IsEmpty() || OwnerActionSkills.Contains(Skill)) &&
            (OwnerActionVersions.IsEmpty() || OwnerActionVersions.Contains(Version));
    }
    bool ReadClockUnits(int64& UnitsPerWorldMillisecond,int64& UnitsPerOwnerAction,FString& Error) const;
    bool operator==(const FOGNativeEffectDefinition& V) const;
    bool MatchesSynergyFamily(const FOGContentId& Family) const;
    void CollectMechanicalEffectReferences(TArray<FOGContentId>& Out) const;
    void CollectFieldReferences(TArray<FOGContentId>& Out) const;
    bool RequiresMechanicalCapabilities() const;
    bool RequiresSpatialWitnesses() const;
    bool HasMergedSourceStacks() const { return !bPerSource && Stacking==EOGNativeEffectStacking::AddAndRefresh; }
};

/** A current canonical Domain rule. The owning action rebuilds this projection;
 * it is not a permanent status or an invented duration on the recipient. */
struct OFFLINEGAME_API FOGNativeContextualRule
{
    FOGEntityId InstanceId;
    FOGEntityId SourceCoreId;
    FOGEntityId SourceUnitId;
    FOGContentId SourcePowerId;
    FOGEntityId SourceFieldInstanceId;
    FOGNativeEffectDefinition Definition;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeAbilityEffectOperation
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeMechanicalCondition Condition;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeEffectOperation Operation=EOGNativeEffectOperation::Apply;
    /** Effect ID, dispel family ID, or installed canonical operation ID. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId Id;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bToSource=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bBeforePackets=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Stacks=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 ApplicationChanceBps=10000;
    /** Harmful authored control application uses its own Rank channel, not debuff penetration. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bUseControlRankChannel=false;
    /** Original authority for ignoring only this application's selected Rank channel. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RankChannelBypassSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumRemovals=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bOnlyOwnSource=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeDispelSelection DispelSelection=EOGNativeDispelSelection::Any;
    /** Optional inclusive authored grade range; -1 is not constrained. Authority stays separate. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumDispelPotencyTier=-1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumDispelPotencyTier=-1;
    /** Empty admits any existing mechanic; otherwise require an explicitly listed executable kind. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<EOGNativeEffectMechanic> AllowedDispelMechanics;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGRulePriority RemovalPriority;
    /** Explicit higher-Authority permission to remove a normally unremovable
     * status. Equal Authority, specificity, Rank or lexical tie cannot grant it. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bOverrideUndispellable=false;
    bool CanRemoveEffect(const FOGNativeEffectDefinition& Definition) const;
    /** Versioned typed native operation. Never supplied by a resolved command. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 CanonicalOperationVersion=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName CanonicalState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 CanonicalMagnitudeBps=0;
    /** Exact equipped slot, never a caller-selected inventory item or random slot. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId CanonicalEquipmentSlot;
    /** A genuinely empty authored slot is an explicit no-consequence outcome only when authored. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowEmptyEquipmentSlot=false;
    /** Typed meter operation; Id is its exact admitted resource. No inferred mana/energy. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ResourceAmount=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId DestinationResourceId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bResourceDestinationIsSource=false;
    /** Exact integer conversion ratio. A nonintegral result rejects the action. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ConversionNumerator=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ConversionDenominator=1;
    /** Explicit discard of generated excess; debit still pays the authored amount. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bDiscardResourceOverflow=false;
    /** Replacement consumes matching instances on the recipient after the new
     * effect actually applies. Propagation reads the caster's matching status
     * and leaves it intact; the caster cannot propagate to itself. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SourceEffectId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeEffectMagnitudeInheritance MagnitudeInheritance=EOGNativeEffectMagnitudeInheritance::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeEffectLifetimeInheritance LifetimeInheritance=EOGNativeEffectLifetimeInheritance::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bCopySourceStacks=false;
    /** Carries an actual remaining vitality layer, bounded by the destination's
     * authored capacity; it cannot turn spent layer balance into fresh healing. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bCopyRemainingLayerBalance=false;
    /** Transfer/steal move the full existing status snapshot but establish a
     * new application and credit to the actual acting source. This credit
     * change must be explicitly authored, never inferred from moving holders. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bReauthorTransferredEffect=false;
    /** One aggregate periodic consequence, not replayed ticks. The author
     * chooses the pulse quantity and which actual source owns its credit. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeDetonationPulsePolicy DetonationPulsePolicy=EOGNativeDetonationPulsePolicy::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 DetonationPulseCount=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeDetonationCredit DetonationCredit=EOGNativeDetonationCredit::Unspecified;
    bool IsMovedApplication() const
    { return Operation==EOGNativeEffectOperation::TransferEffect || Operation==EOGNativeEffectOperation::StealEffect; }
    bool IsComposedApplication() const
    { return Operation==EOGNativeEffectOperation::ReplaceEffect || Operation==EOGNativeEffectOperation::PropagateEffect || IsMovedApplication(); }
    bool IsEffectApplication() const { return Operation==EOGNativeEffectOperation::Apply || IsComposedApplication(); }
    bool Validate(FString& Error) const;
    bool operator==(const FOGNativeAbilityEffectOperation& V) const;
};

/** Net new stacks from one original application; aggregate effect policy remains authored separately. */
USTRUCT()
struct OFFLINEGAME_API FOGNativeEffectStackContribution
{
    GENERATED_BODY()
    UPROPERTY() FOGEntityId SourceUnitId;
    UPROPERTY() FOGContentId SourceSkillId;
    /** Exact accepted native source, independent of the contributor's current form. */
    UPROPERTY() FOGContentId SourceVersionId;
    UPROPERTY() FString SourceAbilityKey;
    UPROPERTY() FOGEntityId ActionId;
    UPROPERTY() int32 OperationIndex=INDEX_NONE;
    UPROPERTY() int32 Stacks=0;
    UPROPERTY() int64 ApplicationSequence=-1;
    UPROPERTY() FOGReturnedEffectAuthority ReturnedBy;
    bool operator==(const FOGNativeEffectStackContribution& Other) const
    {
        return SourceUnitId==Other.SourceUnitId && SourceSkillId==Other.SourceSkillId &&
            SourceVersionId==Other.SourceVersionId && SourceAbilityKey==Other.SourceAbilityKey && ActionId==Other.ActionId &&
            OperationIndex==Other.OperationIndex && Stacks==Other.Stacks && ApplicationSequence==Other.ApplicationSequence &&
            ReturnedBy==Other.ReturnedBy;
    }
};

/** Concrete source-owned state; IDs and clocks survive atomic candidate copies and durable receipts. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeEffectInstance
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId InstanceId;
    UPROPERTY(BlueprintReadOnly) FOGContentId EffectId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId SourceUnitId;
    UPROPERTY(BlueprintReadOnly) FOGContentId SourceSkillId;
    /** The actual admitted ability that last applied this instance. Legacy
     * checkpoints may lack both values; never reconstruct them from today's form. */
    UPROPERTY(BlueprintReadOnly) FOGContentId SourceVersionId;
    UPROPERTY(BlueprintReadOnly) FString SourceAbilityKey;
    /** If present, SourceVersionId and SourceAbilityKey name the original definition, not an ability of SourceUnitId. */
    UPROPERTY() FOGReturnedEffectAuthority ReturnedBy;
    UPROPERTY(BlueprintReadOnly) FOGEntityId CompositionParentInstanceId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId CompositionParentHolderId;
    UPROPERTY(BlueprintReadOnly) FOGContentId CompositionParentEffectId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId ClockUnitId;
    UPROPERTY(BlueprintReadOnly) int32 Stacks=1;
    /** Ordered original ownership for exact merged source scopes. */
    UPROPERTY() TArray<FOGNativeEffectStackContribution> StackContributions;
    /** Pre-ownership checkpoint stacks cannot be attributed from their latest refresh. */
    UPROPERTY() int32 LegacyUnattributedStacks=0;
    UPROPERTY(BlueprintReadOnly) int64 RemainingActions=-1;
    UPROPERTY(BlueprintReadOnly) int64 AppliedAtOwnerAction=0;
    /** For non-converting multi-action intervals only. Legacy once-per-action
     * pulses require no extra phase. Exact conversions retain their own units. */
    UPROPERTY(BlueprintReadOnly) int64 NextOwnerPulseActions=-1;
    UPROPERTY(BlueprintReadOnly) int64 ExpiresAtWorldMilliseconds=-1;
    UPROPERTY(BlueprintReadOnly) int64 NextWorldTickMilliseconds=-1;
    UPROPERTY(BlueprintReadOnly) int64 WorldTickIntervalMilliseconds=0;
    /** Exact source-defined clock units, maintained by the same native
     * frontiers as the displayed projections above. -1 denotes no lifetime
     * or no periodic mechanic. These values never round during conversion. */
    UPROPERTY(BlueprintReadOnly) bool bUsesExactClock=false;
    UPROPERTY(BlueprintReadOnly) int64 ExactClockRemainingUnits=-1;
    UPROPERTY(BlueprintReadOnly) int64 ExactClockNextPulseUnits=-1;
    /** A rationally timed World pulse can become due partway through
     * the final millisecond. Its native boundary is still the next whole
     * millisecond; the used fraction belongs to the successor period. */
    UPROPERTY() int64 ExactClockPulseCarryUnits=0;
    UPROPERTY() int64 ExactClockConversionSequence=-1;
    UPROPERTY(BlueprintReadOnly) FOGLargeNumber MagnitudePerStack;
    /** Exact encounter-local layer balance. OverflowHp represents extra HP,
     * OverhealBarrier represents protection, and Barrier retains its original
     * semantics. Nominal durable HP never includes these temporary balances. */
    UPROPERTY(BlueprintReadOnly) FOGLargeNumber BarrierRemaining;
    bool operator==(const FOGNativeEffectInstance& V) const;
};
