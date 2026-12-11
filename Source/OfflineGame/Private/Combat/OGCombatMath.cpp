#include "Combat/OGCombatMath.h"
#include "Math/OGDeterministicDecimalPower.h"
#include "Math/OGWideDecimalTerm.h"

namespace
{
// The canonical positive-DEF rule is R/(R+D), not a basis-point
// fraction. Preserve the existing nine significant decimal digits without
// a floating-point conversion, overflowing an aligned sum, or imposing a
// new minimum damage factor. Only the existing number type's representable
// exponent range limits the result.
FOGLargeNumber PositiveMitigationRatio(uint64 a,uint64 b,int64 Delta)
{
    constexpr uint64 MinMantissa =
        static_cast<uint64>(FOGLargeNumber::MinNormalizedAbs);

    // At this separation a positive reference dominates the denominator
    // sufficiently for the existing nine-digit rounding to yield exactly 1.
    if (Delta >= 11)
    {
        return FOGLargeNumber::FromInt64(1);
    }

    if (Delta <= -11)
    {
        // Find the decimal place of the ninth significant digit of R/D.
        // R/(R+D) is strictly smaller, by less than 0.1 unit at that
        // place. Use the actual denominator correction when rounding,
        // including midpoint ties, instead of treating R/D as the rule.
        uint64 Scaled = a;
        int32 Scale = 0;
        while (Scaled < b * MinMantissa)
        {
            Scaled *= 10;
            ++Scale;
        }

        // If the result falls near the existing exponent boundary, round
        // once at the smallest representable decimal place.
        const int64 Exponent = FMath::Max<int64>(
            MIN_int32, Delta - Scale);
        const int64 Places = Delta - Exponent;
        if (Places < -1)
        {
            return FOGLargeNumber(); // Existing representation underflow.
        }

        uint64 Numerator = a;
        uint64 Denominator = b;
        int64 CorrectionGap = -Delta;
        if (Places >= 0)
        {
            for (int64 i = 0; i < Places; ++i)
            {
                Numerator *= 10;
            }
        }
        else
        {
            Denominator *= 10;
            --CorrectionGap;
        }

        uint64 Mantissa = Numerator / Denominator;
        const uint64 TwiceRemainder = (Numerator % Denominator) * 2;
        if (TwiceRemainder > Denominator)
        {
            // Compare against the exact midpoint:
            // (2*remainder-denominator)*10^gap >= (2*m+1)*a.
            // Ceiling-divide the right side instead of expanding a
            // potentially enormous exponent on the left side.
            uint64 Needed = (2 * Mantissa + 1) * a;
            for (int64 i = 0; i < CorrectionGap && Needed > 1; ++i)
            {
                Needed = (Needed + 9) / 10;
            }
            if (TwiceRemainder - Denominator >= Needed)
            {
                ++Mantissa;
            }
        }
        return FOGLargeNumber(
            static_cast<int64>(Mantissa), static_cast<int32>(Exponent));
    }

    // Align exactly for exponent gaps through ten. Nine-digit mantissas
    // scaled by at most 10^10, and their sum, fit uint64.
    uint64 Numerator = a;
    uint64 Other = b;
    for (int64 i = 0; i < Delta; ++i)
    {
        Numerator *= 10;
    }
    for (int64 i = 0; i < -Delta; ++i)
    {
        Other *= 10;
    }
    const uint64 Denominator = Numerator + Other;
    uint64 Remainder = Numerator;
    uint64 Mantissa = 0;
    int32 Exponent = 0;
    do
    {
        // Long division: compute ten times the remainder by modular
        // addition, avoiding uint64 overflow for the aligned denominator.
        const uint64 Previous = Remainder;
        Remainder = 0;
        uint64 Digit = 0;
        for (int32 i = 0; i < 10; ++i)
        {
            if (Remainder >= Denominator - Previous)
            {
                Remainder -= Denominator - Previous;
                ++Digit;
            }
            else
            {
                Remainder += Previous;
            }
        }
        Mantissa = Mantissa * 10 + Digit;
        --Exponent;
    }
    while (Mantissa < MinMantissa);

    if (Remainder >= Denominator - Remainder)
    {
        ++Mantissa;
    }
    return FOGLargeNumber(static_cast<int64>(Mantissa), Exponent);
}
}

