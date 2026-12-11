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

// Cursor identifies the next unused ordinal; write neither output unless the
// ordinal can be allocated together with its representable successor.
template<typename T>
constexpr bool TryReserveSequence(T& Cursor,T& Assigned)
{
    T Next=0;
    if (!TryAdd(Cursor,T(1),Next)) return false;
    Assigned=Cursor;
    Cursor=Next;
    return true;
}

// Shift a nonnegative Turn timestamp without losing a positive delay to
// saturation. Advancement to an earlier time still stops at the current
// clock by the existing authored timeline rule, including MIN_int64 deltas.
template<typename T>
constexpr bool TryShift(T Current,T Scheduled,T Delta,T& Out)
{
    if (Current<0 || Scheduled<0) return false;
    const T From=Scheduled>Current?Scheduled:Current;
    if (Delta>=0) return TryAdd(From,Delta,Out);
    const T Remaining=From-Current;
    Out=Delta<-Remaining?Current:From+Delta;
    return true;
}

// Integral delay scaling, preserving the existing floor and positive-delay
// rule without first multiplying a potentially full-width timestamp.
// Speed and ratio inputs use at most signed 32-bit positive integers.
template<typename T>
constexpr bool TryScaleDelay(T Delay,int Numerator,int Denominator,T& Out)
{
    static_assert(std::numeric_limits<T>::digits>=63,"64-bit delay required");
    static_assert(std::numeric_limits<int>::digits<=31,"32-bit ratios required");
    if (Delay<=0 || Numerator<=0 || Denominator<=0) return false;
    const T Whole=Delay/Denominator;
    const T Remainder=(Delay%Denominator)*static_cast<T>(Numerator)/Denominator;
    if (Whole>(std::numeric_limits<T>::max()-Remainder)/Numerator) return false;
    const T Scaled=Whole*Numerator+Remainder;
    Out=Scaled>0?Scaled:1;
    return true;
}

// An admitted transient effective speed may be wider than int32, even when
// the persisted base speed and UI projection retain their historical width.
// Preserve floor(Delay*Numerator/Denominator) and the existing minimum of 1.
template<typename T>
constexpr bool TryScaleDelayWide(T Delay,int Numerator,T Denominator,T& Out)
{
    if (Delay<=0 || Numerator<=0 || Denominator<=0) return false;
    if (Denominator<=std::numeric_limits<int>::max())
        return TryScaleDelay(Delay,Numerator,static_cast<int>(Denominator),Out);

    // In this branch Numerator<Denominator, so the final result fits Delay.
    // Divide the residual product by binary accumulation; compare before
    // doubling/adding the remainder so no intermediate needs a wider integer.
    const T Residual=Delay%Denominator;
    T Quotient=0,Remainder=0;
    for (int Bit=std::numeric_limits<int>::digits-1;Bit>=0;--Bit)
    {
        Quotient+=Quotient;
        if (Remainder>=Denominator-Remainder)
        { Remainder-=Denominator-Remainder; ++Quotient; }
        else Remainder+=Remainder;
        if (Numerator & (1<<Bit))
        {
            if (Remainder>=Denominator-Residual)
            { Remainder-=Denominator-Residual; ++Quotient; }
            else Remainder+=Residual;
        }
    }
    const T Scaled=(Delay/Denominator)*Numerator+Quotient;
    Out=Scaled>0?Scaled:1;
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
