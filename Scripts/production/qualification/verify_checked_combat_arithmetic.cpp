// Standalone qualification of the production arithmetic headers.
// g++ -std=c++17 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all -I Source/OfflineGame/Public/Math Scripts/production/qualification/verify_checked_combat_arithmetic.cpp -o /tmp/noworld-arithmetic && /tmp/noworld-arithmetic
// Requires a compiler supporting __int128 for the independent clock oracle.
#include "OGCheckedCombatClock.h"
#include "OGDisplayDecimalPower.h"
#include "OGCombatRateArithmetic.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <random>
#include <limits>

// Format projection is part of the production UI path, unlike debug notation.
constexpr auto LargestDisplayPower=OGDisplayDecimalPower::Resolve(9,std::numeric_limits<std::int32_t>::max());
static_assert(LargestDisplayPower.Order==2147483655LL && LargestDisplayPower.Group==715827885 &&
    LargestDisplayPower.ScaledExponent==-8);
constexpr auto DisplayPowerRemainder=OGDisplayDecimalPower::Resolve(9,std::numeric_limits<std::int32_t>::max()-1);
static_assert(DisplayPowerRemainder.Order==2147483654LL && DisplayPowerRemainder.Group==715827884 &&
    DisplayPowerRemainder.ScaledExponent==-6);
constexpr auto SmallestDisplayPower=OGDisplayDecimalPower::Resolve(9,std::numeric_limits<std::int32_t>::min());
static_assert(SmallestDisplayPower.Group==0 && SmallestDisplayPower.ScaledExponent==std::numeric_limits<std::int32_t>::min());
static_assert(OGDisplayDecimalPower::Resolve(9,1).Group==3 && OGDisplayDecimalPower::Resolve(9,1).ScaledExponent==-8);

constexpr auto RateMax=std::numeric_limits<std::int32_t>::max();
constexpr auto RateMin=std::numeric_limits<std::int32_t>::min();
static_assert(OGCombatRateArithmetic::Compose(RateMax,1800,RateMax)==1800);
static_assert(OGCombatRateArithmetic::Compose(RateMax,RateMax,RateMin)==6442450942LL);
static_assert(OGCombatRateArithmetic::Compose(RateMin,RateMin,RateMax)==-6442450943LL);
static_assert(OGCombatRateArithmetic::Compose(3000,1200,400)==3800);

