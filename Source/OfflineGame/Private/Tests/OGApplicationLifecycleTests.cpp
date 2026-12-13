#include "Runtime/OGApplicationLifecycleState.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGApplicationSuspensionReasonsTest,
    "OfflineGame.Runtime.Lifecycle.IndependentSuspensionReasons",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOGApplicationSuspensionReasonsTest::RunTest(const FString& Parameters)
{
    using R = EOGApplicationSuspensionReason;
    FOGApplicationLifecycleState State;
    TestFalse(TEXT("Initially active"),State.IsSuspended());
    TestFalse(TEXT("Unmatched foreground does not resume"),State.Leave(R::Background));
    TestTrue(TEXT("First deactivation checkpoints"),State.Enter(R::Deactivated));
    TestFalse(TEXT("Duplicate deactivation is idempotent"),State.Enter(R::Deactivated));
    TestFalse(TEXT("Background shares inactive interval"),State.Enter(R::Background));
    TestFalse(TEXT("Foreground while inactive cannot resume"),State.Leave(R::Background));
    TestTrue(TEXT("Remains inactive"),State.IsSuspended());
    TestTrue(TEXT("Last matching reactivation resumes once"),State.Leave(R::Deactivated));
    TestFalse(TEXT("Duplicate resume is inert"),State.Leave(R::Deactivated));
    TestTrue(TEXT("Background alone can suspend"),State.Enter(R::Background));
    TestFalse(TEXT("Deactivation shares interval"),State.Enter(R::Deactivated));
    TestFalse(TEXT("Reactivation while backgrounded is not resume"),State.Leave(R::Deactivated));
    TestTrue(TEXT("Remains backgrounded"),State.IsSuspended());
    TestTrue(TEXT("Final foreground resumes"),State.Leave(R::Background));
    TestFalse(TEXT("Both reasons clear"),State.IsSuspended());
    return true;
}
#endif
