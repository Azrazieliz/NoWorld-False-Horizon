#include "Combat/OGCombatMath.h"
#include <cmath>

namespace
{
// The canonical positive-DEF rule is R/(R+D), not a basis-point
// fraction. Preserve the existing nine significant decimal digits without
// a floating-point conversion, overflowing an aligned sum, or imposing a
// new minimum damage factor. Only the existing number type's representable
// exponent range limits the result.
FOGLargeNumber PositiveMitigationRatio(
    const FOGLargeNumber& Reference,
    const FOGLargeNumber& EffectiveDefense)
{
    FOGLargeNumber A = Reference;
    FOGLargeNumber B = EffectiveDefense;
    A.Normalize();
    B.Normalize();
    const uint64 a = static_cast<uint64>(A.Significand);
    const uint64 b = static_cast<uint64>(B.Significand);
    constexpr uint64 MinMantissa =
        static_cast<uint64>(FOGLargeNumber::MinNormalizedAbs);
    const int64 Delta = static_cast<int64>(A.Exponent10) - B.Exponent10;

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
    FOGDeterministicRng& Rng)
{
    FOGCritResolution Result;

    // Settled order: opposing Crit Rate Resistance is deducted first.
    // Persisted inputs are int32; the difference and authored conversion
    // are not. Only the probability projection is limited to 100 percent.
    Result.EffectiveCritRateBps =
        FMath::Max<int64>(0, static_cast<int64>(Attacker.CritRateBps)-Defender.CritRateResistanceBps);

    Result.CritChanceBps =
        static_cast<int32>(FMath::Min<int64>(Result.EffectiveCritRateBps, 10000));

    Result.OverflowCritRateBps =
        FMath::Max<int64>(0, Result.EffectiveCritRateBps - 10000);

    // Settled conversion: 1 Crit Rate point -> 2 Crit Damage points.
    Result.OverflowCritDamageBonusBps =
        Result.OverflowCritRateBps * 2LL;

    const int64 CritDamageAfterResistance =
        static_cast<int64>(Attacker.CritDamageBonusBps) -
        static_cast<int64>(Defender.CritDamageResistanceBps) +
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
    FOGDeterministicRng& Rng)
{
    FOGHitResolution Result;

    Result.EffectiveHitBps =
        FMath::Max<int64>(0,static_cast<int64>(Attacker.HitBps)-Defender.DodgeBps);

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

    // The full difference of two int32 inputs can produce at most 429497
    // resolved instances. The existing hit-count and replay fields fit it.
    Result.GuaranteedHitInstances =
        static_cast<int32>(Result.EffectiveHitBps / 10000);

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
    const FOGLargeNumber& DefenseReference,const FOGLargeNumber& DefenderDefense,int32 DefensePenetrationBps)
{
    // The caller must supply the skill's positive authored reference; no universal fallback.
    if (DefenseReference.GetSign()<=0) return FOGLargeNumber();
    const int64 Remaining=10000LL-static_cast<int64>(DefensePenetrationBps);
    const auto Effective=FOGLargeNumber::Multiply(DefenderDefense,FOGLargeNumber(Remaining,-4));
    if (Effective.GetSign()==0) return FOGLargeNumber::FromInt64(1);
    if (Effective.GetSign()>0) return PositiveMitigationRatio(DefenseReference,Effective);

    auto Magnitude=Effective; Magnitude.Significand=-Magnitude.Significand; Magnitude.Normalize();
    auto Reference=DefenseReference; Reference.Normalize();
    const double LogRatio=std::log10(static_cast<double>(Magnitude.Significand)/Reference.Significand)+
        (static_cast<int64>(Magnitude.Exponent10)-Reference.Exponent10);
    constexpr double Log10Two=0.30102999566398119521;
    const double MaximumLog10=static_cast<double>(MAX_int32)+std::log10(static_cast<double>(FOGLargeNumber::MaxSignificand));
    if (LogRatio>=std::log10(MaximumLog10/Log10Two))
        return FOGLargeNumber(FOGLargeNumber::MaxSignificand,MAX_int32);
    const double LogFactor=std::pow(10.0,LogRatio)*Log10Two;
    const double DecimalOrder=std::floor(LogFactor);
    const int64 Mantissa=static_cast<int64>(std::llround(std::pow(10.0,LogFactor-DecimalOrder+8.0)));
    return FOGLargeNumber(Mantissa,static_cast<int32>(DecimalOrder-8.0));
}
int32 FOGCombatMath::ResolveDefenseMultiplierBps(
    const FOGLargeNumber& DefenseReference,const FOGLargeNumber& DefenderDefense,int32 DefensePenetrationBps)
{
    auto Factor=ResolveDefenseMultiplier(DefenseReference,DefenderDefense,DefensePenetrationBps);
    if (Factor.GetSign()<=0) return 0;
    const int64 Order=static_cast<int64>(Factor.Exponent10)+4;
    if (Order>9) return MAX_int32;
    if (Order < -18) return 0;
    const double Value=static_cast<double>(Factor.Significand)*std::pow(10.0,static_cast<double>(Order));
    return Value>=MAX_int32?MAX_int32:static_cast<int32>(std::llround(Value));
}

FOGDamageResolution FOGCombatMath::ResolveDamage(
    const FOGDamageRequest& Request,
    const FOGCombatStats& Attacker,
    const FOGCombatStats& Defender,
    FOGDeterministicRng& Rng)
{
    FOGDamageResolution Result;

    Result.Hit =
        ResolveHit(
            Attacker,
            Defender,
            Request.bAllowHitOverflowReplication,
            Rng);

    if (Result.Hit.ResolvedHitInstances <= 0 ||
        Request.BaseDamage.GetSign() <= 0)
    {
        return Result;
    }

    Result.Crit =
        Request.bCanCrit
            ? ResolveCrit(Attacker, Defender, Rng)
            : FOGCritResolution();

    Result.Block =
        ResolveBlock(
            Defender,
            Request.bCanBeBlocked &&
            Request.DamageType != EOGBaseDamageType::TrueDamage,
            Rng);

    FOGLargeNumber Damage =
        Request.BaseDamage;

    if (Request.DamageType == EOGBaseDamageType::Physical)
    {
        Result.DefenseMultiplier=ResolveDefenseMultiplier(Request.DefenseReference,Defender.Defense,Attacker.DefensePenetrationBps);
        Result.DefenseMultiplierBps =
            ResolveDefenseMultiplierBps(
                Request.DefenseReference,
                Defender.Defense,
                Attacker.DefensePenetrationBps);

        Damage=FOGLargeNumber::Multiply(Damage,Result.DefenseMultiplier);

        Damage =
            FOGLargeNumber::ScaleByBasisPoints(
                Damage,
                Attacker.DamageDealtMultiplierBps);

        Damage =
            FOGLargeNumber::ScaleByBasisPoints(
                Damage,
                Defender.DamageTakenMultiplierBps);

        for (const int32 MultiplierBps : Request.AdditionalMultiplierBps)
        {
            Damage =
                FOGLargeNumber::ScaleByBasisPoints(
                    Damage,
                    MultiplierBps);
        }

        if (Result.Block.bBlocked)
        {
            Damage =
                FOGLargeNumber::ScaleByBasisPoints(
                    Damage,
                    10000 - Result.Block.BlockReductionBps);
        }
    }
    else
    {
        // True Damage ignores DEF, ordinary Damage Reduction and Block.
        Result.DefenseMultiplierBps = 10000;

        Damage =
            FOGLargeNumber::ScaleByBasisPoints(
                Damage,
                Attacker.DamageDealtMultiplierBps);

        for (const int32 MultiplierBps : Request.AdditionalMultiplierBps)
        {
            Damage =
                FOGLargeNumber::ScaleByBasisPoints(
                    Damage,
                    MultiplierBps);
        }

        Damage =
            FOGLargeNumber::ScaleByBasisPoints(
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
        FOGLargeNumber::ScaleByBasisPoints(
            Damage,
            Result.RankSuppressionMultiplierBps);

    if (Result.Crit.bCritical)
    {
        Damage =
            FOGLargeNumber::ScaleByBasisPoints(
                Damage,
                10000LL + Result.Crit.EffectiveCritDamageBonusBps);
    }

    Result.DamagePerHit = Damage;

    // This baseline resolves one damage amount for all replicated instances.
    // Multiply by the exact instance count once instead of repeatedly rounding
    // an accumulating sum. No per-hit trigger or RNG draw is removed here.
    Result.TotalDamage = FOGLargeNumber::Multiply(
        Damage, FOGLargeNumber::FromInt64(Result.Hit.ResolvedHitInstances));
    return Result;
}
