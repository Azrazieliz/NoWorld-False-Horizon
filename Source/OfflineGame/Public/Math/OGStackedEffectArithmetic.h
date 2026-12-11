#pragma once

#include <cstdint>
#include <limits>

namespace OGStackedEffectArithmetic
{
inline constexpr std::int32_t MaximumInstancesPerTarget=4096;
inline constexpr std::int32_t MaximumStacksPerDefinition=10000;
inline constexpr std::int32_t MaximumAdditiveBpsPerStack=1000000;
// Admitted native effects contribute at most one modifier per stat, 4096
// active instances, 10,000 stacks each, and 1,000,000 additive bps per
// stack. The flat sum uses signed int32 inputs under the same stack budget.
// Under those bounds both split products and their sum with Flat fit int64.
// Keep original division-toward-zero semantics. Wide read-side authority
// remains available to consumers such as the Turn timeline.
constexpr std::int64_t ResolveRateWide(std::int32_t Base,std::int64_t Factor,std::int64_t Flat)
{
    constexpr std::int64_t Bps=10000;
    const auto Scaled=(Factor/Bps)*Base +(Factor%Bps)*Base/Bps + Flat;
    return Scaled<0 ? 0 : Scaled;
}
constexpr std::int32_t ProjectRate(std::int32_t Base,std::int64_t Factor,std::int64_t Flat)
{
    const auto Scaled=ResolveRateWide(Base,Factor,Flat);
    constexpr auto Max=std::numeric_limits<std::int32_t>::max();
    return Scaled>Max ? Max : static_cast<std::int32_t>(Scaled);
}
}
