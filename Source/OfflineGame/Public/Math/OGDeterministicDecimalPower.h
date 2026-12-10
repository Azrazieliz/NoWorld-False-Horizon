#pragma once

#include "Math/OGDeterministicPowerOfTwo.h"
#include <initializer_list>
#include <numeric>

namespace OGDeterministicDecimalPower
{
using OGDeterministicPowerOfTwo::Result;

namespace Detail
{
using OGDeterministicPowerOfTwo::Detail::Base;
using OGDeterministicPowerOfTwo::Detail::Decimal36;
using OGDeterministicPowerOfTwo::Detail::MaxExponent;
using OGDeterministicPowerOfTwo::Detail::MaxResult;
using OGDeterministicPowerOfTwo::Detail::Multiply;
using OGDeterministicPowerOfTwo::Detail::One;
using OGDeterministicPowerOfTwo::Detail::OneResult;
using U = std::uint64_t;
using I = std::int64_t;
constexpr I MinExponent = (std::numeric_limits<std::int32_t>::min)();
constexpr U PowersOfTen[] = {
    1, 10, 100, 1000, 10000, 100000, 1000000, 10000000, 100000000, Base
};
constexpr U PowerLimit = 10000000000000000000ULL;

inline Decimal36 Normalize(U Coefficient,I Exponent)
{
    while (Coefficient<100000000ULL)
    {
        Coefficient*=10;
        --Exponent;
    }
    return {{0,0,0,static_cast<std::uint32_t>(Coefficient)},Exponent+8};
}

// Five base-10^9 limbs hold the trial divisor and remainder during the
// decimal long square root of the 72-digit radicand.
struct RootDigits
{
    std::uint32_t Limbs[5]{};

