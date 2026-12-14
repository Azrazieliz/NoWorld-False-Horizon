#include "Math/OGLargeNumber.h"
#include "Misc/LexFromString.h"

namespace
{
uint64 AbsMagnitude(int64 Value)
{
    return Value < 0
        ? static_cast<uint64>(-(Value + 1)) + 1ull
        : static_cast<uint64>(Value);
}

uint64 Pow10Magnitude(int32 Power)
{
    // 10^19 fits uint64; callers bound Power before entering.
    uint64 Result = 1;
    for (int32 Index = 0; Index < Power; ++Index)
    {
        Result *= 10;
    }
    return Result;
}

uint64 DivideRoundedMagnitude(uint64 Value, uint64 Divisor)
{
    const uint64 Quotient = Value / Divisor;
    const uint64 Remainder = Value % Divisor;
    // Compare against the midpoint without overflowing 2 * Remainder.
    return Quotient + (Remainder >= Divisor - Remainder ? 1ull : 0ull);
}

FOGLargeNumber FromExactMagnitude(uint64 Magnitude, bool bNegative, int64 Exponent)
{
    FOGLargeNumber Result;
    if (Magnitude == 0)
    {
        return Result;
    }

    // A wide exact-state exponent may project above the legacy format.
    // Handle it before computing a signed exponent difference.
    if (Exponent>static_cast<int64>(MAX_int32)+9)
    {
        Result.Significand=bNegative?-FOGLargeNumber::MaxSignificand:FOGLargeNumber::MaxSignificand;
        Result.Exponent10=MAX_int32; return Result;
    }
    if (Exponent<static_cast<int64>(MIN_int32)-19) return Result;

    // Choose the final decimal quantum before rounding. Repeated rounding of
    // discarded digits, or rounding before alignment, changes actual values.
    int64 Shift = 0;
    for (uint64 Probe = Magnitude; Probe > static_cast<uint64>(FOGLargeNumber::MaxSignificand); Probe /= 10)
    {
        ++Shift;
    }
    const int64 UnderflowShift = static_cast<int64>(MIN_int32) - Exponent;
    if (UnderflowShift > Shift)
    {
        Shift = UnderflowShift;
    }
    if (Shift > 19)
    {
        return Result;
    }
    uint64 Divisor = Pow10Magnitude(static_cast<int32>(Shift));
    uint64 Rounded = DivideRoundedMagnitude(Magnitude, Divisor);
    if (Rounded > static_cast<uint64>(FOGLargeNumber::MaxSignificand))
    {
        // A rounding carry crosses a decimal decade. Round the original
        // coefficient again at the actual final quantum, not the rounded one.
        ++Shift;
        Divisor *= 10;
        Rounded = DivideRoundedMagnitude(Magnitude, Divisor);
    }
    if (Rounded == 0)
    {
        return Result;
    }
    Exponent += Shift;
    while (Rounded < static_cast<uint64>(FOGLargeNumber::MinNormalizedAbs) && Exponent > MIN_int32)
    {
        Rounded *= 10;
        --Exponent;
    }
    // The existing serialized representation still has int32 exponent bounds.
    // Preserve its compatibility behavior; this is not an unlimited accumulator.
    if (Exponent > MAX_int32)
    {
        Rounded = static_cast<uint64>(FOGLargeNumber::MaxSignificand);
        Exponent = MAX_int32;
    }
    const int64 Signed = static_cast<int64>(Rounded);
    Result.Significand = bNegative ? -Signed : Signed;
    Result.Exponent10 = static_cast<int32>(Exponent);
    return Result;
}
}

FOGLargeNumber::FOGLargeNumber(int64 InSignificand, int32 InExponent10)
    : Significand(InSignificand)
    , Exponent10(InExponent10)
{
    Normalize();
}

FOGLargeNumber FOGLargeNumber::FromInt64(int64 Value)
{
    return FOGLargeNumber(Value, 0);
}

FOGLargeNumber FOGLargeNumber::RoundedProjection() const
{
    return FromExactMagnitude(AbsMagnitude(Significand),Significand<0,Exponent10);
}
void FOGLargeNumber::Normalize()
{
    if (ExactDigits.IsEmpty()) *this=RoundedProjection();
    // Exact state is authoritative. Normalization of a display coefficient
    // must not erase the retained remainder of a canonical amount.
}

