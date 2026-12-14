#pragma once

#include "CoreMinimal.h"
#include "OGLargeNumber.generated.h"

/** A sparse balanced decimal digit (base 10^9). Negative lower digits encode
 * long borrow chains without allocating digits for the intervening exponent gap. */
USTRUCT()
struct OFFLINEGAME_API FOGExactDecimalDigit
{
    GENERATED_BODY()
    UPROPERTY() int64 Power=0;
    UPROPERTY() int32 Coefficient=0;
    bool operator==(const FOGExactDecimalDigit& Other) const
    { return Power==Other.Power && Coefficient==Other.Coefficient; }
};

/**
 * Deterministic scientific-decimal style number for very large combat values.
 *
 * Value = Significand * 10^Exponent10
 *
 * Significand is normalized to at most 9 decimal digits of precision so
 * Significand * common int32 multipliers always fit signed int64.
 */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGLargeNumber
{
    GENERATED_BODY()

    static constexpr int64 MaxSignificand = 999999999;
    static constexpr int64 MinNormalizedAbs = 100000000;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int64 Significand = 0;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int32 Exponent10 = 0;

    FOGLargeNumber() = default;
    FOGLargeNumber(int64 InSignificand, int32 InExponent10);

    /** Existing authored formula projection; not an exact persistent integer conversion. */
    static FOGLargeNumber FromInt64(int64 Value);
    static bool TryFromInt64Exact(int64 Value,FOGLargeNumber& Out);
    bool TryToInt64Exact(int64& Out) const;
    /** Multiply retained persistent value by an integer without passing through formula rounding. */
    static bool TryMultiplyByInt64Exact(const FOGLargeNumber& Value,int64 Multiplier,FOGLargeNumber& Out);
    /** A share of retained state, not a damage/stat formula. No rounding:
     * a nonrepresentable quantum or invalid share leaves Out unchanged. */
    static bool TryRetainedBasisPointShare(const FOGLargeNumber& Value,int32 Bps,FOGLargeNumber& Out);
    /** Exact nonnegative min(Current + Grant, Maximum). A lawful capped
     * result never depends on storage for an unused, uncapped intermediate. */
    static bool TryAccumulateUpTo(const FOGLargeNumber& Current,const FOGLargeNumber& Grant,
        const FOGLargeNumber& Maximum,FOGLargeNumber& Out);
    /** Compare exact integer-scaled values without projecting or storing the
     * scaled products. False leaves Out unchanged. */
    static bool TryCompareIntegerScaled(const FOGLargeNumber& A,int64 AScale,
        const FOGLargeNumber& B,int64 BScale,int32& Out);

    /** Compare A*B with C*D over exact retained digits, without rounding or
     * storing either product. Malformed input leaves Out unchanged. */
    static bool TryCompareProductsExact(const FOGLargeNumber& A,const FOGLargeNumber& B,
        const FOGLargeNumber& C,const FOGLargeNumber& D,int32& Out);

    /** Exact state is retained only when it cannot be expressed by the original
     * scientific projection. This is the same value, not a second HP authority.
     * Assets and formula results retain the existing nine-digit precision. */
    bool IsZero() const { return ExactDigits.IsEmpty() && Significand==0; }
    int32 GetSign() const { return ExactDigits.IsEmpty() ? (Significand>0?1:(Significand<0?-1:0)) : (ExactDigits.Last().Coefficient>0?1:-1); }
    bool HasExactAccumulation() const { return !ExactDigits.IsEmpty(); }
    bool HasValidExactEncoding() const;
    /** Convert the retained value, not its rounded display coefficient.
     * Fractional or unrepresentable values leave Out unchanged. */
    bool TryToInt32Exact(int32& Out) const;
    FString ToExactString() const;
    static bool TryParseExactString(const FString& Text,FOGLargeNumber& Out);
    /** Persistent addition/subtraction without rounding the accumulated state.
     * Fails without changing Out for malformed input or exhausted storage. */
    static bool TryAccumulate(const FOGLargeNumber& A,const FOGLargeNumber& B,FOGLargeNumber& Out);
    static bool TrySubtract(const FOGLargeNumber& A,const FOGLargeNumber& B,FOGLargeNumber& Out);
    /** Explicitly rounded projection for existing authored formula evaluation. */
    FOGLargeNumber RoundedProjection() const;

    void Normalize();

    static int32 Compare(const FOGLargeNumber& A, const FOGLargeNumber& B);
    static FOGLargeNumber Add(const FOGLargeNumber& A, const FOGLargeNumber& B);
    static FOGLargeNumber Multiply(const FOGLargeNumber& A, const FOGLargeNumber& B);

    /** 10,000 basis points = x1.0. Exact signed int64 multiplier, rounded once at result precision. */
    static FOGLargeNumber ScaleByBasisPoints(
        const FOGLargeNumber& Value,
        int64 MultiplierBps);

    FString ToDebugString() const;

    bool operator==(const FOGLargeNumber& Other) const
    {
        return ExactDigits.IsEmpty() && Other.ExactDigits.IsEmpty() ?
            (Significand==Other.Significand && Exponent10==Other.Exponent10) : Compare(*this,Other)==0;
    }

private:
    UPROPERTY() TArray<FOGExactDecimalDigit> ExactDigits;
    static bool AccumulateInternal(const FOGLargeNumber& A,const FOGLargeNumber& B,bool bSubtract,FOGLargeNumber& Out);
    static bool BuildExact(TArray<FOGExactDecimalDigit>&& Digits,FOGLargeNumber& Out);
    void ReadDigits(TArray<FOGExactDecimalDigit>& Out) const;
};
