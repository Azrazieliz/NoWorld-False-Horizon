#pragma once

#include <cstdint>

namespace OGWideDecimalTerm
{
struct Term
{
    std::uint64_t Coefficient;
    std::int64_t Exponent;
};

// Serialized exponents may each be int32 while their difference is not.
constexpr std::int64_t ExponentDifference(std::int32_t Left,std::int32_t Right)
{
    return static_cast<std::int64_t>(Left)-Right;
}

// Intermediate only: project a nonnegative exact integer coefficient to nine
// significant digits, but retain the widened exponent until the final ratio.
// Callers provide an exponent derived from a serialized int32 exponent; no
// persisted value or gameplay range is changed by this intermediate.
constexpr Term Normalize(std::uint64_t Magnitude,std::int64_t Exponent)
{
    if (!Magnitude) return {0,0};
    std::uint64_t Divisor=1;
    for (auto Probe=Magnitude;Probe>999999999ULL;Probe/=10) Divisor*=10;
    auto Rounded=Magnitude/Divisor;
    const auto Remainder=Magnitude%Divisor;
    if (Remainder>=Divisor-Remainder) ++Rounded;
    for (auto D=Divisor;D>1;D/=10) ++Exponent;
    if (Rounded==1000000000ULL)
    {
        Rounded=100000000ULL;
        ++Exponent;
    }
    while (Rounded<100000000ULL)
    {
        Rounded*=10;
        --Exponent;
    }
    return {Rounded,Exponent};
}

// A normalized coefficient has nine digits, while its retained scale can
// occupy all 64 bits. Multiply exact base-1e9 limbs before rounding once.
constexpr Term MultiplyNormalized(std::uint64_t Coefficient,std::uint64_t Scalar,std::int64_t Exponent)
{
    if (!Coefficient || !Scalar) return {0,0};
    constexpr std::uint64_t Base=1000000000ULL;
    std::uint64_t limbs[4]={};
    std::uint64_t Carry=0;
    int Count=0;
    while (Scalar)
    {
        const auto Part=(Scalar%Base)*Coefficient+Carry;
        limbs[Count++]=Part%Base;
        Carry=Part/Base;
        Scalar/=Base;
    }
    if (Carry) limbs[Count++]=Carry;
    if (Count==1) return Normalize(limbs[0],Exponent);
    // Two leading limbs contain at least ten digits; the remaining
    // fraction cannot cross a half-divisor boundary of the top integer.
    return Normalize(limbs[Count-1]*Base+limbs[Count-2],Exponent+9LL*(Count-2));
}
}