int32 FOGLargeNumber::Compare(const FOGLargeNumber& A, const FOGLargeNumber& B)
{
    if (A.HasExactAccumulation() || B.HasExactAccumulation())
    {
        TArray<FOGExactDecimalDigit> Left,Right; A.ReadDigits(Left); B.ReadDigits(Right);
        int32 I=Left.Num()-1,J=Right.Num()-1;
        while (I>=0 || J>=0)
        {
            const int64 P=I<0?Right[J].Power:(J<0?Left[I].Power:FMath::Max(Left[I].Power,Right[J].Power));
            const int32 L=I>=0 && Left[I].Power==P?Left[I--].Coefficient:0;
            const int32 R=J>=0 && Right[J].Power==P?Right[J--].Coefficient:0;
            if (L!=R) return L<R?-1:1;
        }
        return 0;
    }
    const int32 SignA = A.GetSign();
    const int32 SignB = B.GetSign();

    if (SignA != SignB)
    {
        return SignA < SignB ? -1 : 1;
    }

    if (SignA == 0)
    {
        return 0;
    }

    FOGLargeNumber Left=A.RoundedProjection();
    FOGLargeNumber Right=B.RoundedProjection();

    if (Left.Exponent10 != Right.Exponent10)
    {
        const bool bLeftGreaterMagnitude = Left.Exponent10 > Right.Exponent10;
        if (SignA > 0)
        {
            return bLeftGreaterMagnitude ? 1 : -1;
        }
        return bLeftGreaterMagnitude ? -1 : 1;
    }

    if (Left.Significand == Right.Significand)
    {
        return 0;
    }

    return Left.Significand < Right.Significand ? -1 : 1;
}

FOGLargeNumber FOGLargeNumber::Add(
    const FOGLargeNumber& A,
    const FOGLargeNumber& B)
{
    FOGLargeNumber Left=A.RoundedProjection();
    FOGLargeNumber Right=B.RoundedProjection();
    if (Left.IsZero())
    {
        return Right;
    }
    if (Right.IsZero())
    {
        return Left;
    }
    if (Left.Exponent10 < Right.Exponent10)
    {
        Swap(Left, Right);
    }

    const int64 Delta = static_cast<int64>(Left.Exponent10) - Right.Exponent10;
    // At a decade boundary, subtraction can expose one finer decimal place.
    // Beyond ten places the smaller operand cannot change even that rounding.
    if (Delta > 10)
    {
        return Left;
    }

    // Align exactly before addition/cancellation. The maximum sum is less than
    // 10^19, so unsigned magnitude arithmetic remains exact in uint64.
    const uint64 LeftMagnitude = AbsMagnitude(Left.Significand) * Pow10Magnitude(static_cast<int32>(Delta));
    const uint64 RightMagnitude = AbsMagnitude(Right.Significand);
    const bool bLeftNegative = Left.Significand < 0;
    const bool bRightNegative = Right.Significand < 0;
    if (bLeftNegative == bRightNegative)
    {
        return FromExactMagnitude(LeftMagnitude + RightMagnitude, bLeftNegative, Right.Exponent10);
    }
    if (LeftMagnitude >= RightMagnitude)
    {
        return FromExactMagnitude(LeftMagnitude - RightMagnitude, bLeftNegative, Right.Exponent10);
    }
    return FromExactMagnitude(RightMagnitude - LeftMagnitude, bRightNegative, Right.Exponent10);
}

FOGLargeNumber FOGLargeNumber::Multiply(
    const FOGLargeNumber& A,
    const FOGLargeNumber& B)
{
    FOGLargeNumber Left=A.RoundedProjection();
    FOGLargeNumber Right=B.RoundedProjection();

    return FromExactMagnitude(
        AbsMagnitude(Left.Significand) * AbsMagnitude(Right.Significand),
        (Left.Significand < 0) != (Right.Significand < 0),
        static_cast<int64>(Left.Exponent10) + Right.Exponent10);
}

