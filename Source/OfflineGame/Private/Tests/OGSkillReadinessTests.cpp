#include "Skills/OGSkillReadiness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGSkillResourceReadinessTest,
    "OfflineGame.Combat.SkillReadiness.PersonalResource",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGSkillResourceReadinessTest::RunTest(const FString& Parameters)
{
    FOGSkillActivationDefinition Definition;
    Definition.SkillId = FOGContentId(TEXT("test:skill.ultimate_tier_2"));

    FOGSkillReadinessRequirement Requirement;
    Requirement.Kind = EOGReadinessRequirementKind::ResourceAtLeast;
    Requirement.ResourceKey = TEXT("ultimate_charge");
    Requirement.IntegerOperand = 200;
    Definition.Requirements.Add(Requirement);

    FOGSkillCostDefinition Cost;
    Cost.Kind = EOGSkillCostKind::PersonalResource;
    Cost.ResourceKey = TEXT("ultimate_charge");
    Cost.Amount = 200;
    Definition.Costs.Add(Cost);

    FOGSkillRuntimeState SkillState;
    SkillState.SkillId = Definition.SkillId;

    FOGSkillUserRuntimeState UserState;
    UserState.PersonalResources.Add(TEXT("ultimate_charge"), 275);
    UserState.CurrentHp = FOGLargeNumber::FromInt64(1000);
    UserState.MaxHp = FOGLargeNumber::FromInt64(1000);

    const FOGSkillReadinessResult Result =
        FOGSkillReadiness::Evaluate(
            Definition,
            SkillState,
            UserState);

    TestTrue(TEXT("200%-tier Ultimate is ready at 275 charge"), Result.bReady);

    int64 FutureActionValue = 0;
    FString Error;
    TestTrue(
        TEXT("Costs apply"),
        FOGSkillReadiness::ApplyCosts(
            Definition,
            SkillState,
            UserState,
            FutureActionValue,
            Error));

    TestEqual(
        TEXT("Selected lower tier consumes only its own charge"),
        UserState.PersonalResources.FindRef(TEXT("ultimate_charge")),
        static_cast<int64>(75));

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGSkillCooldownIsExplicitTest,
    "OfflineGame.Combat.SkillReadiness.CooldownIsExplicitNotUniversal",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGSkillCooldownIsExplicitTest::RunTest(const FString& Parameters)
{
    FOGSkillActivationDefinition Definition;
    Definition.SkillId = FOGContentId(TEXT("test:skill.cooldown"));

    FOGSkillReadinessRequirement ReadyRequirement;
    ReadyRequirement.Kind = EOGReadinessRequirementKind::ReadyAtActionValue;
    Definition.Requirements.Add(ReadyRequirement);

    Definition.CooldownActionValue = 500;

    FOGSkillRuntimeState SkillState;
    SkillState.SkillId = Definition.SkillId;
    SkillState.ReadyAtActionValue = 0;

    FOGSkillUserRuntimeState UserState;
    UserState.CurrentActionValue = 1000;
    UserState.CurrentHp = FOGLargeNumber::FromInt64(1000);
    UserState.MaxHp = FOGLargeNumber::FromInt64(1000);

    TestTrue(
        TEXT("Skill begins ready"),
        FOGSkillReadiness::Evaluate(
            Definition,
            SkillState,
            UserState).bReady);

    int64 FutureActionValue = 1000;
    FString Error;
    TestTrue(
        TEXT("Use succeeds"),
        FOGSkillReadiness::ApplyCosts(
            Definition,
            SkillState,
            UserState,
            FutureActionValue,
            Error));

    UserState.CurrentActionValue = 1200;
    TestFalse(
        TEXT("Explicit cooldown can make this specific skill unavailable"),
        FOGSkillReadiness::Evaluate(
            Definition,
            SkillState,
            UserState).bReady);

    UserState.CurrentActionValue = 1500;
    TestTrue(
        TEXT("Skill becomes ready at its authored action-value point"),
        FOGSkillReadiness::Evaluate(
            Definition,
            SkillState,
            UserState).bReady);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGSkillReadinessExactExponentTest,
    "OfflineGame.Combat.SkillReadiness.ExtremeHealthExponentDifference",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGSkillReadinessExactExponentTest::RunTest(const FString&)
{
    FOGSkillActivationDefinition Definition;
    Definition.SkillId=FOGContentId(TEXT("test:skill.health_threshold"));
    FOGSkillReadinessRequirement Requirement;
    Requirement.Kind=EOGReadinessRequirementKind::HpAtLeastBps;
    Requirement.IntegerOperand=1;
    Definition.Requirements.Add(Requirement);
    FOGSkillRuntimeState SkillState; SkillState.SkillId=Definition.SkillId;
    FOGSkillUserRuntimeState UserState;
    UserState.CurrentHp=FOGLargeNumber(100000000,MIN_int32);
    UserState.MaxHp=FOGLargeNumber(100000000,MAX_int32);
    TestFalse(TEXT("Tiny nonzero HP does not become full health through signed wrap"),
        FOGSkillReadiness::Evaluate(Definition,SkillState,UserState).bReady);
    Definition.Requirements[0].Kind=EOGReadinessRequirementKind::HpAtMostBps;
    Definition.Requirements[0].IntegerOperand=0;
    TestTrue(TEXT("Tiny HP preserves the existing whole basis-point zero result"),
        FOGSkillReadiness::Evaluate(Definition,SkillState,UserState).bReady);
    Definition.Requirements[0].Kind=EOGReadinessRequirementKind::HpAtLeastBps;
    Definition.Requirements[0].IntegerOperand=5000;
    UserState.CurrentHp=FOGLargeNumber::FromInt64(50); UserState.MaxHp=FOGLargeNumber::FromInt64(100);
    TestTrue(TEXT("Ordinary half-health boundary remains inclusive"),
        FOGSkillReadiness::Evaluate(Definition,SkillState,UserState).bReady);
    return true;
}

#endif