bool FOGCombatMath::RollBasisPoints(
    int32 ChanceBps,
    FOGDeterministicRng& Rng)
{
    if (ChanceBps <= 0)
    {
        return false;
    }

    if (ChanceBps >= 10000)
    {
        return true;
    }

    return Rng.NextRange(0, 10000) < ChanceBps;
}

FOGCritResolution FOGCombatMath::ResolveCrit(
    const FOGCombatStats& Attacker,
    const FOGCombatStats& Defender,
    FOGDeterministicRng& Rng,
    const OGCombatRateArithmetic::FBonuses& Bonuses)
{
    FOGCritResolution Result;

    // Settled order: opposing Crit Rate Resistance is deducted first.
    // Persisted inputs are int32; the difference and authored conversion
    // are not. Only the probability projection is limited to 100 percent.
    Result.EffectiveCritRateBps =
        FMath::Max<int64>(0, OGCombatRateArithmetic::Compose(Attacker.CritRateBps,Bonuses.CritRateBps,Defender.CritRateResistanceBps));

    Result.CritChanceBps =
        static_cast<int32>(FMath::Min<int64>(Result.EffectiveCritRateBps, 10000));

    Result.OverflowCritRateBps =
        FMath::Max<int64>(0, Result.EffectiveCritRateBps - 10000);

    // Settled conversion: 1 Crit Rate point -> 2 Crit Damage points.
    Result.OverflowCritDamageBonusBps =
        Result.OverflowCritRateBps * 2LL;

    const int64 CritDamageAfterResistance =
        OGCombatRateArithmetic::Compose(Attacker.CritDamageBonusBps,Bonuses.CritDamageBonusBps,Defender.CritDamageResistanceBps) +
        static_cast<int64>(Result.OverflowCritDamageBonusBps);

    // Crit Damage Resistance can erase the bonus, but ordinary baseline
    // critical resolution does not turn a crit into a damage penalty.
    Result.EffectiveCritDamageBonusBps =
        FMath::Max<int64>(0, CritDamageAfterResistance);

    Result.bCritical =
        RollBasisPoints(Result.CritChanceBps, Rng);

    return Result;
}

FOGHitResolution FOGCombatMath::ResolveHit(
    const FOGCombatStats& Attacker,
    const FOGCombatStats& Defender,
    bool bAllowOverflowReplication,
    FOGDeterministicRng& Rng,
    const OGCombatRateArithmetic::FBonuses& Bonuses)
{
    FOGHitResolution Result;

    // The existing authored native effect budget fits the composed rates
    // and their difference in int64, even past the legacy stat projection.
    const int64 Hit=static_cast<int64>(Attacker.HitBps)+Bonuses.HitProjectionDeltaBps;
    const int64 Dodge=static_cast<int64>(Defender.DodgeBps)+Bonuses.DodgeProjectionDeltaBps;
    Result.EffectiveHitBps=FMath::Max<int64>(0,Hit-Dodge);

    if (!bAllowOverflowReplication)
    {
        const int32 Chance =
            static_cast<int32>(FMath::Min<int64>(Result.EffectiveHitBps, 10000));

        Result.GuaranteedHitInstances =
            Chance >= 10000 ? 1 : 0;
        Result.OverflowRemainderBps =
            Chance >= 10000 ? 0 : Chance;
        Result.ResolvedHitInstances =
            RollBasisPoints(Chance, Rng) ? 1 : 0;

        return Result;
    }

    Result.GuaranteedHitInstances = Result.EffectiveHitBps / 10000;

    Result.OverflowRemainderBps =
        static_cast<int32>(Result.EffectiveHitBps % 10000);

    Result.ResolvedHitInstances =
        Result.GuaranteedHitInstances;

    if (RollBasisPoints(
            Result.OverflowRemainderBps,
            Rng))
    {
        ++Result.ResolvedHitInstances;
    }

    return Result;
}

FOGBlockResolution FOGCombatMath::ResolveBlock(
    const FOGCombatStats& Defender,
    bool bCanBeBlocked,
    FOGDeterministicRng& Rng)
{
    FOGBlockResolution Result;

    if (!bCanBeBlocked)
    {
        return Result;
    }

    Result.EffectiveBlockRateBps =
        FMath::Clamp(
            Defender.BlockRateBps,
            0,
            10000);

    Result.BlockReductionBps =
        FMath::Clamp(
            Defender.BlockReductionBps,
            0,
            10000);

    Result.bBlocked =
        RollBasisPoints(
            Result.EffectiveBlockRateBps,
            Rng);

    return Result;
}