FOGLargeNumber FOGLargeNumber::ScaleByBasisPoints(
    const FOGLargeNumber& Value,
    int64 MultiplierBps)
{
    FOGLargeNumber Normalized=Value.RoundedProjection();

    // Division by 10,000 is an exact exponent shift. The multiplier can be
    // wider than the persisted stat type after resistance and overflow rules.
    const uint64 Coefficient = AbsMagnitude(Normalized.Significand);
    const uint64 Multiplier = AbsMagnitude(MultiplierBps);
    if (Coefficient == 0 || Multiplier == 0)
    {
        return FOGLargeNumber();
    }
    const bool bNegative = (Normalized.Significand < 0) != (MultiplierBps < 0);
    const int64 Exponent = static_cast<int64>(Normalized.Exponent10) - 4;
    if (Multiplier <= (~uint64(0)) / Coefficient)
    {
        return FromExactMagnitude(Coefficient * Multiplier, bNegative, Exponent);
    }

    // Portable exact product (MSVC and Clang): base-10^9 limbs. A normalized
    // coefficient has at most nine digits and a signed int64 has at most 19,
    // so four limbs suffice and every partial product fits uint64.
    constexpr uint64 LimbBase = 1000000000ull;
    uint64 Limbs[4] = {};
    uint64 Carry = 0;
    int32 Size = 0;
    for (uint64 Remaining = Multiplier; Remaining != 0; Remaining /= LimbBase)
    {
        const uint64 Product = (Remaining % LimbBase) * Coefficient + Carry;
        Limbs[Size++] = Product % LimbBase;
        Carry = Product / LimbBase;
    }
    if (Carry != 0)
    {
        Limbs[Size++] = Carry;
    }
    // Overflow of the uint64 fast path implies at least three limbs. The
    // leading two retain at least ten digits; lower digits cannot affect
    // the existing nine-digit, half-away-from-zero rounding (including at
    // the minimum representable exponent). Shift, do not round, the tail.
    const uint64 Leading = Limbs[Size - 1] * LimbBase + Limbs[Size - 2];
    return FromExactMagnitude(Leading, bNegative, Exponent + 9LL * (Size - 2));
}

FString FOGLargeNumber::ToDebugString() const
{
    return FString::Printf(
        TEXT("%llde%d"),
        Significand,
        Exponent10);
}

// Canonical balanced digits use the half-open interval [-base/2,base/2).
// The representation is unique and the sign of the highest nonzero digit
// determines the sign of the whole value. Adding sparse terms therefore
// needs neither arbitrary precision dependencies nor gap-sized allocations.
namespace
{
constexpr int64 ExactBase=1000000000;
constexpr int64 ExactHalf=ExactBase/2;
constexpr int64 MinimumExactPower=static_cast<int64>(MIN_int32)/9-1;
void BalanceDigit(int64& Value,int64& Carry)
{
    Carry=Value/ExactBase; Value%=ExactBase;
    if (Value>=ExactHalf) { Value-=ExactBase; ++Carry; }
    else if (Value<-ExactHalf) { Value+=ExactBase; --Carry; }
}
void AddDigit(TArray<FOGExactDecimalDigit>& Out,int64 Power,int64 Value)
{
    if (!Value) return;
    FOGExactDecimalDigit D; D.Power=Power; D.Coefficient=static_cast<int32>(Value); Out.Add(D);
}
bool ValidDigits(const TArray<FOGExactDecimalDigit>& Digits)
{
    for (int32 I=0;I<Digits.Num();++I)
    {
        const auto& D=Digits[I];
        if (!D.Coefficient || D.Coefficient<-ExactHalf || D.Coefficient>=ExactHalf ||
            D.Power<MinimumExactPower || (I>0 && Digits[I-1].Power>=D.Power)) return false;
        // The established formula representation supplies no decimal place
        // below MIN_int32. Accumulation cannot invent a finer quantum.
        if (D.Power==MinimumExactPower)
        {
            constexpr int32 Remainder=static_cast<int32>(static_cast<int64>(MIN_int32)-9*MinimumExactPower);
            if (D.Coefficient%static_cast<int64>(Pow10Magnitude(Remainder))!=0) return false;
        }
    }
    return true;
}
int32 StandardDigit(const TArray<FOGExactDecimalDigit>& Digits,int64 Power,int32 Sign)
{
    // Standard magnitude digit at Power is the local signed coefficient plus
    // the borrow from the lower exact remainder. That remainder's sign is
    // decided by its highest nonzero balanced digit, even across a huge gap.
    int64 Local=0; int32 LowerSign=0;
    for (int32 I=Digits.Num()-1;I>=0;--I)
    {
        const auto& D=Digits[I];
        if (D.Power>Power) continue;
        if (D.Power==Power) Local=static_cast<int64>(D.Coefficient)*Sign;
        else { LowerSign=D.Coefficient*Sign; break; }
    }
    Local=(Local-(LowerSign<0?1:0))%ExactBase;
    if (Local<0) Local+=ExactBase;
    return static_cast<int32>(Local);
}
FOGLargeNumber ProjectDigits(const TArray<FOGExactDecimalDigit>& Digits)
{
    if (Digits.IsEmpty()) return FOGLargeNumber();
    const int32 Sign=Digits.Last().Coefficient>0?1:-1;
    int64 Power=Digits.Last().Power;
    // Do not multiply a giant sparse power by nine in a fixed width integer.
    if (Power>static_cast<int64>(MAX_int32)/9+3)
        return FOGLargeNumber(Sign*FOGLargeNumber::MaxSignificand,MAX_int32);
    int64 Top=StandardDigit(Digits,Power,Sign);
    if (!Top) { --Power; Top=StandardDigit(Digits,Power,Sign); }
    const int64 Next=StandardDigit(Digits,Power-1,Sign);
    return FromExactMagnitude(static_cast<uint64>(Top*ExactBase+Next),Sign<0,9*(Power-1));
}
}

