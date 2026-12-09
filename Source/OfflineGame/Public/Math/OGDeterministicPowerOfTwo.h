#pragma once

#include <cstdint>
#include <limits>

// Portable deterministic decimal implementation of 2^(m/r * 10^delta).
// Inputs are the positive coefficients of the existing nine-digit scientific
// number. The result retains its exact serialized coefficient/exponent shape.
// The working precision is 36 significant decimal digits; the exact ratio is
// truncated to 27 fractional decimal digits, then expanded in 90 binary bits.
// This is an integer-only evaluation of the existing negative-DEF rule, not
// an alternative balance formula or a new maximum gameplay value.
namespace OGDeterministicPowerOfTwo
{
struct Result
{
    std::int64_t Significand;
    std::int32_t Exponent10;
};
namespace Detail
{
constexpr std::uint64_t Base = 1000000000ULL;
constexpr std::int32_t MaxExponent = (std::numeric_limits<std::int32_t>::max)();
struct Decimal36
{
    std::uint32_t Digit[4]; // Little-endian base 10^9, 36-digit normalized coefficient.
    std::int64_t Order; // Base-10 order of magnitude; not the serialized exponent.
};
constexpr Decimal36 One{{0,0,0,100000000},0};
constexpr Decimal36 Two{{0,0,0,200000000},0};
constexpr Result MaxResult{999999999,MaxExponent};
constexpr Result OneResult{100000000,-8};

inline Decimal36 Multiply(const Decimal36& A,const Decimal36& B)
{
    std::uint64_t Product[8]{};
    for (int I=0;I<4;++I)
    {
        std::uint64_t Carry=0;
        for (int J=0;J<4;++J)
        {
            const std::uint64_t Value=static_cast<std::uint64_t>(A.Digit[I])*B.Digit[J]+Product[I+J]+Carry;
            Product[I+J]=Value%Base; Carry=Value/Base;
        }
        Product[I+4]=Carry;
    }
    Decimal36 Out{}; Out.Order=A.Order+B.Order;
    if (Product[7]>=100000000ULL)
    {
        ++Out.Order;
        for (int I=0;I<4;++I) Out.Digit[I]=static_cast<std::uint32_t>(Product[I+4]);
    }
    else
    {
        // 71-digit product: divide by 10^35 rather than 10^36.
        for (int I=0;I<4;++I)
            Out.Digit[I]=static_cast<std::uint32_t>((Product[I+4]%100000000ULL)*10+Product[I+3]/100000000ULL);
    }
    return Out;
}

// floor(10^35 * 2^(2^-k)), k=1..90. Generated using successive integer
// square roots at a 60-decimal-place scale (tools can independently reproduce
// this: q=2*10^60; repeat q=isqrt(q*10^60); coefficient=q//10^25).
// Every constant is a lower approximation, not an architecture-specific libm value.
constexpr Decimal36 FractionPowers[] = {
    {{420969807,880168872,237309504,141421356},0},
    {{56047591,671749997,500272106,118920711},0},
    {{576070797,920701065,266525765,109050773},0},
    {{873992900,32196647,242741384,104427378},0},
    {{478329943,823448013,865411667,102189714},0},
    {{56186052,2040979,605170046,101088928},0},
    {{593479981,135138395,111280282,100542990},0},
    {{845036204,543074558,505020248,100271127},0},
    {{678409494,588088152,989210820,100135471},0},
    {{487464719,667817278,69306635,100067713},0},
    {{185621640,295330548,805268231,100033850},0},
    {{806407350,108364075,970530223,100016923},0},
    {{78359122,320263333,627269431,100008461},0},
    {{886405292,933925190,724139581,100004230},0},
    {{733319965,809424980,339696480,100002115},0},
    {{842056453,23484862,664254972,100001057},0},
    {{746424090,311136686,830729176,100000528},0},
    {{338522617,654750275,415015011,100000264},0},
    {{357028360,817712024,207420111,100000132},0},
    {{605024890,420882892,103688207,100000066},0},
    {{709244402,590253497,51838641,100000033},0},
    {{53554705,265305428,525917955,100000016},0},
    {{115837699,250225592,262958636,100000008},0},
    {{616094903,779509541,131479232,100000004},0},
    {{952064402,53354397,65739595,100000002},0},
    {{856344560,192577160,32869792,100000001},0},
    {{785038822,762763577,516434894,100000000},0},
    {{92584599,48000539,258217447,100000000},0},
    {{203914665,440654957,129108723,100000000},0},
    {{529813683,699491150,64554361,100000000},0},
    {{248552273,844536493,32277180,100000000},0},
    {{120397663,420965976,16138590,100000000},0},
    {{434255484,210157420,8069295,100000000},0},
    {{310645189,604997318,4034647,100000000},0},
    {{178702366,802478311,2017323,100000000},0},
    {{595196177,901234068,1008661,100000000},0},
    {{549059343,950615762,504330,100000000},0},
    {{337394986,475307563,252165,100000000},0},
    {{184413821,737653702,126082,100000000},0},
    {{221135993,368826831,63041,100000000},0},
    {{642800267,684413410,31520,100000000},0},
    {{79458201,342206704,15760,100000000},0},
    {{729243617,171103351,7880,100000000},0},
    {{787000437,85551675,3940,100000000},0},
    {{874094876,42775837,1970,100000000},0},
    {{932196102,21387918,985,100000000},0},
    {{464885217,510693959,492,100000000},0},
    {{732139400,255346979,246,100000000},0},
    {{865993897,127673489,123,100000000},0},
    {{932977998,563836744,61,100000000},0},
    {{466484261,781918372,30,100000000},0},
    {{233240946,390959186,15,100000000},0},
    {{116620177,695479593,7,100000000},0},
    {{558310014,847739796,3,100000000},0},
    {{279154988,923869898,1,100000000},0},
    {{139577489,961934949,0,100000000},0},
    {{569788743,480967474,0,100000000},0},
    {{284894371,240483737,0,100000000},0},
    {{642447185,120241868,0,100000000},0},
    {{321223592,60120934,0,100000000},0},
    {{160611796,30060467,0,100000000},0},
    {{580305898,15030233,0,100000000},0},
    {{790152949,7515116,0,100000000},0},
    {{395076474,3757558,0,100000000},0},
    {{197538237,1878779,0,100000000},0},
    {{598769118,939389,0,100000000},0},
    {{799384559,469694,0,100000000},0},
    {{399692279,234847,0,100000000},0},
    {{699846139,117423,0,100000000},0},
    {{849923069,58711,0,100000000},0},
    {{924961534,29355,0,100000000},0},
    {{962480767,14677,0,100000000},0},
    {{981240383,7338,0,100000000},0},
    {{490620191,3669,0,100000000},0},
    {{745310095,1834,0,100000000},0},
    {{372655047,917,0,100000000},0},
    {{686327523,458,0,100000000},0},
    {{343163761,229,0,100000000},0},
    {{671581880,114,0,100000000},0},
    {{335790940,57,0,100000000},0},
    {{667895470,28,0,100000000},0},
    {{333947735,14,0,100000000},0},
    {{166973867,7,0,100000000},0},
    {{583486933,3,0,100000000},0},
    {{791743466,1,0,100000000},0},
    {{895871733,0,0,100000000},0},
    {{447935866,0,0,100000000},0},
    {{223967933,0,0,100000000},0},
    {{111983966,0,0,100000000},0},
    {{55991983,0,0,100000000},0},
};
}

inline Result Evaluate(std::uint64_t Magnitude,std::uint64_t Reference,std::int64_t Delta)
{
    using namespace Detail;
    // These are preconditions of the existing caller after normalization.
    // Keeping the function total also makes an erroneous direct caller safe.
    if (!Reference || !Magnitude || Magnitude>=Base || Reference>=Base) return OneResult;
    // With coefficients in [1,10^9), these imply respectively a value of
    // 2^x outside the existing exponent domain, or a rounded value of exactly 1.
    if (Delta>=19) return MaxResult;
    if (Delta<=-36) return OneResult;

    // Compute floor((Magnitude/Reference)*10^(Delta+27)) exactly, using
    // base-10^9 long division. Seven limbs cover all remaining input cases.
    std::uint64_t Ratio[7]{};
    const int Shift=static_cast<int>(Delta)+27;
    if (Shift<0)
    {
        for (int I=0;I<-Shift;++I) Magnitude/=10;
        Ratio[0]=Magnitude;
    }
    else
    {
        for (int I=0;I<Shift%9;++I) Magnitude*=10;
        Ratio[Shift/9]=Magnitude%Base;
        Ratio[Shift/9+1]=Magnitude/Base;
    }
    std::uint64_t Remainder=0;
    for (int I=6;I>=0;--I)
    {
        const std::uint64_t Value=Remainder*Base+Ratio[I];
        Ratio[I]=Value/Reference; Remainder=Value%Reference;
    }
    if (Ratio[6] || Ratio[5]) return MaxResult;
    std::uint64_t Integer=Ratio[4]*Base+Ratio[3];
    // 2^10^10 is already outside the existing serialized exponent range.
    if (Integer>=10000000000ULL) return MaxResult;

    Decimal36 Value=One,Power=Two;
    while (Integer)
    {
        if (Integer&1) Value=Multiply(Value,Power);
        Integer>>=1;
        if (Integer) Power=Multiply(Power,Power);
    }
    // Exact extraction of the stored fractional ratio's binary digits.
    for (const Decimal36& Factor:FractionPowers)
    {
        if (!(Ratio[0] || Ratio[1] || Ratio[2])) break;
        std::uint64_t Carry=0;
        for (int I=0;I<3;++I)
        {
            const std::uint64_t Twice=Ratio[I]*2+Carry;
            Ratio[I]=Twice%Base; Carry=Twice/Base;
        }
        if (Carry) Value=Multiply(Value,Factor);
    }
    // Project the working value once to the existing nine significant digits.
    std::int64_t Coefficient=Value.Digit[3];
    if (Value.Digit[2]>=500000000U) ++Coefficient;
    std::int64_t Exponent=Value.Order-8;
    if (Coefficient==static_cast<std::int64_t>(Base)) { Coefficient=100000000; ++Exponent; }
    if (Exponent>MaxExponent) return MaxResult;
    return {Coefficient,static_cast<std::int32_t>(Exponent)};
}
}
