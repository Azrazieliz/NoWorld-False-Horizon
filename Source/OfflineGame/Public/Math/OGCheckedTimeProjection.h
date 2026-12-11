#pragma once

#include <cstdint>
#include <limits>
#include <numeric>

namespace OGCheckedTimeProjection
{
// (Numerator/Denominator)/Divisor. Reduce both common factors before
// multiplying, so only an unrepresentable result fails.
template<typename T>
inline bool TryDivideRate(T Numerator, T Denominator, T Divisor, T& OutNumerator, T& OutDenominator)
{
    static_assert(std::numeric_limits<T>::is_signed && std::numeric_limits<T>::digits==63,
        "signed 64-bit time representation required");
    if (Numerator<=0 || Denominator<=0 || Divisor<=0) return false;
    const T ExistingFactor=std::gcd(Numerator, Denominator);
    Numerator/=ExistingFactor;
    Denominator/=ExistingFactor;
    const T DivisorFactor=std::gcd(Numerator, Divisor);
    Numerator/=DivisorFactor;
    Divisor/=DivisorFactor;
    if (Denominator>std::numeric_limits<T>::max()/Divisor) return false;
    OutNumerator=Numerator;
    OutDenominator=Denominator*Divisor;
    return true;
}

// Exact unsigned quotient of A*B/D for positive signed-64-bit rates.
// Intermediates are deliberately unsigned; D <= INT64_MAX guarantees
// both remainder doubling and addition fit in uint64. A quotient wider
// than uint64 cannot be brought into int64 by any int64 local epoch.
inline bool TryMulDiv(std::uint64_t A,std::uint64_t B,std::uint64_t D,std::uint64_t& Out)
{
    using U=std::uint64_t;
    constexpr U Max=std::numeric_limits<U>::max();
    if (B==0 || D==0 || B>Max/2 || D>Max/2) return false;
    if (A<=Max/B) { Out=A*B/D; return true; }
    U Q=0,R=0;
    const U BQ=B/D,BR=B%D;
    for (int Bit=63;Bit>=0;--Bit)
    {
        if (Q>Max/2) return false;
        Q*=2; R*=2;
        if (R>=D)
        {
            R-=D;
            if (Q==Max) return false;
            ++Q;
        }
        if ((A>>Bit)&U(1))
        {
            if (BQ>Max-Q) return false;
            Q+=BQ; R+=BR;
            if (R>=D)
            {
                R-=D;
                if (Q==Max) return false;
                ++Q;
            }
        }
    }
    Out=Q; return true;
}

// Preserves the existing signed truncation-toward-zero rule:
// local_epoch + trunc((parent_tick-parent_epoch)*numerator/denominator).
// Epoch subtraction, multiplication and compensating local epoch addition
// may cross signed 64-bit bounds while the exact final result still fits.
// Output is unchanged on invalid rates or a genuinely unrepresentable result.
// This removes false intermediate-overflow failures, not the persisted
// int64 endpoint boundary (which requires a separate save/API migration).
template<typename T>
inline bool TryProject(T ParentTick,T ParentEpoch,T LocalEpoch,T Numerator,T Denominator,T& Out)
{
    static_assert(std::numeric_limits<T>::is_signed && std::numeric_limits<T>::digits==63,
        "signed 64-bit time representation required");
    using U=std::uint64_t;
    constexpr U Max=std::numeric_limits<U>::max();
    constexpr U Bias=U(1)<<63;
    if (Numerator<=0 || Denominator<=0) return false;
    const bool Negative=ParentTick<ParentEpoch;
    const U Delta=Negative?static_cast<U>(ParentEpoch)-static_cast<U>(ParentTick):
        static_cast<U>(ParentTick)-static_cast<U>(ParentEpoch);
    U Scaled=0;
    if (!TryMulDiv(Delta,static_cast<U>(Numerator),static_cast<U>(Denominator),Scaled)) return false;
    U Position=static_cast<U>(LocalEpoch)^Bias;
    if (Negative)
    {
        if (Scaled>Position) return false;
        Position-=Scaled;
    }
    else
    {
        if (Scaled>Max-Position) return false;
        Position+=Scaled;
    }
    Out=Position>=Bias?static_cast<T>(Position-Bias):
        std::numeric_limits<T>::min()+static_cast<T>(Position);
    return true;
}
}