FOGLargeNumber FOGCombatMath::ResolveDefenseMultiplier(
    const FOGLargeNumber& DefenseReference,const FOGLargeNumber& DefenderDefense,int32 DefensePenetrationBps,
    const FOGLargeNumber& NegativeDefenseBase,int32 AdditionalDefensePenetrationBps,int64 DefensePenetrationProjectionDeltaBps)
{
    // The caller must supply the skill's positive authored reference; no universal fallback.
    if (DefenseReference.GetSign()<=0) return FOGLargeNumber();
    const int64 Penetration=OGCombatRateArithmetic::Compose(DefensePenetrationBps,AdditionalDefensePenetrationBps)+
        DefensePenetrationProjectionDeltaBps;
    const int64 Remaining=10000LL-Penetration;
    auto Defense=DefenderDefense; Defense.Normalize();
    if (Defense.IsZero() || Remaining==0) return FOGLargeNumber::FromInt64(1);

    // Keep the exact integer basis-point product until its single nine-digit
    // normalization. Do not materialize the effective defense in the bounded
    // persistent exponent type: both a very large and a subnormal defense
    // can still have an ordinary representable ratio to its reference.
    const bool bNegative=(Defense.Significand<0)!=(Remaining<0);
    const uint64 Coefficient=static_cast<uint64>(Defense.Significand<0?-Defense.Significand:Defense.Significand);
    const uint64 Scalar=static_cast<uint64>(Remaining<0?-Remaining:Remaining);
    const auto Effective=OGWideDecimalTerm::MultiplyNormalized(Coefficient,Scalar,
        static_cast<int64>(Defense.Exponent10)-4);
    auto Reference=DefenseReference; Reference.Normalize();
    const auto Ref=OGWideDecimalTerm::Normalize(static_cast<uint64>(Reference.Significand),Reference.Exponent10);
    if (!bNegative) return PositiveMitigationRatio(Ref.Coefficient,Effective.Coefficient,Ref.Exponent-Effective.Exponent);
    const auto Base=NegativeDefenseBase.RoundedProjection();
    if (Base.GetSign()<=0) return FOGLargeNumber();
    const auto Factor=OGDeterministicDecimalPower::Evaluate(
        Effective.Coefficient,Ref.Coefficient,Effective.Exponent-Ref.Exponent,
        static_cast<uint64>(Base.Significand),Base.Exponent10);
    return FOGLargeNumber(Factor.Significand,Factor.Exponent10);
}
namespace
{
int32 ProjectDefenseMultiplierBps(const FOGLargeNumber& Factor)
{
    if (Factor.GetSign()<=0) return 0;
    const int64 Order=static_cast<int64>(Factor.Exponent10)+4;
    if (Order>9) return MAX_int32;
    if (Order<-9) return 0;
    uint64 Coefficient=static_cast<uint64>(Factor.Significand);
    if (Order>=0)
    {
        for (int64 I=0;I<Order;++I) Coefficient*=10;
        return Coefficient>=static_cast<uint64>(MAX_int32)?MAX_int32:static_cast<int32>(Coefficient);
    }
    uint64 Divisor=1;
    for (int64 I=0;I<-Order;++I) Divisor*=10;
    const uint64 Rounded=Coefficient/Divisor+((Coefficient%Divisor)>=Divisor-(Coefficient%Divisor)?1:0);
    return static_cast<int32>(Rounded);
}
}

int32 FOGCombatMath::ResolveDefenseMultiplierBps(
    const FOGLargeNumber& DefenseReference,const FOGLargeNumber& DefenderDefense,int32 DefensePenetrationBps,
    const FOGLargeNumber& NegativeDefenseBase)
{
    return ProjectDefenseMultiplierBps(
        ResolveDefenseMultiplier(DefenseReference,DefenderDefense,DefensePenetrationBps,NegativeDefenseBase));
}