static void VerifyClocks() {
    using I=std::int64_t;
    constexpr I M=std::numeric_limits<I>::max();
    std::mt19937_64 rng(20261210);
    unsigned long long checks=0;
    auto check=[&](I a,I b){
        I out=123;
        const __int128 sum=static_cast<__int128>(a)+b;
        const bool ok=a>=0 && b>=0 && sum<=M;
        assert(OGCheckedCombatClock::TryAdd(a,b,out)==ok);
        assert(ok ? static_cast<__int128>(out)==sum : out==123);
        assert(OGCheckedCombatClock::IsNextActionReady(a,b)==
            (a>=0 && b>=0 && static_cast<__int128>(a)+1>=b));
        checks+=3;
    };
    I edges[]={std::numeric_limits<I>::min(),-1,0,1,2,2147483647,M/2,M-2,M-1,M};
    for (auto a:edges) for(auto b:edges) check(a,b);
    for(int i=0;i<100000;++i){
        I a=static_cast<I>(rng()&static_cast<std::uint64_t>(M));
        I b=static_cast<I>(rng()&static_cast<std::uint64_t>(M));
        check(a,b); check(M-(a%10000),b%10001); check(M-(a%10000),M-(b%10000));
    }
    auto shift=[&](I current,I scheduled,I delta){
        I out=123;
        const __int128 from=std::max(static_cast<__int128>(current),static_cast<__int128>(scheduled));
        const __int128 expected=std::max(static_cast<__int128>(current),from+delta);
        const bool ok=current>=0 && scheduled>=0 && expected<=M;
        assert(OGCheckedCombatClock::TryShift(current,scheduled,delta,out)==ok);
        assert(ok ? static_cast<__int128>(out)==expected : out==123); checks+=2;
    };
    auto scale=[&](I delay,int numerator,int denominator){
        I out=123;
        const bool valid=delay>0 && numerator>0 && denominator>0;
        const __int128 expected=valid?std::max<__int128>(1,static_cast<__int128>(delay)*numerator/denominator):0;
        const bool ok=valid && expected<=M;
        assert(OGCheckedCombatClock::TryScaleDelay(delay,numerator,denominator,out)==ok);
        assert(ok ? static_cast<__int128>(out)==expected : out==123); checks+=2;
    };
    auto wideScale=[&](I delay,int numerator,I denominator){
        I out=123;
        const bool valid=delay>0 && numerator>0 && denominator>0;
        const __int128 expected=valid?std::max<__int128>(1,static_cast<__int128>(delay)*numerator/denominator):0;
        const bool ok=valid && expected<=M;
        assert(OGCheckedCombatClock::TryScaleDelayWide(delay,numerator,denominator,out)==ok);
        assert(ok ? static_cast<__int128>(out)==expected : out==123); checks+=2;
    };
    for(auto a:edges) for(auto denominator:edges)
        for(int n:{0,1,100,2147483647}) wideScale(a,n,denominator);
    wideScale(9007199254740993LL,100,4294967394LL);
    for(int i=0;i<10000;++i){
        I denominator=static_cast<I>(rng()&static_cast<std::uint64_t>(M));
        wideScale(static_cast<I>(rng()&static_cast<std::uint64_t>(M)),
                  static_cast<int>(rng()%2147483647ULL)+1,denominator);
    }
    for(auto a:edges)for(auto b:edges)for(auto d:edges)shift(a,b,d);
    int ratios[]={-1,0,1,2,9000,9200,10000,10800,2147483647};
    for(auto a:edges)for(auto n:ratios)for(auto d:ratios)scale(a,n,d);
    for(int i=0;i<100000;++i){
        I a=static_cast<I>(rng()&static_cast<std::uint64_t>(M)),b=static_cast<I>(rng()&static_cast<std::uint64_t>(M));
        shift(a,b,static_cast<I>(rng()&static_cast<std::uint64_t>(M)));
        shift(a,b,-static_cast<I>(rng()&static_cast<std::uint64_t>(M)));
        scale(a,static_cast<int>(rng()%2147483647ULL)+1,static_cast<int>(rng()%2147483647ULL)+1);
    }
    std::cout << checks << " assertions passed\n";
}

#include "OGWideDecimalTerm.h"
static_assert(OGWideDecimalTerm::ExponentDifference(
    std::numeric_limits<std::int32_t>::min(),std::numeric_limits<std::int32_t>::max())==-4294967295LL);
static_assert(OGWideDecimalTerm::ExponentDifference(
    std::numeric_limits<std::int32_t>::max(),std::numeric_limits<std::int32_t>::min())==4294967295LL);
static_assert(OGWideDecimalTerm::ExponentDifference(-9,0)==-9);
static_assert(OGWideDecimalTerm::ExponentDifference(9,0)==9);
#include <cassert>
#include <cstdint>
#include <iostream>
#include <random>
#include <limits>
#include <string>
static void VerifyDecimal(){
 using U=std::uint64_t;using I=std::int64_t;
 std::mt19937_64 rng(20261210);unsigned checks=0;
 auto check=[&](U m,I e){
  auto actual=OGWideDecimalTerm::Normalize(m,e);
  if(!m){assert(actual.Coefficient==0&&actual.Exponent==0);++checks;return;}
  auto digits=std::to_string(m);U expected=0;I exponent=e;
  if(digits.size()>9){
   expected=std::stoull(digits.substr(0,9));
   if(digits[9]>='5')++expected;
   exponent+=digits.size()-9;
   if(expected==1000000000ULL){expected/=10;++exponent;}
  }else{expected=std::stoull(digits+std::string(9-digits.size(),'0'));exponent-=9-digits.size();}
  assert(actual.Coefficient==expected&&actual.Exponent==exponent);++checks;
 };
 U edges[]={0,1,5,99999999,100000000,999999999,9999999994ULL,9999999995ULL,9999999996ULL,10000000000ULL,std::numeric_limits<U>::max()};
 I exps[]={-2147483652LL,-2147483648LL,-100,0,100,2147483647LL,2147483650LL};
 for(auto m:edges)for(auto e:exps)check(m,e);
 for(int i=0;i<200000;++i){check(rng(),exps[i%7]);check((rng()%999999999ULL+1)*(rng()%2147493649ULL),exps[i%7]);}
 std::cout<<checks<<" normalization comparisons passed\n";
}