    void MultiplyAdd(U Multiplier,U Carry)
    {
        for (auto& Limb:Limbs)
        {
            const U Value=static_cast<U>(Limb)*Multiplier+Carry;
            Limb=static_cast<std::uint32_t>(Value%Base);
            Carry=Value/Base;
        }
    }
    bool AtLeast(const RootDigits& Other) const
    {
        for (int Index=4;Index>=0;--Index)
            if (Limbs[Index]!=Other.Limbs[Index]) return Limbs[Index]>Other.Limbs[Index];
        return true;
    }
    void Subtract(const RootDigits& Other)
    {
        U Borrow=0;
        for (int Index=0;Index<5;++Index)
        {
            const U Subtrahend=Other.Limbs[Index]+Borrow;
            Borrow=Limbs[Index]<Subtrahend?1:0;
            Limbs[Index]=static_cast<std::uint32_t>(Limbs[Index]+Borrow*Base-Subtrahend);
        }
    }
};

inline Decimal36 SquareRoot(const Decimal36& Value)
{
    const int Odd=Value.Order%2!=0?1:0;
    const int Zeros=35+Odd;
    auto DigitAt=[&](int Position)->U
    {
        const int PositionInCoefficient=Position-Zeros;
        return PositionInCoefficient<0 || PositionInCoefficient>=36?0:
            Value.Digit[PositionInCoefficient/9]/PowersOfTen[PositionInCoefficient%9]%10;
    };
    RootDigits Root;
    RootDigits Remainder;
    for (int Position=71;Position>0;Position-=2)
    {
        Remainder.MultiplyAdd(100,10*DigitAt(Position)+DigitAt(Position-1));
        U Low=0;
        U High=9;
        while (Low<High)
        {
            const U TrialDigit=(Low+High+1)/2;
            RootDigits Trial=Root;
            Trial.MultiplyAdd(20*TrialDigit,TrialDigit*TrialDigit);
            if (Remainder.AtLeast(Trial)) Low=TrialDigit;
            else High=TrialDigit-1;
        }
        RootDigits Trial=Root;
        Trial.MultiplyAdd(20*Low,Low*Low);
        Remainder.Subtract(Trial);
        Root.MultiplyAdd(10,Low);
    }
    return {{Root.Limbs[0],Root.Limbs[1],Root.Limbs[2],Root.Limbs[3]},(Value.Order-Odd)/2};
}

inline bool BeyondProjection(const Decimal36& Value)
{
    return Value.Order>static_cast<I>(MaxExponent)+8 || Value.Order<MinExponent-1;
}

inline Result Project(const Decimal36& Value)
{
    if (Value.Order>static_cast<I>(MaxExponent)+8) return MaxResult;
    if (Value.Order<MinExponent-1) return {0,0};
    I Exponent=Value.Order-8;
    const I UnderflowShift=Exponent<MinExponent?MinExponent-Exponent:0;
    Exponent+=UnderflowShift;
    // At the minimum exponent, round once at its actual quantum.
    const U Digits=static_cast<U>(Value.Digit[3])*Base+Value.Digit[2];
    const U Divisor=Base*PowersOfTen[UnderflowShift];
    U Coefficient=Digits/Divisor;
    if (Digits%Divisor>=Divisor/2) ++Coefficient;
    if (Coefficient==Base)
    {
        Coefficient=100000000;
        ++Exponent;
    }
    if (Exponent>MaxExponent) return MaxResult;
    return Coefficient?Result{static_cast<I>(Coefficient),static_cast<std::int32_t>(Exponent)}:Result{0,0};
}

inline Decimal36 RaiseToInteger(Decimal36 Power,U Integer)
{
    Decimal36 Value=One;
    while (Integer)
    {
        if (BeyondProjection(Power)) return Power;
        if (Integer&1) Value=Multiply(Value,Power);
        if (BeyondProjection(Value)) return Value;
        Integer>>=1;
        if (Integer) Power=Multiply(Power,Power);
    }
    return Value;
}

inline U PerfectRoot(U Value,U Degree)
{
    if (Value==1 || Degree==1) return Value;
    // The value has at most nine digits. A nontrivial root is at least two.
    if (Degree>=30) return 0;
    U Low=2;
    U High=Value;
    while (Low<=High)
    {
        const U Trial=(Low+High)/2;
        U Powered=1;
        for (U Step=0;Step<Degree && Powered<=Value;++Step) Powered*=Trial;
        if (Powered==Value) return Trial;
        if (Powered<Value) Low=Trial+1;
        else High=Trial-1;
    }
    return 0;
}

// A rational exponent can give an exact decimal midpoint even when its
// binary expansion is infinite. Recover its exact decimal root in that
// case so truncating the fraction cannot turn a tie into a round down.
inline bool TryExactRoot(U Magnitude,U Reference,I Delta,U Coefficient,I Exponent,
    Decimal36& Root,U& Integer)
{
    const U Divisor=std::gcd(Magnitude,Reference);
    U Numerator=Magnitude/Divisor;
    U Denominator=Reference/Divisor;
    for (const U Factor:{2ULL,5ULL})
    {
        for (I Step=0;Step<(Delta<0?-Delta:Delta);++Step)
        {
            U& Reduced=Delta<0?Numerator:Denominator;
            U& Expanded=Delta<0?Denominator:Numerator;
            if (Reduced%Factor==0) Reduced/=Factor;
            else
            {
                if (Expanded>=PowerLimit/Factor) return false;
                Expanded*=Factor;
            }
        }
    }
    if (Denominator<=1 || Denominator>static_cast<U>(MaxExponent)+32) return false;
    I Twos=Exponent;
    I Fives=Exponent;
    for (;Coefficient%2==0;Coefficient/=2) ++Twos;
    for (;Coefficient%5==0;Coefficient/=5) ++Fives;
    const I Degree=static_cast<I>(Denominator);
    if (Twos%Degree!=0 || Fives%Degree!=0) return false;
    U RootCoefficient=PerfectRoot(Coefficient,Denominator);
    if (!RootCoefficient) return false;
    Twos/=Degree;
    Fives/=Degree;
    const I RootExponent=Twos<Fives?Twos:Fives;
    for (I Step=RootExponent;Step<Twos;++Step) RootCoefficient*=2;
    for (I Step=RootExponent;Step<Fives;++Step) RootCoefficient*=5;
    Root=Normalize(RootCoefficient,RootExponent);
    Integer=Numerator;
    return true;
}
}

// Compute (Coefficient * 10^Exponent) ^ (Magnitude/Reference * 10^Delta)
// for positive normalized scientific inputs. Deterministic 36-digit working
// arithmetic serves the existing nine-digit formula projection.
inline Result Evaluate(std::uint64_t Magnitude,std::uint64_t Reference,std::int64_t Delta,
    std::uint64_t Coefficient,std::int64_t Exponent)
{
    using namespace Detail;
    if (!Coefficient || Coefficient>=Base || !Reference || Reference>=Base || Magnitude>=Base)
        return {0,0};
    if (!Magnitude || Delta<=-36) return OneResult;
    const Decimal36 Authored=Normalize(Coefficient,Exponent);
    if (Authored.Order==0)
    {
        if (Authored.Digit[3]==100000000) return OneResult;
        if (Authored.Digit[3]==200000000) return OGDeterministicPowerOfTwo::Evaluate(Magnitude,Reference,Delta);
    }
    const Result OutOfRange=Authored.Order<0?Result{0,0}:MaxResult;
    // At the closest representable bases on either side of one, an
    // exponent of 10^19 already exceeds the legacy decimal exponent range.
    if (Delta>=28) return OutOfRange;

    U Ratio[8]{};
    const int Shift=static_cast<int>(Delta)+27;
    if (Shift<0) Ratio[0]=Magnitude/PowersOfTen[-Shift];
    else
    {
        const U Shifted=Magnitude*PowersOfTen[Shift%9];
        Ratio[Shift/9]=Shifted%Base;
        Ratio[Shift/9+1]=Shifted/Base;
    }
    U Remainder=0;
    for (int Index=7;Index>=0;--Index)
    {
        const U Limb=Remainder*Base+Ratio[Index];
        Ratio[Index]=Limb/Reference;
        Remainder=Limb%Reference;
    }
    if (Ratio[7] || Ratio[6] || Ratio[5]>=10) return OutOfRange;
    U Integer=(Ratio[5]*Base+Ratio[4])*Base+Ratio[3];
    if (!(Ratio[0] || Ratio[1] || Ratio[2])) return Project(RaiseToInteger(Authored,Integer));

    Decimal36 Root;
    if (TryExactRoot(Magnitude,Reference,Delta,Coefficient,Exponent,Root,Integer))
        return Project(RaiseToInteger(Root,Integer));

    Decimal36 Value=RaiseToInteger(Authored,Integer);
    if (BeyondProjection(Value)) return Project(Value);
    Root=Authored;
    for (int Bit=0;Bit<90 && (Ratio[0] || Ratio[1] || Ratio[2]);++Bit)
    {
        Root=SquareRoot(Root);
        U Carry=0;
        for (int Index=0;Index<3;++Index)
        {
            const U Twice=Ratio[Index]*2+Carry;
            Ratio[Index]=Twice%Base;
            Carry=Twice/Base;
        }
        if (Carry) Value=Multiply(Value,Root);
        if (BeyondProjection(Value)) return Project(Value);
    }
    return Project(Value);
}
}
