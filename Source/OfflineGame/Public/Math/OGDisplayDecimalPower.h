#pragma once

#include <cstdint>

namespace OGDisplayDecimalPower
{
struct Placement
{
    std::int64_t Order;
    std::int64_t Group;
    std::int64_t ScaledExponent;
};

// Keep signed placement wide through the suffix power. The source exponent
// remains the stored int32 value; a multi-digit significand can raise the
// display order beyond that individual exponent's representable interval.
constexpr Placement Resolve(std::int32_t Digits,std::int32_t Exponent)
{
    const std::int64_t Order=static_cast<std::int64_t>(Exponent)+Digits-1;
    const std::int64_t Group=Order>=3?Order/3:0;
    return {Order,Group,static_cast<std::int64_t>(Exponent)-Group*3};
}
}