#include "OGCheckedTimeProjection.h"

static void VerifyWorldTime(){
    using I=std::int64_t;
    using U=std::uint64_t;
    constexpr I Min=std::numeric_limits<I>::min(),Max=std::numeric_limits<I>::max();
    std::mt19937_64 rng(20261210);
    unsigned long long checks=0;
    auto check=[&](I tick,I parent,I local,I numerator,I denominator){
        const bool valid=numerator>0 && denominator>0;
        const __int128 exact=valid?static_cast<__int128>(local)+
            (static_cast<__int128>(tick)-parent)*numerator/denominator:0;
        const bool ok=valid && exact>=Min && exact<=Max;
        I out=123;
        assert(OGCheckedTimeProjection::TryProject(tick,parent,local,numerator,denominator,out)==ok);
        assert(ok?static_cast<__int128>(out)==exact:out==123);
        ++checks;
    };
    const I ticks[]={Min,Min+1,-1,0,1,Max/2,Max-1,Max};
    const I rates[]={-1,0,1,2,3,Max/2,Max-1,Max};
    for(I t:ticks)for(I p:ticks)for(I l:ticks)for(I n:rates)for(I d:rates)
        check(t,p,l,n,d);
    auto signedRandom=[&](){const U v=rng();const I low=static_cast<I>(v&static_cast<U>(Max));return (v>>63)?Min+low:low;};
    auto positive=[&](){return static_cast<I>(rng()%static_cast<U>(Max))+1;};
    for(int i=0;i<100000;++i){
        const I t=signedRandom(),p=signedRandom(),l=signedRandom(),n=positive(),d=positive();
        check(t,p,l,n,d); check(t,p,l,n,n); check(t,p,l,1,d);
    }
    std::cout<<checks<<" exact rational World-time comparisons passed\n";
}

#include "OGOwnerActionDeadline.h"

static void VerifySpecializedDeadlines()
{
    using I=std::int64_t; using U=std::uint64_t;
    constexpr I Max=std::numeric_limits<I>::max();
    std::mt19937_64 rng(20261210);
    unsigned long long checks=0;
    auto compare=[&](I base,U offset,I action)
    {
        const auto d=FOGOwnerActionDeadline::After(base,offset);
        const __int128 oracle=static_cast<__int128>(base)+offset;
        assert(d.IsValid());
        assert(static_cast<__int128>(d.Encoded())==oracle+1);
        assert((d<action)==(oracle<action));
        assert((d>action)==(oracle>action));
        assert((d<=action)==(oracle<=action));
        assert((d>=action)==(oracle>=action));
        assert((action<d)==(action<oracle));
        assert((action> d)==(action>oracle));
        assert((action<=d)==(action<=oracle));
        assert((action>=d)==(action>=oracle));
        FOGOwnerActionDeadline restored;
        assert(restored.RestoreEncoded(d.Encoded()));
        assert(restored.Encoded()==d.Encoded());
        std::int32_t legacy=123;
        const bool fits=oracle<=std::numeric_limits<std::int32_t>::max();
        assert(d.TryLegacyValue(legacy)==fits);
        assert(fits?static_cast<__int128>(legacy)==oracle:legacy==123);
        checks+=14;
    };
    const I edges[]={0,1,2147483646LL,2147483647LL,2147483648LL,Max-8,Max-1,Max};
    for(I base:edges) for(U offset=0;offset<=7;++offset)
        for(I action:edges) compare(base,offset,action);
    for(int i=0;i<20000;++i)
    {
        compare(static_cast<I>(rng()&static_cast<U>(Max)),rng()%8,
                static_cast<I>(rng()&static_cast<U>(Max)));
        compare(Max-static_cast<I>(rng()%8),rng()%8,Max-static_cast<I>(rng()%8));
    }
    FOGOwnerActionDeadline never(-1), initial;
    assert(never<0 && initial>=0 && initial<=0);
    std::int32_t old=0; assert(never.TryLegacyValue(old) && old==-1);
    assert(!never.RestoreEncoded(std::numeric_limits<U>::max()));
    assert(never<0);
    assert(!FOGOwnerActionDeadline(-2).IsValid());
    assert(!FOGOwnerActionDeadline::After(Max,8).IsValid());
    std::cout<<checks<<" specialized action deadline assertions passed\n";
}