void FOGLargeNumber::ReadDigits(TArray<FOGExactDecimalDigit>& Out) const
{
    Out.Reset();
    if (!ExactDigits.IsEmpty()) { Out=ExactDigits; return; }
    const auto P=RoundedProjection();
    if (P.Significand==0) return;
    int64 Power=static_cast<int64>(P.Exponent10)/9;
    int32 Remainder=P.Exponent10%9;
    if (Remainder<0) { --Power; Remainder+=9; }
    int64 Value=P.Significand*static_cast<int64>(Pow10Magnitude(Remainder));
    while (Value)
    {
        int64 Carry=0; BalanceDigit(Value,Carry); AddDigit(Out,Power,Value);
        Value=Carry; ++Power;
    }
}

bool FOGLargeNumber::BuildExact(TArray<FOGExactDecimalDigit>&& Digits,FOGLargeNumber& Out)
{
    if (!ValidDigits(Digits)) return false;
    auto Projection=ProjectDigits(Digits);
    if (!Digits.IsEmpty() && Projection.Significand==0) return false;
    TArray<FOGExactDecimalDigit> Recovered; Projection.ReadDigits(Recovered);
    if (Digits!=Recovered) Projection.ExactDigits=MoveTemp(Digits);
    Out=MoveTemp(Projection); return true;
}
bool FOGLargeNumber::HasValidExactEncoding() const
{
    if (ExactDigits.IsEmpty()) return AbsMagnitude(Significand) <= static_cast<uint64>(MaxSignificand);
    if (!ValidDigits(ExactDigits)) return false;
    const auto Projection=ProjectDigits(ExactDigits);
    TArray<FOGExactDecimalDigit> Recovered; Projection.ReadDigits(Recovered);
    return Projection.Significand!=0 && Projection.Significand==Significand &&
        Projection.Exponent10==Exponent10 && Recovered!=ExactDigits;
}
bool FOGLargeNumber::TryFromInt64Exact(int64 Value,FOGLargeNumber& Out)
{
    TArray<FOGExactDecimalDigit> Digits;
    int64 Power=0;
    while (Value)
    {
        int64 Carry=0; BalanceDigit(Value,Carry);
        AddDigit(Digits,Power++,Value); Value=Carry;
    }
    return BuildExact(MoveTemp(Digits),Out);
}
bool FOGLargeNumber::TryToInt64Exact(int64& Out) const
{
    if (!HasValidExactEncoding()) return false;
    TArray<FOGExactDecimalDigit> Digits; ReadDigits(Digits);
    if (Digits.IsEmpty()) { Out=0; return true; }
    if (Digits[0].Power<0 || Digits.Last().Power>2) return false;
    const int32 Sign=Digits.Last().Coefficient>0?1:-1;
    const uint64 Limit=Sign<0?AbsMagnitude(MIN_int64):static_cast<uint64>(MAX_int64);
    uint64 Magnitude=0;
    for (int64 Power=Digits.Last().Power;Power>=0;--Power)
    {
        const uint64 D=static_cast<uint64>(StandardDigit(Digits,Power,Sign));
        if (Magnitude>(Limit-D)/static_cast<uint64>(ExactBase)) return false;
        Magnitude=Magnitude*static_cast<uint64>(ExactBase)+D;
    }
    Out=Sign>0?static_cast<int64>(Magnitude):
        (Magnitude==AbsMagnitude(MIN_int64)?MIN_int64:-static_cast<int64>(Magnitude));
    return true;
}
bool FOGLargeNumber::TryMultiplyByInt64Exact(const FOGLargeNumber& Value,int64 Multiplier,FOGLargeNumber& Out)
{
    if (!Value.HasValidExactEncoding()) return false;
    if (!Multiplier || Value.IsZero()) { Out=FOGLargeNumber(); return true; }
    // Multiply in the signed balanced basis, not by doubling the magnitude
    // and negating afterwards. The negative endpoint -base/2 exists where
    // its positive counterpart would need one more (possibly absent) power.
    const int64 Quotient=Multiplier/ExactBase,Remainder=Multiplier%ExactBase;
    TArray<FOGExactDecimalDigit> Digits,Result;
    Value.ReadDigits(Digits); Result.Reserve(Digits.Num());
    int64 Carry=0,LastPower=0;
    const auto Spill=[&]()
    {
        int64 Local=Carry; BalanceDigit(Local,Carry);
        AddDigit(Result,++LastPower,Local);
    };
    for (const auto& Digit:Digits)
    {
        // Only emit the carry's occupied limbs, never an exponent-sized gap.
        while (Carry && LastPower<Digit.Power-1) Spill();
        LastPower=Digit.Power;
        // |coefficient| <= 5e8; |quotient| <= 9223372036. Carry fits
        // 4.62e18 and |remainder * coefficient + carry| < 5.12e18,
        // including MIN_int64. No unsigned magnitude or sign flip is needed.
        int64 Local=Remainder*Digit.Coefficient+Carry;
        BalanceDigit(Local,Carry);
        Carry+=Quotient*Digit.Coefficient;
        AddDigit(Result,LastPower,Local);
    }
    while (Carry)
    {
        if (LastPower==MAX_int64) return false;
        Spill();
    }
    return BuildExact(MoveTemp(Result),Out);
}

