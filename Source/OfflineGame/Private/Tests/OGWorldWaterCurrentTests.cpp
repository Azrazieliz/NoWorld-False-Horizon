#include "World/OGWorldModeInterfaces.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include <limits>

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGWorldWaterCurrentTest,"OfflineGame.World.Environment.SourceCurrentForce",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOGWorldWaterCurrentTest::RunTest(const FString& Parameters)
{
    FOGWorldWaterState Water;
    FVector Force;
    TestTrue(TEXT("Legacy no-response water remains inert"),Water.TryCurrentForce(FVector(30,0,0),100,Force) && Force.IsZero());
    Water.CurrentWorldCentimetersPerSecond=FVector(100,50,0); Water.CurrentResponsePerSecond=2;
    TestTrue(TEXT("Source velocity, body mass and response determine force"),
        Water.TryCurrentForce(FVector(40,25,0),10,Force) && Force.Equals(FVector(1200,500,0)));
    TestTrue(TEXT("Moving with water has no relative force"),
        Water.TryCurrentForce(Water.CurrentWorldCentimetersPerSecond,100,Force) && Force.IsZero());
    TestTrue(TEXT("Opposes faster body rather than inventing extra velocity"),
        Water.TryCurrentForce(FVector(200,50,0),10,Force) && Force.Equals(FVector(-2000,0,0)));
    Water.CurrentResponsePerSecond=-1;
    TestFalse(TEXT("Reject invalid response"),Water.TryCurrentForce(FVector::ZeroVector,10,Force));
    Water.CurrentResponsePerSecond=std::numeric_limits<double>::infinity();
    TestFalse(TEXT("Reject nonfinite response"),Water.TryCurrentForce(FVector::ZeroVector,10,Force));
    return true;
}
#endif
