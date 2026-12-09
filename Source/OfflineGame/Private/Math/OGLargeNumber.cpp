#include "Math/OGLargeNumber.h"

namespace
{
uint64 AbsMagnitude(int64 Value)
{
    return Value < 0
        ? static_cast<uint64>(-(Value + 1)) + 1ull
        : static_cast<uint64>(Value);
}

uint64 Pow10Magnitude(int32 Power)
{
    // 10^19 fits uint64; callers bound Power before entering.
    uint64 Result = 1;
    for (int32 Index = 0; Index < Power; ++Index)
    {
        Result *= 10;
    }
    return Result;
}

uint64 DivideRoundedMagnitude(uint64 Value, uint64 Divisor)
{
    const uint64 Quotient = Value / Divisor;
    const uint64 Remainder = Value % Divisor;
    // Compare against the midpoint without overflowing 2 * Remainder.
    return Quotient + (Remainder >= Divisor - Remainder ? 1ull : 0ull);
}

FOGLargeNumber FromExactMagnitude(uint64 Magnitude, bool bNegative, int64 Exponent)
{
    FOGLargeNumber Result;
    if (Magnitude == 0)
    {
        return Result;
    }

    // Choose the final decimal quantum before rounding. Repeated rounding of
    // discarded digits, or rounding before alignment, changes actual values.
    int64 Shift = 0;
    for (uint64 Probe = Magnitude; Probe > static_cast<uint64>(FOGLargeNumber::MaxSignificand); Probe /= 10)
    {
        ++Shift;
    }
    const int64 UnderflowShift = static_cast<int64>(MIN_int32) - Exponent;
    if (UnderflowShift > Shift)
    {
        Shift = UnderflowShift;
    }
    if (Shift > 19)
    {
        return Result;
    }
    uint64 Divisor = Pow10Magnitude(static_cast<int32>(Shift));
    uint64 Rounded = DivideRoundedMagnitude(Magnitude, Divisor);
    if (Rounded > static_cast<uint64>(FOGLargeNumber::MaxSignificand))
    {
        // A rounding carry crosses a decimal decade. Round the original
        // coefficient again at the actual final quantum, not the rounded one.
        ++Shift;
        Divisor *= 10;
        Rounded = DivideRoundedMagnitude(Magnitude, Divisor);
    }
    if (Rounded == 0)
    {
        return Result;
    }
    Exponent += Shift;
    while (Rounded < static_cast<uint64>(FOGLargeNumber::MinNormalizedAbs) && Exponent > MIN_int32)
    {
        Rounded *= 10;
        --Exponent;
    }
    // The existing serialized representation still has int32 exponent bounds.
    // Preserve its compatibility behavior; this is not an unlimited accumulator.
    if (Exponent > MAX_int32)
    {
        Rounded = static_cast<uint64>(FOGLargeNumber::MaxSignificand);
        Exponent = MAX_int32;
    }
    const int64 Signed = static_cast<int64>(Rounded);
    Result.Significand = bNegative ? -Signed : Signed;
    Result.Exponent10 = static_cast<int32>(Exponent);
    return Result;
}
}

FOGLargeNumber::FOGLargeNumber(int64 InSignificand, int32 InExponent10)
    : Significand(InSignificand)
    , Exponent10(InExponent10)
{
    Normalize();
}

FOGLargeNumber FOGLargeNumber::FromInt64(int64 Value)
{
    return FOGLargeNumber(Value, 0);
}

void FOGLargeNumber::Normalize()
{
    *this = FromExactMagnitude(AbsMagnitude(Significand), Significand < 0, Exponent10);
}

int32 FOGLargeNumber::Compare(const FOGLargeNumber& A, const FOGLargeNumber& B)
{
    const int32 SignA = A.GetSign();
    const int32 SignB = B.GetSign();

    if (SignA != SignB)
    {
        return SignA < SignB ? -1 : 1;
    }

    if (SignA == 0)
    {
        return 0;
    }

    FOGLargeNumber Left = A;
    FOGLargeNumber Right = B;
    Left.Normalize();
    Right.Normalize();

    if (Left.Exponent10 != Right.Exponent10)
    {
        const bool bLeftGreaterMagnitude = Left.Exponent10 > Right.Exponent10;
        if (SignA > 0)
        {
            return bLeftGreaterMagnitude ? 1 : -1;
        }
        return bLeftGreaterMagnitude ? -1 : 1;
    }

    if (Left.Significand == Right.Significand)
    {
        return 0;
    }

    return Left.Significand < Right.Significand ? -1 : 1;
}