#include "OGStackedEffectArithmetic.h"

static void VerifyStackedEffectArithmetic()
{
    using I=std::int64_t;
    using S=std::int32_t;
    constexpr S Max=std::numeric_limits<S>::max(), Min=std::numeric_limits<S>::min();
    constexpr I MaxMultiplier=4096LL*10000*1000000+10000;
    constexpr I MaxFlat=4096LL*10000*-I(Min);
    unsigned long long checks=0;
    auto compare=[&](S Base,I Multiplier,I Flat)
    {
        const auto Factor=std::max<I>(0,Multiplier);
        const auto Exact=static_cast<__int128>(Base)*Factor/10000+Flat;
        const auto Projected=std::min<__int128>(Max,std::max<__int128>(0,Exact));
        assert(OGStackedEffectArithmetic::ResolveRateWide(Base,Factor,Flat)==std::max<__int128>(0,Exact));
        assert(OGStackedEffectArithmetic::ProjectRate(Base,Factor,Flat)==Projected);
        checks+=2;
    };
    for (S Base:{Min,-100,-1,0,1,100,Max})
        for (I Factor:std::array<I,9>{-10000,0,9999,10000,10001,Max,I(Max)+1,3000010000LL,MaxMultiplier})
            for (I Flat:std::array<I,7>{-MaxFlat,-I(Max),-1,0,1,Max,MaxFlat})
                compare(Base,Factor,Flat);
    std::mt19937_64 Rng(20261211);
    for (unsigned i=0;i<100000;++i)
    {
        const auto Base=static_cast<S>(static_cast<I>(Rng() % (I(Max)-Min+1))+Min);
        const auto Factor=static_cast<I>(Rng() % (MaxMultiplier+1));
        const auto Flat=static_cast<I>(Rng() % (2*MaxFlat+1))-MaxFlat;
        compare(Base,Factor,Flat);
    }
    std::cout << checks << " stacked effect projection comparisons passed\n";
}

static void VerifySequenceReservation()
{
    using I=std::int64_t;
    constexpr I Max=std::numeric_limits<I>::max();
    for (I Start:std::array<I,7>{std::numeric_limits<I>::min(),-1,0,1,Max-2,Max-1,Max})
    {
        I Cursor=Start, Assigned=-11;
        for (int Step=0; Step<4; ++Step)
        {
            const I Before=Cursor, Previous=Assigned;
            const bool Valid=Before>=0 && Before<Max;
            assert(OGCheckedCombatClock::TryReserveSequence(Cursor,Assigned)==Valid);
            assert(Valid?(Assigned==Before && Cursor==Before+1):(Assigned==Previous && Cursor==Before));
        }
    }
    std::cout << "28 durable combat sequence reservations passed\n";
}

int main() { VerifyClocks(); VerifyDecimal(); VerifyWorldTime(); VerifySpecializedDeadlines(); VerifyStackedEffectArithmetic(); VerifySequenceReservation(); }
