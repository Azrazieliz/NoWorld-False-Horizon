#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeCombatField.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGExceptionalGuardAndSteeringTest,
    "OfflineGame.Combat.Exceptional.GuardedNativeWitnessAndSteering",
    EAutomationTestFlags::ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGExceptionalGuardAndSteeringTest::RunTest(const FString& Parameters)
{
    FOGTurnBattle Battle;
    FOGCombatUnitState Source,Target;
    FOGNativeConditionNode Mode; Mode.Kind=EOGNativeConditionKind::WorldMode;
    FOGNativeConditionNode Missing; Missing.Kind=EOGNativeConditionKind::Resource;
    Missing.ContentId=FOGContentId(TEXT("resource:guarded_witness"));
    FOGNativeConditionNode Root; Root.Kind=EOGNativeConditionKind::All; Root.Children={0,1};
    FOGNativeMechanicalCondition Condition; Condition.Nodes={Mode,Missing,Root};
    FString Error; bool Pass=true;
    // The default battle mode is Turn. No resource may be read beyond a false
    // mode guard, and a required missing resource must still fail closed.
    TestTrue(TEXT("A false guard requires no unrelated resource authority"),
        Battle.EvaluateNativeMechanicalCondition(Condition,Source,Target,Pass,Error));
    TestFalse(TEXT("False guard remains false"),Pass);
    Condition.Nodes[0].Kind=EOGNativeConditionKind::TurnMode;
    Error.Reset();
    TestFalse(TEXT("A reached missing resource is not guessed"),
        Battle.EvaluateNativeMechanicalCondition(Condition,Source,Target,Pass,Error));

    FVector Velocity(100,0,0);
    Error.Reset();
    TestTrue(TEXT("Steering changes the actual velocity"),
        FOGNativeCombatFieldSpecification::ApplyProjectileSteering(FVector(0,90,0),0.5,Velocity,Error));
    TestTrue(TEXT("Half-second steering turns by 45 degrees"),Velocity.GetSafeNormal().Equals(FVector(1,1,0).GetSafeNormal(),0.0001));
    TestTrue(TEXT("Steering preserves speed"),FMath::IsNearlyEqual(Velocity.Size(),100.0,0.0001));
    const FVector Before=Velocity;
    TestTrue(TEXT("Zero combined direction rate leaves flight unchanged"),
        FOGNativeCombatFieldSpecification::ApplyProjectileSteering(FVector::ZeroVector,1.0,Velocity,Error));
    TestTrue(TEXT("Cancelled field vectors do not alter the flight"),Velocity.Equals(Before));
    return true;
}
#endif
