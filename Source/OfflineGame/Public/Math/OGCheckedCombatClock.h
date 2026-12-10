#pragma once

#include <limits>

namespace OGCheckedCombatClock
{
// Only nonnegative values belong to these persisted combat clock domains.
// A failed addition leaves the caller's output unchanged.
template<typename T>
constexpr bool TryAdd(T Base,T Delta,T& Out)
{
    if (Base<0 || Delta<0 || Delta>std::numeric_limits<T>::max()-Base) return false;
    Out=Base+Delta;
    return true;
}

// Readiness is evaluated for the next own-action index without forming an
// unrepresentable Completed+1 value. Exhaustion of the actual action clock
// is checked separately when admitting an ordinary action.
template<typename T>
constexpr bool IsNextActionReady(T Completed,T ReadyAt)
{
    return Completed>=0 && ReadyAt>=0 && (ReadyAt<=Completed || ReadyAt-Completed<=1);
}
}