bool FOGLargeNumber::TryRetainedBasisPointShare(const FOGLargeNumber& Value,int32 Bps,FOGLargeNumber& Out)
{
    if (Bps<0 || Bps>10000 || !Value.HasValidExactEncoding()) return false;
    if (!Bps || Value.IsZero()) { Out=FOGLargeNumber(); return true; }
    if (Bps==10000) { Out=Value; return true; }
    TArray<FOGExactDecimalDigit> Digits,Result;
    Value.ReadDigits(Digits); Result.Reserve(Digits.Num());
    // 1/10000 = 100000 * base^-1. Shift each occupied limb before
    // multiplying: a percentage need not fit as a full unscaled product.
    // |coefficient * scale| <= 5e17, |carry| <= 499950000.
    const int64 Scale=static_cast<int64>(Bps)*(ExactBase/10000);
    int64 Carry=0,LastPower=0;
    for (const auto& Digit:Digits)
    {
        const int64 Power=Digit.Power-1;
        if (Carry && LastPower+1<Power)
        {
            AddDigit(Result,LastPower+1,Carry);
            Carry=0;
        }
        int64 Local=Digit.Coefficient*Scale+Carry;
        BalanceDigit(Local,Carry);
        AddDigit(Result,Power,Local);
        LastPower=Power;
    }
    if (Carry) AddDigit(Result,LastPower+1,Carry);
    // A remainder below the minimum retained place is not a zero grant.
    return BuildExact(MoveTemp(Result),Out);
}

