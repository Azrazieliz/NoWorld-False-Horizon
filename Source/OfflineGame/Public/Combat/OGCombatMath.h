#pragma once

#include "CoreMinimal.h"
#include "Combat/OGCombatTypes.h"
#include "Random/OGDeterministicRng.h"
#include "Math/OGCombatRateArithmetic.h"
#include "OGCombatMath.generated.h"

UENUM(BlueprintType)
enum class EOGBaseDamageType : uint8
{
    Physical,
    TrueDamage
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCritResolution
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly)
    int64 EffectiveCritRateBps = 0;

    UPROPERTY(BlueprintReadOnly)
    int32 CritChanceBps = 0;

    UPROPERTY(BlueprintReadOnly)
    int64 OverflowCritRateBps = 0;

    UPROPERTY(BlueprintReadOnly)
    int64 OverflowCritDamageBonusBps = 0;

    UPROPERTY(BlueprintReadOnly)
    int64 EffectiveCritDamageBonusBps = 0;

    UPROPERTY(BlueprintReadOnly)
    bool bCritical = false;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGHitResolution
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly)
    int64 EffectiveHitBps = 0;

    UPROPERTY(BlueprintReadOnly)
    int64 GuaranteedHitInstances = 0;

    UPROPERTY(BlueprintReadOnly)
    int32 OverflowRemainderBps = 0;

    UPROPERTY(BlueprintReadOnly)
    int64 ResolvedHitInstances = 0;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGBlockResolution
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly)
    int32 EffectiveBlockRateBps = 0;

    UPROPERTY(BlueprintReadOnly)
    int32 BlockReductionBps = 0;

    UPROPERTY(BlueprintReadOnly)
    bool bBlocked = false;
};

/**
 * Input to baseline damage math after a skill has resolved its own scaling.
 *
 * BaseDamage is normally ATK x skill multiplier, but may come from HP, DEF,
 * target stats, missing HP, or another explicit skill rule.
 */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGDamageRequest
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGLargeNumber BaseDamage;

    /**
     * Reference used by progressive DEF mitigation.
     * Normally the attacker's relevant scale stat; caller chooses it explicitly.
     */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGLargeNumber DefenseReference;

    /** Positive authored exponential base for negative effective DEF. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGLargeNumber NegativeDefenseBase = FOGLargeNumber::FromInt64(2);

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    EOGBaseDamageType DamageType = EOGBaseDamageType::Physical;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    bool bCanCrit = true;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    bool bCanBeBlocked = true;

    /**
     * Whether Hit overflow may create replicated hit instances.
     * Set false for a fiction/mechanic-defined indivisible strike.
     */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    bool bAllowHitOverflowReplication = true;

    /**
     * Resolved channel-specific Rank Suppression multiplier supplied by the
     * shared Rank hook. 10,000 = no suppression.
     */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int32 RankSuppressionMultiplierBps = 10000;

    /** Additional authored multiplier categories; 10,000 = x1.0 each. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<int32> AdditionalMultiplierBps;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGDamageResolution
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly)
    FOGHitResolution Hit;

    UPROPERTY(BlueprintReadOnly)
    FOGCritResolution Crit;

    UPROPERTY(BlueprintReadOnly)
    FOGBlockResolution Block;

    /** Bounded presentation projection only; it can round a nonzero factor to zero. */
    UPROPERTY(BlueprintReadOnly)
    int32 DefenseMultiplierBps = 10000;
    /** Full scientific factor. The basis-point field remains a bounded display projection. */
    UPROPERTY(BlueprintReadOnly) FOGLargeNumber DefenseMultiplier=FOGLargeNumber::FromInt64(1);

    UPROPERTY(BlueprintReadOnly)
    int32 RankSuppressionMultiplierBps = 10000;

    UPROPERTY(BlueprintReadOnly)
    FOGLargeNumber DamagePerHit;

    UPROPERTY(BlueprintReadOnly)
    FOGLargeNumber TotalDamage;
    /** False is an arithmetic refusal, not a miss or zero damage. */
    UPROPERTY(BlueprintReadOnly) bool bExactArithmeticValid=true;
};

/**
 * Baseline deterministic combat math.
 *
 * Skill-specific rules may bypass/replace pieces through the Authority/rule
 * layer, but ordinary attacks share this implementation.
 */
class OFFLINEGAME_API FOGCombatMath
{
public:
    static FOGCritResolution ResolveCrit(
        const FOGCombatStats& Attacker,
        const FOGCombatStats& Defender,
        FOGDeterministicRng& Rng,
        const OGCombatRateArithmetic::FBonuses& Bonuses={});

    static FOGHitResolution ResolveHit(
        const FOGCombatStats& Attacker,
        const FOGCombatStats& Defender,
        bool bAllowOverflowReplication,
        FOGDeterministicRng& Rng,
        const OGCombatRateArithmetic::FBonuses& Bonuses={});

    static FOGBlockResolution ResolveBlock(
        const FOGCombatStats& Defender,
        bool bCanBeBlocked,
        FOGDeterministicRng& Rng);

    /**
     * Progressive DEF factor = reference / (reference + effective DEF).
     * DEF penetration is percentage-based and can exceed 100% where allowed.
     * Negative effective DEF uses base^(-effectiveDEF/reference), with an
     * authored override of the generic base 2.
     */
    static int32 ResolveDefenseMultiplierBps(
        const FOGLargeNumber& DefenseReference,
        const FOGLargeNumber& DefenderDefense,
        int32 DefensePenetrationBps,
        const FOGLargeNumber& NegativeDefenseBase = FOGLargeNumber::FromInt64(2));

    static FOGLargeNumber ResolveDefenseMultiplier(
        const FOGLargeNumber& DefenseReference,
        const FOGLargeNumber& DefenderDefense,
        int32 DefensePenetrationBps,
        const FOGLargeNumber& NegativeDefenseBase = FOGLargeNumber::FromInt64(2),
        int32 AdditionalDefensePenetrationBps=0,int64 DefensePenetrationProjectionDeltaBps=0);

    static FOGDamageResolution ResolveDamage(
        const FOGDamageRequest& Request,
        const FOGCombatStats& Attacker,
        const FOGCombatStats& Defender,
        FOGDeterministicRng& Rng,
        const OGCombatRateArithmetic::FBonuses& Bonuses={});

    /** Shared explicit probability primitive used by native effects as well as damage. */
    static bool RollBasisPoints(
        int32 ChanceBps,
        FOGDeterministicRng& Rng);

};