FOGLargeNumber FOGLargeNumber::Add(
    const FOGLargeNumber& A,
    const FOGLargeNumber& B)
{
    FOGLargeNumber Left = A;
    FOGLargeNumber Right = B;
    Left.Normalize();
    Right.Normalize();
    if (Left.IsZero())
    {
        return Right;
    }
    if (Right.IsZero())
    {
        return Left;
    }
    if (Left.Exponent10 < Right.Exponent10)
    {
        Swap(Left, Right);
    }

    const int64 Delta = static_cast<int64>(Left.Exponent10) - Right.Exponent10;
    // At a decade boundary, subtraction can expose one finer decimal place.
    // Beyond ten places the smaller operand cannot change even that rounding.
    if (Delta > 10)
    {
        return Left;
    }

    // Align exactly before addition/cancellation. The maximum sum is less than
    // 10^19, so unsigned magnitude arithmetic remains exact in uint64.
    const uint64 LeftMagnitude = AbsMagnitude(Left.Significand) * Pow10Magnitude(static_cast<int32>(Delta));
    const uint64 RightMagnitude = AbsMagnitude(Right.Significand);
    const bool bLeftNegative = Left.Significand < 0;
    const bool bRightNegative = Right.Significand < 0;
    if (bLeftNegative == bRightNegative)
    {
        return FromExactMagnitude(LeftMagnitude + RightMagnitude, bLeftNegative, Right.Exponent10);
    }
    if (LeftMagnitude >= RightMagnitude)
    {
        return FromExactMagnitude(LeftMagnitude - RightMagnitude, bLeftNegative, Right.Exponent10);
    }
    return FromExactMagnitude(RightMagnitude - LeftMagnitude, bRightNegative, Right.Exponent10);
}

FOGLargeNumber FOGLargeNumber::Multiply(
    const FOGLargeNumber& A,
    const FOGLargeNumber& B)
{
    FOGLargeNumber Left = A;
    FOGLargeNumber Right = B;
    Left.Normalize();
    Right.Normalize();

    return FromExactMagnitude(
        AbsMagnitude(Left.Significand) * AbsMagnitude(Right.Significand),
        (Left.Significand < 0) != (Right.Significand < 0),
        static_cast<int64>(Left.Exponent10) + Right.Exponent10);
}

FOGLargeNumber FOGLargeNumber::ScaleByBasisPoints(
    const FOGLargeNumber& Value,
    int64 MultiplierBps)
{
    FOGLargeNumber Normalized = Value;
    Normalized.Normalize();

    // Division by 10,000 is an exact exponent shift. The multiplier can be
    // wider than the persisted stat type after resistance and overflow rules.
    const uint64 Coefficient = AbsMagnitude(Normalized.Significand);
    const uint64 Multiplier = AbsMagnitude(MultiplierBps);
    if (Coefficient == 0 || Multiplier == 0)
    {
        return FOGLargeNumber();
    }
    const bool bNegative = (Normalized.Significand < 0) != (MultiplierBps < 0);
    const int64 Exponent = static_cast<int64>(Normalized.Exponent10) - 4;
    if (Multiplier <= (~uint64(0)) / Coefficient)
    {
        return FromExactMagnitude(Coefficient * Multiplier, bNegative, Exponent);
    }

    // Portable exact product (MSVC and Clang): base-10^9 limbs. A normalized
    // coefficient has at most nine digits and a signed int64 has at most 19,
    // so four limbs suffice and every partial product fits uint64.
    constexpr uint64 LimbBase = 1000000000ull;
    uint64 Limbs[4] = {};
    uint64 Carry = 0;
    int32 Size = 0;
    for (uint64 Remaining = Multiplier; Remaining != 0; Remaining /= LimbBase)
    {
        const uint64 Product = (Remaining % LimbBase) * Coefficient + Carry;
        Limbs[Size++] = Product % LimbBase;
        Carry = Product / LimbBase;
    }
    if (Carry != 0)
    {
        Limbs[Size++] = Carry;
    }
    // Overflow of the uint64 fast path implies at least three limbs. The
    // leading two retain at least ten digits; lower digits cannot affect
    // the existing nine-digit, half-away-from-zero rounding (including at
    // the minimum representable exponent). Shift, do not round, the tail.
    const uint64 Leading = Limbs[Size - 1] * LimbBase + Limbs[Size - 2];
    return FromExactMagnitude(Leading, bNegative, Exponent + 9LL * (Size - 2));
}

FString FOGLargeNumber::ToDebugString() const
{
    return FString::Printf(
        TEXT("%llde%d"),
        Significand,
        Exponent10);
}
