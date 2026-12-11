#include "Combat/OGCombatMath.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGCritResistanceOverflowTest,
    "OfflineGame.Combat.Math.CritResistanceThenOverflow",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGCritResistanceOverflowTest::RunTest(const FString& Parameters)
{
    FOGCombatStats Attacker;
    Attacker.CritRateBps = 13000;
    Attacker.CritDamageBonusBps = 5000;

    FOGCombatStats Defender;
    Defender.CritRateResistanceBps = 2000;

    FOGDeterministicRng Rng(1);
    const FOGCritResolution Result =
        FOGCombatMath::ResolveCrit(
            Attacker,
            Defender,
            Rng);

    TestEqual(
        TEXT("Resistance is applied before overflow"),
        Result.EffectiveCritRateBps,
        int64(11000));

    TestEqual(
        TEXT("Crit chance is capped at 100%"),
        Result.CritChanceBps,
        10000);

    TestEqual(
        TEXT("Only post-resistance excess becomes overflow"),
        Result.OverflowCritRateBps,
        int64(1000));

    TestEqual(
        TEXT("1 Crit Rate overflow point becomes 2 Crit Damage points"),
        Result.OverflowCritDamageBonusBps,
        int64(2000));

    TestEqual(
        TEXT("Base bonus plus overflow is preserved"),
        Result.EffectiveCritDamageBonusBps,
        int64(7000));

    TestTrue(
        TEXT("100% effective crit chance always crits"),
        Result.bCritical);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGHitOverflowReplicationTest,
    "OfflineGame.Combat.Math.HitOverflowReplication",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGHitOverflowReplicationTest::RunTest(const FString& Parameters)
{
    FOGCombatStats Attacker;
    Attacker.HitBps = 25000;

    FOGCombatStats Defender;
    Defender.DodgeBps = 5000;

    FOGDeterministicRng Rng(5);
    const FOGHitResolution Result =
        FOGCombatMath::ResolveHit(
            Attacker,
            Defender,
            true,
            Rng);

    TestEqual(
        TEXT("Hit subtracts Dodge first"),
        Result.EffectiveHitBps,
        int64(20000));

    TestEqual(
        TEXT("Two full 100% bands create two guaranteed hit instances"),
        Result.GuaranteedHitInstances,
        int64(2));

    TestEqual(
        TEXT("No remainder remains"),
        Result.OverflowRemainderBps,
        0);

    TestEqual(
        TEXT("Exactly two hit instances resolve"),
        Result.ResolvedHitInstances,
        int64(2));

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGIndivisibleHitNoReplicationTest,
    "OfflineGame.Combat.Math.IndivisibleHitDoesNotReplicate",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGIndivisibleHitNoReplicationTest::RunTest(const FString& Parameters)
{
    FOGCombatStats Attacker;
    Attacker.HitBps = 30000;

    FOGCombatStats Defender;
    Defender.DodgeBps = 0;

    FOGDeterministicRng Rng(9);
    const FOGHitResolution Result =
        FOGCombatMath::ResolveHit(
            Attacker,
            Defender,
            false,
            Rng);

    TestEqual(
        TEXT("Indivisible strike resolves only once"),
        Result.ResolvedHitInstances,
        int64(1));

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGTrueDamageBypassTest,
    "OfflineGame.Combat.Math.TrueDamageBypassesDefenseReductionAndBlock",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGTrueDamageBypassTest::RunTest(const FString& Parameters)
{
    FOGCombatStats Attacker;
    Attacker.HitBps = 10000;
    Attacker.CritRateBps = 0;
    Attacker.DamageDealtMultiplierBps = 10000;

    FOGCombatStats Defender;
    Defender.Defense = FOGLargeNumber::FromInt64(999999999);
    Defender.BlockRateBps = 10000;
    Defender.BlockReductionBps = 9000;
    Defender.DamageTakenMultiplierBps = 1000;
    Defender.TrueDamageResistanceBps = 0;

    FOGDamageRequest Request;
    Request.BaseDamage = FOGLargeNumber::FromInt64(1000);
    Request.DefenseReference = FOGLargeNumber::FromInt64(100);
    Request.DamageType = EOGBaseDamageType::TrueDamage;
    Request.bCanCrit = false;
    Request.bCanBeBlocked = true;
    Request.bAllowHitOverflowReplication = false;

    FOGDeterministicRng Rng(3);
    const FOGDamageResolution Result =
        FOGCombatMath::ResolveDamage(
            Request,
            Attacker,
            Defender,
            Rng);

    TestTrue(
        TEXT("True Damage keeps its base amount when TDR is zero"),
        Result.TotalDamage == FOGLargeNumber::FromInt64(1000));

    TestFalse(
        TEXT("True Damage is not blocked by ordinary Block"),
        Result.Block.bBlocked);

    TestEqual(
        TEXT("True Damage bypasses DEF multiplier"),
        Result.DefenseMultiplierBps,
        10000);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGApprovedNegativeDefenseTest,
    "OfflineGame.Combat.Math.ApprovedNegativeDefenseExponential",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGApprovedNegativeDefenseTest::RunTest(const FString&)
{
    const auto Ref=FOGLargeNumber::FromInt64(100);
    TestEqual(TEXT("Positive defense uses the authored reference"),FOGCombatMath::ResolveDefenseMultiplierBps(Ref,Ref,0),5000);
    TestEqual(TEXT("Full penetration removes mitigation"),FOGCombatMath::ResolveDefenseMultiplierBps(Ref,Ref,10000),10000);
    TestEqual(TEXT("Negative defense is exponential relative to the actual reference"),
        FOGCombatMath::ResolveDefenseMultiplierBps(Ref,FOGLargeNumber::FromInt64(200),20000),40000);
    TestEqual(TEXT("An actual negative stat follows the same rule"),
        FOGCombatMath::ResolveDefenseMultiplierBps(Ref,FOGLargeNumber::FromInt64(-300),0),80000);
    TestEqual(TEXT("A missing authored reference cannot select a global default"),
        FOGCombatMath::ResolveDefenseMultiplierBps(FOGLargeNumber(),Ref,0),0);
    const auto Factor=FOGCombatMath::ResolveDefenseMultiplier(Ref,FOGLargeNumber::FromInt64(-20000),0);
    TestTrue(TEXT("High-rank factors retain scientific magnitude beyond int32 basis points"),
        FOGLargeNumber::Compare(Factor,FOGLargeNumber::FromInt64(MAX_int32))>0);
    FOGCombatStats A,D; A.HitBps=10000; A.CritRateBps=0; D.Defense=FOGLargeNumber::FromInt64(-300);
    FOGDamageRequest R; R.BaseDamage=Ref; R.DefenseReference=Ref; R.bCanCrit=false; R.bCanBeBlocked=false;
    FOGDeterministicRng Rng(72);
    TestTrue(TEXT("Resolved damage consumes the full exponential factor"),
        FOGCombatMath::ResolveDamage(R,A,D,Rng).TotalDamage==FOGLargeNumber::FromInt64(800));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGPositiveDefenseScientificPrecisionTest,
    "OfflineGame.Combat.Math.PositiveDefenseScientificPrecision",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGPositiveDefenseScientificPrecisionTest::RunTest(const FString&)
{
    const auto Ref = FOGLargeNumber::FromInt64(1);
    const auto Defense = FOGLargeNumber::FromInt64(20000);
    TestTrue(TEXT("Positive DEF preserves the scientific value of 1/20001"),
        FOGCombatMath::ResolveDefenseMultiplier(Ref, Defense, 0)
            == FOGLargeNumber(499975001, -13));
    TestEqual(TEXT("Only the display projection may round down to zero"),
        FOGCombatMath::ResolveDefenseMultiplierBps(Ref, Defense, 0), 0);
    TestTrue(TEXT("A very large positive DEF retains a representable nonzero factor"),
        FOGCombatMath::ResolveDefenseMultiplier(Ref, FOGLargeNumber(100000000, 92), 0)
            == FOGLargeNumber(100000000, -108));
    const auto Largest = FOGLargeNumber(FOGLargeNumber::MaxSignificand, MAX_int32);
    TestTrue(TEXT("Equal large terms resolve to one half without summation overflow"),
        FOGCombatMath::ResolveDefenseMultiplier(Largest, Largest, 0)
            == FOGLargeNumber(500000000, -9));
    TestTrue(TEXT("Dominant positive reference rounds to one at existing precision"),
        FOGCombatMath::ResolveDefenseMultiplier(Largest, Ref, 0)
            == FOGLargeNumber::FromInt64(1));
    const auto Boundary=FOGLargeNumber(500000000,MAX_int32);
    TestTrue(TEXT("Effective DEF can exceed the persistent exponent without clipping the ratio"),
        FOGCombatMath::ResolveDefenseMultiplier(Boundary,Boundary,-10000)
            == FOGLargeNumber(333333333,-9));
    const auto Tiny=FOGLargeNumber(1,MIN_int32);
    TestTrue(TEXT("A subnormal effective DEF does not round to the reference before division"),
        FOGCombatMath::ResolveDefenseMultiplier(Tiny,Tiny,5000)
            == FOGLargeNumber(666666667,-9));
    TestTrue(TEXT("Negative effective DEF above the serialized exponent still has the exact relative exponent"),
        FOGCombatMath::ResolveDefenseMultiplier(Boundary,FOGLargeNumber(-500000000,MAX_int32),-10000)
            == FOGLargeNumber::FromInt64(4));
    TestTrue(TEXT("Subnormal negative effective DEF retains its fractional exponent"),
        FOGCombatMath::ResolveDefenseMultiplier(Tiny,FOGLargeNumber(-1,MIN_int32),5000)
            == FOGLargeNumber(141421356,-8));
    TestTrue(TEXT("Extreme penetration retains the exact signed basis-point input until product rounding"),
        FOGCombatMath::ResolveDefenseMultiplier(FOGLargeNumber(134126396,-3),
            FOGLargeNumber(200604502,-2),-1499635468)
            == FOGLargeNumber(445845910,-15));

    FOGCombatStats Attacker, Defender;
    Attacker.HitBps = 10000;
    Attacker.DamageDealtMultiplierBps = 10000;
    Defender.Defense = Defense;
    Defender.DamageTakenMultiplierBps = 10000;
    FOGDamageRequest Request;
    Request.BaseDamage = FOGLargeNumber::FromInt64(20001);
    Request.DefenseReference = Ref;
    Request.bCanCrit = false;
    Request.bCanBeBlocked = false;
    FOGDeterministicRng Rng(92);
    const auto Result = FOGCombatMath::ResolveDamage(Request, Attacker, Defender, Rng);
    TestTrue(TEXT("Actual damage uses the full nonzero defense factor"),
        Result.TotalDamage == FOGLargeNumber::FromInt64(1));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGLargeNumberSingleRoundingTest,
    "OfflineGame.Combat.Math.LargeNumberSingleRounding",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGLargeNumberSingleRoundingTest::RunTest(const FString&)
{
    TestTrue(TEXT("Normalize rounds original digits once"),
        FOGLargeNumber(100000000449LL, 0) == FOGLargeNumber(100000000, 3));
    TestTrue(TEXT("Negative normalization uses the same magnitude rounding"),
        FOGLargeNumber(-100000000449LL, 0) == FOGLargeNumber(-100000000, 3));
    TestTrue(TEXT("Cancellation retains digits before normalization"),
        FOGLargeNumber::Add(FOGLargeNumber(100000000, 0), FOGLargeNumber(-999999999, -1))
            == FOGLargeNumber(100000000, -9));
    TestTrue(TEXT("A decade-boundary decrement reaches the finer representable quantum"),
        FOGLargeNumber::Add(FOGLargeNumber(100000000, 0), FOGLargeNumber(-999999999, -10))
            == FOGLargeNumber(999999999, -1));
    TestTrue(TEXT("An opposite-sign midpoint rounds the actual sum away from zero"),
        FOGLargeNumber::Add(FOGLargeNumber(123456789, 0), FOGLargeNumber(-500000000, -9))
            == FOGLargeNumber(123456789, 0));
    TestTrue(TEXT("Exact multiplication coefficient is rounded only once"),
        FOGLargeNumber::Multiply(FOGLargeNumber(507146800, 0), FOGLargeNumber(669177667, 0))
            == FOGLargeNumber(339371312, 9));
    TestTrue(TEXT("One basis point preserves all representable significant digits"),
        FOGLargeNumber::ScaleByBasisPoints(FOGLargeNumber(100000001, 0), 1)
            == FOGLargeNumber(100000001, -4));
    TestTrue(TEXT("Subnormal boundary uses a single rounding at minimum exponent"),
        FOGLargeNumber::ScaleByBasisPoints(FOGLargeNumber(5, MIN_int32), 1000)
            == FOGLargeNumber(1, MIN_int32));
    TestTrue(TEXT("Subnormal value below the midpoint is unrepresentable in legacy format"),
        FOGLargeNumber::ScaleByBasisPoints(FOGLargeNumber(4, MIN_int32), 1000).IsZero());
    TestTrue(TEXT("Subnormal comparison preserves magnitude ordering"),
        FOGLargeNumber::Compare(FOGLargeNumber(999999999, MIN_int32),
            FOGLargeNumber(100000000, MIN_int32 + 1)) < 0);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGExtremeHitCritRepresentationTest,
    "OfflineGame.Combat.Math.ExtremeHitCritRepresentation",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGExtremeHitCritRepresentationTest::RunTest(const FString&)
{
    FOGCombatStats A,D;
    A.CritRateBps=MAX_int32; D.CritRateResistanceBps=MIN_int32;
    A.CritDamageBonusBps=MAX_int32; D.CritDamageResistanceBps=MIN_int32;
    A.HitBps=MAX_int32; D.DodgeBps=MIN_int32;
    FOGDeterministicRng Rng(762);
    const auto Crit=FOGCombatMath::ResolveCrit(A,D,Rng);
    TestEqual(TEXT("Full post-resistance rate"),Crit.EffectiveCritRateBps,int64(4294967295LL));
    TestEqual(TEXT("Full overflow conversion"),Crit.OverflowCritDamageBonusBps,int64(8589914590LL));
    TestEqual(TEXT("Full derived critical damage"),Crit.EffectiveCritDamageBonusBps,int64(12884881885LL));
    TestTrue(TEXT("Crit probability remains certain"),Crit.bCritical);
    const auto Hit=FOGCombatMath::ResolveHit(A,D,true,Rng);
    TestEqual(TEXT("Full post-dodge hit magnitude"),Hit.EffectiveHitBps,int64(4294967295LL));
    TestEqual(TEXT("All complete hit bands retained"),Hit.GuaranteedHitInstances,int64(429496));
    TestEqual(TEXT("Exact overflow remainder retained"),Hit.OverflowRemainderBps,7295);
    TestTrue(TEXT("One stochastic fractional hit only"),
        Hit.ResolvedHitInstances==429496 || Hit.ResolvedHitInstances==429497);
    const auto Single=FOGCombatMath::ResolveHit(A,D,false,Rng);
    TestEqual(TEXT("Authored indivisible strike still hits once"),Single.ResolvedHitInstances,int64(1));
    A.HitBps=10000; D.DodgeBps=0;
    FOGDamageRequest Request; Request.BaseDamage=FOGLargeNumber::FromInt64(10000);
    Request.DamageType=EOGBaseDamageType::TrueDamage; Request.bCanBeBlocked=false;
    const auto FullCrit=FOGCombatMath::ResolveDamage(Request,A,D,Rng);
    TestTrue(TEXT("Damage uses full derived crit factor without saturation"),
        FullCrit.TotalDamage==FOGLargeNumber(12884891885LL,0));
    A.HitBps=2000000000; Request.bCanCrit=false;
    Request.BaseDamage=FOGLargeNumber(123456789,-3);
    const auto Replicated=FOGCombatMath::ResolveDamage(Request,A,D,Rng);
    TestEqual(TEXT("Exact count of equal replicated packets"),Replicated.Hit.ResolvedHitInstances,int64(200000));
    TestTrue(TEXT("Aggregate damage rounds once instead of per hit"),
        Replicated.TotalDamage==FOGLargeNumber(246913578,2));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNegativeDefenseDeterministicScientificTest,
    "OfflineGame.Combat.Math.NegativeDefenseDeterministicScientific",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNegativeDefenseDeterministicScientificTest::RunTest(const FString&)
{
    const auto One=FOGLargeNumber::FromInt64(1);
    TestTrue(TEXT("Exact irrational half power at existing precision"),
        FOGCombatMath::ResolveDefenseMultiplier(FOGLargeNumber::FromInt64(2),FOGLargeNumber::FromInt64(-1),0)
            ==FOGLargeNumber(141421356,-8));
    TestTrue(TEXT("Exact irrational third power at existing precision"),
        FOGCombatMath::ResolveDefenseMultiplier(FOGLargeNumber::FromInt64(3),FOGLargeNumber::FromInt64(-1),0)
            ==FOGLargeNumber(125992105,-8));
    TestTrue(TEXT("Sub-quantum negative DEF preserves the existing rounding rule"),
        FOGCombatMath::ResolveDefenseMultiplier(One,FOGLargeNumber(-100000000,-20),0)==One);
    TestTrue(TEXT("Large in-range exponent retains all nine deterministic digits"),
        FOGCombatMath::ResolveDefenseMultiplier(One,FOGLargeNumber(-713378626,1),0)
            ==FOGLargeNumber(823319928,2147483638));
    TestTrue(TEXT("Near maximum serialized exponent is still representable"),
        FOGCombatMath::ResolveDefenseMultiplier(One,FOGLargeNumber(-713378629,1),0)
            ==FOGLargeNumber(884033041,MAX_int32));
    TestTrue(TEXT("Existing representation boundary saturates without a new gameplay cap"),
        FOGCombatMath::ResolveDefenseMultiplier(One,FOGLargeNumber(-713378630,1),0)
            ==FOGLargeNumber(FOGLargeNumber::MaxSignificand,MAX_int32));
    TestEqual(TEXT("UI basis-point projection rounds the canonical decimal factor"),
        FOGCombatMath::ResolveDefenseMultiplierBps(FOGLargeNumber::FromInt64(2),FOGLargeNumber::FromInt64(-1),0),14142);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGExactPersistentIntegerProductTest,
    "OfflineGame.Combat.Math.ExactPersistentIntegerProducts",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGExactPersistentIntegerProductTest::RunTest(const FString&)
{
    for (int64 Value:TArray<int64>{MIN_int64,MIN_int64+1,-1000000001ll,-1ll,0ll,1ll,1000000001ll,MAX_int64-1,MAX_int64})
    {
        FOGLargeNumber N,R; int64 Back=0;
        TestTrue(TEXT("All signed 64-bit integers retain exact persistent conversion"),
            FOGLargeNumber::TryFromInt64Exact(Value,N) && N.TryToInt64Exact(Back) && Back==Value &&
            FOGLargeNumber::TryParseExactString(N.ToExactString(),R) && N==R);
    }
    FOGLargeNumber N,Product,Expected,Delta;
    if (!FOGLargeNumber::TryFromInt64Exact(MAX_int64,N) ||
        !FOGLargeNumber::TryMultiplyByInt64Exact(N,3,Product) ||
        !FOGLargeNumber::TryAccumulate(N,N,Expected) ||
        !FOGLargeNumber::TryAccumulate(Expected,N,Expected)) return false;
    TestTrue(TEXT("Product beyond int64 retains every low digit"),Product==Expected);
    int64 Unchanged=17;
    TestFalse(TEXT("Out-of-range persistent amount cannot truncate into int64"),Product.TryToInt64Exact(Unchanged));
    TestEqual(TEXT("Failed conversion does not mutate output"),Unchanged,int64(17));
    TestFalse(TEXT("Fractional amount cannot truncate into int64"),FOGLargeNumber(1,-1).TryToInt64Exact(Unchanged));
    TestTrue(TEXT("Exact multiplicity preserves one-unit remainder at immense scale"),
        FOGLargeNumber::TryAccumulate(FOGLargeNumber(100000000,1000),FOGLargeNumber::FromInt64(1),N) &&
        FOGLargeNumber::TryMultiplyByInt64Exact(N,7,Product) &&
        FOGLargeNumber::TryMultiplyByInt64Exact(FOGLargeNumber(100000000,1000),7,Expected) &&
        FOGLargeNumber::TrySubtract(Product,Expected,Delta) && Delta==FOGLargeNumber::FromInt64(7));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCombatTransientRateTest,
    "OfflineGame.Combat.Math.SpecializedRateBonusesAreAppliedBeforeNarrowing",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCombatTransientRateTest::RunTest(const FString&)
{
    FOGCombatStats A,D;
    A.CritRateBps=D.CritRateResistanceBps=MAX_int32;
    A.CritDamageBonusBps=D.CritDamageResistanceBps=MAX_int32;
    A.DefensePenetrationBps=MAX_int32;
    D.Defense=FOGLargeNumber::FromInt64(1);
    FOGDamageRequest Request; Request.BaseDamage=FOGLargeNumber::FromInt64(1000);
    Request.DefenseReference=FOGLargeNumber::FromInt64(1000000); Request.bCanBeBlocked=false;
    OGCombatRateArithmetic::FBonuses Bonus;
    Bonus.CritRateBps=1800; Bonus.CritDamageBonusBps=2400; Bonus.DefensePenetrationBps=1500;
    FOGDeterministicRng Rng(1234), PlainRng(1234);
    const auto Result=FOGCombatMath::ResolveDamage(Request,A,D,Rng,Bonus);
    const auto Plain=FOGCombatMath::ResolveDamage(Request,A,D,PlainRng);
    TestEqual(TEXT("Authored rate is applied exactly before equal resistance"),Result.Crit.EffectiveCritRateBps,int64(1800));
    TestEqual(TEXT("Authored critical damage remains after equal resistance"),Result.Crit.EffectiveCritDamageBonusBps,int64(2400));
    TestTrue(TEXT("Penetration beyond the stored stat endpoint continues to deepen negative DEF"),
        FOGLargeNumber::Compare(Result.DefenseMultiplier,Plain.DefenseMultiplier)>0);
    TestEqual(TEXT("Authoritative attacker stat retains its original persisted width and exact value"),A.DefensePenetrationBps,MAX_int32);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCombatExactReplicatedTotalTest,
    "OfflineGame.Combat.Math.ReplicatedDamageKeepsExactCommittedTotal",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCombatExactReplicatedTotalTest::RunTest(const FString&)
{
    FOGCombatStats Source,Target;
    Source.HitBps=20000; Target.DodgeBps=0;
    FOGDamageRequest Request;
    Request.BaseDamage=FOGLargeNumber::FromInt64(999999999);
    Request.DamageType=EOGBaseDamageType::TrueDamage;
    Request.bCanBeBlocked=false; Request.bCanCrit=false;
    FOGDeterministicRng Rng(1);
    const auto Result=FOGCombatMath::ResolveDamage(Request,Source,Target,Rng);
    FOGLargeNumber Expected;
    if (!FOGLargeNumber::TryFromInt64Exact(1999999998,Expected)) return false;
    TestEqual(TEXT("Two authored guaranteed instances"),Result.Hit.ResolvedHitInstances,int64(2));
    return TestTrue(TEXT("No projection is applied to the aggregate committed amount"),Result.TotalDamage==Expected);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCombatWideHitEffectInstancesTest,
    "OfflineGame.Combat.Math.WideEffectiveHitRetainsAllAdmittedInstances",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCombatWideHitEffectInstancesTest::RunTest(const FString&)
{
    FOGCombatStats Source,Target;
    Source.HitBps=MAX_int32; Target.DodgeBps=0;
    OGCombatRateArithmetic::FBonuses Bonuses;
    Bonuses.HitProjectionDeltaBps=30000000000000LL-MAX_int32;
    FOGDeterministicRng Rng(1);
    const auto Result=FOGCombatMath::ResolveHit(Source,Target,true,Rng,Bonuses);
    TestEqual(TEXT("All complete authored Hit bands are represented"),Result.ResolvedHitInstances,int64(3000000000LL));
    const auto Indivisible=FOGCombatMath::ResolveHit(Source,Target,false,Rng,Bonuses);
    return TestEqual(TEXT("Explicit indivisible policy is unchanged"),Indivisible.ResolvedHitInstances,int64(1));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCombatWidePenetrationTermTest,
    "OfflineGame.Combat.Math.WideEffectsKeepExactEffectiveNegativeDefense",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCombatWidePenetrationTermTest::RunTest(const FString&)
{
    constexpr int64 Wide=10000000000010000LL;
    const auto Result=FOGCombatMath::ResolveDefenseMultiplier(FOGLargeNumber::FromInt64(1),FOGLargeNumber(1,-12),
        MAX_int32,FOGLargeNumber::FromInt64(2),0,Wide-MAX_int32);
    return TestTrue(TEXT("Effective DEF remains -1 for the existing negative-DEF power law"),
        Result==FOGLargeNumber::FromInt64(2));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCombatExactNeutralDamageTest,
    "OfflineGame.Combat.Math.NeutralDamagePreservesExactMagnitudeAndRejectsImpossibleTotal",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCombatExactNeutralDamageTest::RunTest(const FString&)
{
    FOGCombatStats Source,Target;
    FOGDamageRequest Request;
    if (!FOGLargeNumber::TryParseExactString(TEXT("bd1;9223372036854775807:300000000"),Request.BaseDamage)) return false;
    Request.DamageType=EOGBaseDamageType::TrueDamage;
    Request.bCanBeBlocked=false; Request.bCanCrit=false;
    FOGDeterministicRng Rng(1);
    const auto Single=FOGCombatMath::ResolveDamage(Request,Source,Target,Rng);
    TestTrue(TEXT("Neutral factors retain exact hit magnitude"),
        Single.bExactArithmeticValid && Single.TotalDamage==Request.BaseDamage);
    Source.HitBps=20000;
    const uint64 BeforeRefusal=Rng.GetState();
    const auto Overflow=FOGCombatMath::ResolveDamage(Request,Source,Target,Rng);
    TestTrue(TEXT("A refused packet does not advance entropy"),Rng.GetState()==BeforeRefusal);
    return TestTrue(TEXT("An unrepresentable result is not reported as a successful hit"),
        !Overflow.bExactArithmeticValid && Overflow.Hit.ResolvedHitInstances==2);
}

#endif
