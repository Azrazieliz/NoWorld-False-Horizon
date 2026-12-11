#pragma once
#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Math/OGLargeNumber.h"
#include "Effects/OGEffectDefinition.h"
#include "Combat/OGNativeMechanicalCondition.h"
#include "OGNativeEffectTypes.generated.h"

UENUM(BlueprintType)
enum class EOGNativeEffectMechanic : uint8 { StatModifier, Barrier, PeriodicDamage, PeriodicHealing, OverflowHp, OverhealBarrier, RuleModifier };
UENUM(BlueprintType)
enum class EOGNativeEffectStacking : uint8 { Refresh, AddAndRefresh, Independent };
UENUM(BlueprintType)
enum class EOGNativeEffectClock : uint8 { SourceActions, TargetActions };
UENUM(BlueprintType)
enum class EOGNativeEffectStat : uint8
{
    Attack, Defense, Speed, CritRate, CritDamage, CritRateResistance, CritDamageResistance,
    Hit, Dodge, BlockRate, BlockReduction, DefensePenetration, DamageDealt, DamageTaken, TrueDamageResistance
};
UENUM(BlueprintType)
enum class EOGNativeEffectOperation : uint8 { Apply, DispelEffect, DispelFamily, CanonicalOperation, ResourceChange, ResourceConversion };
UENUM(BlueprintType)
enum class EOGNativeDispelSelection : uint8 { Any, Beneficial, Harmful };
UENUM(BlueprintType)
enum class EOGNativeRuleResponse : uint8 { PreventEffect, PreventDamage, MultiplyDamage, DamageBecomesHealing };
UENUM(BlueprintType)
enum class EOGNativeRuleDamageScope : uint8 { Physical, TrueDamage, AllExplicit, AuthoredHpLoss };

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
    bool Validate(FString& Error) const;
    bool operator==(const FOGNativeEffectRule& Other) const;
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
    /** Exact World counterpart for Turns. Zero requires source timing before World admission. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 WorldDurationMilliseconds=0;
    /** Required for periodic World packets; never inferred from turn count or frame rate. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 WorldTickIntervalMilliseconds=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bPerSource=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bBeneficial=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bDispellable=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRemoveOnDefeat=true;
    /** Original effect may explicitly advance while its target occupies a Turn reserve. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAdvanceInTurnReserve=false;
    /** Exact other effect types on this holder whose Turn clock is frozen while this status is present at a boundary. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> FreezeOtherTurnEffectIds;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRefillBarrierOnRefresh=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeEffectModifier> Modifiers;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeEffectRule> Rules;
    /** Captured at application from effective source stats; periodic packets never reroll scaling. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber FlatMagnitude;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 AttackScalingBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 DefenseScalingBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaxHpScalingBps=0;
    /** Periodic damage is an explicitly authored HP-loss packet, rank-scaled, then barriers. */
    bool Validate(FString& Error) const;
    bool operator==(const FOGNativeEffectDefinition& V) const;
    bool MatchesSynergyFamily(const FOGContentId& Family) const;
    void CollectMechanicalEffectReferences(TArray<FOGContentId>& Out) const;
    bool RequiresMechanicalCapabilities() const;
    bool HasMergedSourceStacks() const { return !bPerSource && Stacking==EOGNativeEffectStacking::AddAndRefresh; }
};

/** A current canonical Domain rule. The owning action rebuilds this projection;
 * it is not a permanent status or an invented duration on the recipient. */
struct OFFLINEGAME_API FOGNativeContextualRule
{
    FOGEntityId InstanceId;
    FOGEntityId SourceCoreId;
    FOGContentId SourcePowerId;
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
    UPROPERTY() FOGEntityId ActionId;
    UPROPERTY() int32 OperationIndex=INDEX_NONE;
    UPROPERTY() int32 Stacks=0;
    UPROPERTY() int64 ApplicationSequence=-1;
    bool operator==(const FOGNativeEffectStackContribution& Other) const
    {
        return SourceUnitId==Other.SourceUnitId && SourceSkillId==Other.SourceSkillId && ActionId==Other.ActionId &&
            OperationIndex==Other.OperationIndex && Stacks==Other.Stacks && ApplicationSequence==Other.ApplicationSequence;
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
    UPROPERTY(BlueprintReadOnly) FOGEntityId ClockUnitId;
    UPROPERTY(BlueprintReadOnly) int32 Stacks=1;
    /** Ordered original ownership for exact merged source scopes. */
    UPROPERTY() TArray<FOGNativeEffectStackContribution> StackContributions;
    /** Pre-ownership checkpoint stacks cannot be attributed from their latest refresh. */
    UPROPERTY() int32 LegacyUnattributedStacks=0;
    UPROPERTY(BlueprintReadOnly) int64 RemainingActions=-1;
    UPROPERTY(BlueprintReadOnly) int64 AppliedAtOwnerAction=0;
    UPROPERTY(BlueprintReadOnly) int64 ExpiresAtWorldMilliseconds=-1;
    UPROPERTY(BlueprintReadOnly) int64 NextWorldTickMilliseconds=-1;
    UPROPERTY(BlueprintReadOnly) int64 WorldTickIntervalMilliseconds=0;
    UPROPERTY(BlueprintReadOnly) FOGLargeNumber MagnitudePerStack;
    /** Exact encounter-local layer balance. OverflowHp represents extra HP,
     * OverhealBarrier represents protection, and Barrier retains its original
     * semantics. Nominal durable HP never includes these temporary balances. */
    UPROPERTY(BlueprintReadOnly) FOGLargeNumber BarrierRemaining;
    bool operator==(const FOGNativeEffectInstance& V) const;
};