FOGDamageResolution FOGCombatMath::ResolveDamage(
    const FOGDamageRequest& Request,
    const FOGCombatStats& Attacker,
    const FOGCombatStats& Defender,
    FOGDeterministicRng& Rng,
    const OGCombatRateArithmetic::FBonuses& Bonuses)
{
    FOGDamageResolution Result;
    if (!Request.BaseDamage.HasValidExactEncoding())
    { Result.bExactArithmeticValid=false; return Result; }
    FOGDeterministicRng CandidateRng=Rng;
    const auto ScaleDamage=[](const FOGLargeNumber& Value,int64 FactorBps)
    {
        return FactorBps==10000?Value:FOGLargeNumber::ScaleByBasisPoints(Value,FactorBps);
    };

    Result.Hit =
        ResolveHit(
            Attacker,
            Defender,
            Request.bAllowHitOverflowReplication,
            CandidateRng,Bonuses);

    if (Result.Hit.ResolvedHitInstances <= 0 ||
        Request.BaseDamage.GetSign() <= 0)
    {
        Rng=CandidateRng;
        return Result;
    }

    Result.Crit =
        Request.bCanCrit
            ? ResolveCrit(Attacker, Defender, CandidateRng, Bonuses)
            : FOGCritResolution();

    Result.Block =
        ResolveBlock(
            Defender,
            Request.bCanBeBlocked &&
            Request.DamageType != EOGBaseDamageType::TrueDamage,
            CandidateRng);

    FOGLargeNumber Damage =
        Request.BaseDamage;

    if (Request.DamageType == EOGBaseDamageType::Physical)
    {
        Result.DefenseMultiplier=ResolveDefenseMultiplier(
            Request.DefenseReference,Defender.Defense,Attacker.DefensePenetrationBps,Request.NegativeDefenseBase,
            Bonuses.DefensePenetrationBps,Bonuses.DefensePenetrationProjectionDeltaBps);
        Result.DefenseMultiplierBps=ProjectDefenseMultiplierBps(Result.DefenseMultiplier);

        if (!(Result.DefenseMultiplier==FOGLargeNumber::FromInt64(1)))
            Damage=FOGLargeNumber::Multiply(Damage,Result.DefenseMultiplier);

        Damage =
            ScaleDamage(
                Damage,
                Attacker.DamageDealtMultiplierBps+Bonuses.DamageDealtProjectionDeltaBps);

        Damage =
            ScaleDamage(
                Damage,
                Defender.DamageTakenMultiplierBps+Bonuses.DamageTakenProjectionDeltaBps);

        for (const int32 MultiplierBps : Request.AdditionalMultiplierBps)
        {
            Damage =
                ScaleDamage(
                    Damage,
                    MultiplierBps);
        }

        if (Result.Block.bBlocked)
        {
            Damage =
                ScaleDamage(
                    Damage,
                    10000 - Result.Block.BlockReductionBps);
        }
    }
    else
    {
        // True Damage ignores DEF, ordinary Damage Reduction and Block.
        Result.DefenseMultiplierBps = 10000;

        Damage =
            ScaleDamage(
                Damage,
                Attacker.DamageDealtMultiplierBps+Bonuses.DamageDealtProjectionDeltaBps);

        for (const int32 MultiplierBps : Request.AdditionalMultiplierBps)
        {
            Damage =
                ScaleDamage(
                    Damage,
                    MultiplierBps);
        }

        Damage =
            ScaleDamage(
                Damage,
                10000 -
                FMath::Clamp(
                    Defender.TrueDamageResistanceBps,
                    0,
                    10000));
    }

    Result.RankSuppressionMultiplierBps =
        FMath::Clamp(
            Request.RankSuppressionMultiplierBps,
            0,
            10000);

    Damage =
        ScaleDamage(
            Damage,
            Result.RankSuppressionMultiplierBps);

    if (Result.Crit.bCritical)
    {
        Damage =
            ScaleDamage(
                Damage,
                10000LL + Result.Crit.EffectiveCritDamageBonusBps);
    }

    Result.DamagePerHit = Damage;

    // This baseline already resolves one authored amount for all replicated
    // instances. Settle the integer count exactly; projecting its product
    // would lose HP or create it. An out-of-range exact product must
    // refuse this detached action without advancing its entropy.
    Result.bExactArithmeticValid=FOGLargeNumber::TryMultiplyByInt64Exact(Damage,Result.Hit.ResolvedHitInstances,Result.TotalDamage);
    if (Result.bExactArithmeticValid) Rng=CandidateRng;
    return Result;
}
