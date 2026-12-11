#pragma once

#include <cstdint>

namespace OGCombatRateArithmetic
{
// Strike-local authored adjustments compose without writing back into the
// existing persisted stat projection. Each operand retains its source width.
struct FBonuses
{
    std::int32_t CritRateBps=0;
    std::int32_t CritDamageBonusBps=0;
    std::int32_t DefensePenetrationBps=0;
    // Exact portion not representable in the legacy int32 stat projection.
    std::int64_t DamageDealtProjectionDeltaBps=0;
    std::int64_t DamageTakenProjectionDeltaBps=0;
    std::int64_t HitProjectionDeltaBps=0;
    std::int64_t DodgeProjectionDeltaBps=0;
    std::int64_t DefensePenetrationProjectionDeltaBps=0;
};
constexpr std::int64_t Compose(std::int32_t Base,std::int32_t Bonus,std::int32_t Resistance=0)
{
    return static_cast<std::int64_t>(Base)+Bonus-Resistance;
}
}