bool FOGLargeNumber::TryAccumulateUpTo(const FOGLargeNumber& Current,const FOGLargeNumber& Grant,
    const FOGLargeNumber& Maximum,FOGLargeNumber& Out)
{
    if (!Current.HasValidExactEncoding() || !Grant.HasValidExactEncoding() || !Maximum.HasValidExactEncoding() ||
        Current.GetSign()<0 || Grant.GetSign()<0 || Maximum.GetSign()<0) return false;
    if (Compare(Current,Maximum)>=0 || Compare(Grant,Maximum)>=0) { Out=Maximum; return true; }
    FOGLargeNumber Remaining;
    if (!TrySubtract(Maximum,Current,Remaining)) return false;
    if (Compare(Grant,Remaining)>=0) { Out=Maximum; return true; }
    return TryAccumulate(Current,Grant,Out);
}
bool FOGLargeNumber::TryCompareIntegerScaled(const FOGLargeNumber& A,int64 AScale,
    const FOGLargeNumber& B,int64 BScale,int32& Out)
{
    FOGLargeNumber LeftScale,RightScale;
    if (!TryFromInt64Exact(AScale,LeftScale) || !TryFromInt64Exact(BScale,RightScale)) return false;
    // A mathematically ordered threshold does not need either scaled
    // operand to fit the persistent sparse number representation.
    return TryCompareProductsExact(A,LeftScale,B,RightScale,Out);
}
bool FOGLargeNumber::TryCompareProductsExact(const FOGLargeNumber& A,const FOGLargeNumber& B,
    const FOGLargeNumber& C,const FOGLargeNumber& D,int32& Out)
{
    if (!A.HasValidExactEncoding() || !B.HasValidExactEncoding() ||
        !C.HasValidExactEncoding() || !D.HasValidExactEncoding()) return false;

    // Comparison only: retain balanced digits of A*B-C*D. The common bias
    // maps both inputs' full signed power range into nonnegative exponents.
    // Product powers can exceed 64 bits, so retain the top bit separately;
    // no allocation is proportional to a gap in decimal powers.
    TMap<uint64,int64> LowDigits, HighDigits;
    const auto AddProduct=[&](const FOGLargeNumber& Left,const FOGLargeNumber& Right,int64 Sign)
    {
        TArray<FOGExactDecimalDigit> L,R;
        Left.ReadDigits(L);
        Right.ReadDigits(R);
        for (const auto& X:L) for (const auto& Y:R)
        {
            const uint64 LeftPower=static_cast<uint64>(X.Power)-static_cast<uint64>(MinimumExactPower);
            const uint64 RightPower=static_cast<uint64>(Y.Power)-static_cast<uint64>(MinimumExactPower);
            uint64 LowPower=LeftPower+RightPower;
            bool bHigh=LowPower<LeftPower;
            int64 Coefficient=Sign*static_cast<int64>(X.Coefficient)*Y.Coefficient;
            while (Coefficient)
            {
                auto& Digits=bHigh?HighDigits:LowDigits;
                int64 Value=Digits.FindRef(LowPower)+Coefficient;
                // Two balanced input coefficients multiply to at most
                // 2.5e17. The existing digit and subsequent carry fit int64.
                BalanceDigit(Value,Coefficient);
                if (Value) Digits.Add(LowPower,Value);
                else Digits.Remove(LowPower);
                if (Coefficient && ++LowPower == 0) bHigh=true;
            }
        }
    };
    AddProduct(A,B,1);
    AddProduct(C,D,-1);

    // Every lower balanced digit together is smaller in magnitude than
    // the leading nonzero term, even if the represented product is huge.
    const auto& Leading=HighDigits.IsEmpty()?LowDigits:HighDigits;
    uint64 HighestPower=0;
    int64 HighestCoefficient=0;
    for (const auto& Digit:Leading)
        if (!HighestCoefficient || Digit.Key>HighestPower)
        { HighestPower=Digit.Key; HighestCoefficient=Digit.Value; }
    Out=(HighestCoefficient>0)-(HighestCoefficient<0);
    return true;
}
bool FOGLargeNumber::TryToInt32Exact(int32& Out) const
{
    if (!HasValidExactEncoding()) return false;
    TArray<FOGExactDecimalDigit> Digits; ReadDigits(Digits);
    int64 Candidate=0;
    for (const auto& D:Digits)
    {
        // Canonical balanced digits have no cancellable fractional term.
        // Power >= 2 cannot fit int32 even with all lower digits cancelling.
        if (D.Power<0 || D.Power>1) return false;
        Candidate+=static_cast<int64>(D.Coefficient)*(D.Power==0?1ll:1000000000ll);
    }
    if (Candidate<MIN_int32 || Candidate>MAX_int32) return false;
    Out=static_cast<int32>(Candidate); return true;
}

