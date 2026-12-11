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
}