bool FOGLargeNumber::AccumulateInternal(const FOGLargeNumber& A,const FOGLargeNumber& B,bool bSubtract,FOGLargeNumber& Out)
{
    if (!A.HasValidExactEncoding() || !B.HasValidExactEncoding()) return false;
    TArray<FOGExactDecimalDigit> Left,Right,Result;
    A.ReadDigits(Left); B.ReadDigits(Right);
    int32 I=0,J=0; int64 Carry=0,CarryPower=0;
    while (I<Left.Num() || J<Right.Num() || Carry)
    {
        int64 Power=MAX_int64;
        if (I<Left.Num()) Power=FMath::Min(Power,Left[I].Power);
        if (J<Right.Num()) Power=FMath::Min(Power,Right[J].Power);
        if (Carry) Power=FMath::Min(Power,CarryPower);
        int64 Value=0;
        if (I<Left.Num() && Left[I].Power==Power) Value+=Left[I++].Coefficient;
        if (J<Right.Num() && Right[J].Power==Power)
            Value+=(bSubtract?-1ll:1ll)*Right[J++].Coefficient;
        if (Carry && CarryPower==Power) { Value+=Carry; Carry=0; }
        // A pending carry is always at the immediate next power; there
        // cannot be a different lower input before it.
        int64 NextCarry=0; BalanceDigit(Value,NextCarry);
        if (Carry) return false;
        AddDigit(Result,Power,Value);
        if (NextCarry)
        {
            if (Power==MAX_int64) return false;
            Carry=NextCarry; CarryPower=Power+1;
        }
    }
    return BuildExact(MoveTemp(Result),Out);
}
bool FOGLargeNumber::TryAccumulate(const FOGLargeNumber& A,const FOGLargeNumber& B,FOGLargeNumber& Out)
{ return AccumulateInternal(A,B,false,Out); }
bool FOGLargeNumber::TrySubtract(const FOGLargeNumber& A,const FOGLargeNumber& B,FOGLargeNumber& Out)
{ return AccumulateInternal(A,B,true,Out); }

FString FOGLargeNumber::ToExactString() const
{
    if (ExactDigits.IsEmpty()) return ToDebugString();
    FString Out=TEXT("bd1");
    for (const auto& D:ExactDigits)
        Out+=TEXT(";")+LexToString(D.Power)+TEXT(":")+LexToString(D.Coefficient);
    return Out;
}
bool FOGLargeNumber::TryParseExactString(const FString& Text,FOGLargeNumber& Out)
{
    FOGLargeNumber Candidate;
    if (Text.StartsWith(TEXT("bd1;")))
    {
        TArray<FString> Rows; Text.ParseIntoArray(Rows,TEXT(";"),false);
        if (Rows.Num()<2 || Rows[0]!=TEXT("bd1")) return false;
        TArray<FOGExactDecimalDigit> Digits;
        for (int32 I=1;I<Rows.Num();++I)
        {
            FString P,C; FOGExactDecimalDigit D;
            if (!Rows[I].Split(TEXT(":"),&P,&C) || !LexTryParseString(D.Power,*P) ||
                !LexTryParseString(D.Coefficient,*C) || P!=LexToString(D.Power) ||
                C!=LexToString(D.Coefficient)) return false;
            Digits.Add(D);
        }
        if (!BuildExact(MoveTemp(Digits),Candidate)) return false;
    }
    else
    {
        FString C,P; int64 Coefficient=0; int32 Power=0;
        if (!Text.Split(TEXT("e"),&C,&P) || !LexTryParseString(Coefficient,*C) ||
            !LexTryParseString(Power,*P) || AbsMagnitude(Coefficient)>static_cast<uint64>(MaxSignificand)) return false;
        Candidate=FOGLargeNumber(Coefficient,Power);
    }
    if (Candidate.ToExactString()!=Text) return false;
    Out=MoveTemp(Candidate); return true;
}
