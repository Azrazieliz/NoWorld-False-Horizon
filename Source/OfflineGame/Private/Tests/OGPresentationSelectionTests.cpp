#include "Runtime/OGPresentationSelection.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGPresentationSelectionTest,
    "OfflineGame.Presentation.VRAndFlatSelection",
    EAutomationTestFlags::ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGPresentationSelectionTest::RunTest(const FString& Parameters)
{
    FOGPresentationSelection Selection;
    TestTrue(TEXT("Flat phone startup"), Selection.GetPresentationMode() == EOGPresentationMode::Flat);
    TestTrue(TEXT("Ruler startup"), Selection.GetGameplayMode() == EOGGameplayMode::Ruler);
    TestFalse(TEXT("Reject VR without ready runtime"), Selection.TrySelectPresentation(EOGPresentationMode::ImmersiveVR, false, true));
    TestFalse(TEXT("Reject unsafe switch"), Selection.TrySelectPresentation(EOGPresentationMode::ImmersiveVR, true, false));
    TestTrue(TEXT("Enter immersive Ruler"), Selection.TrySelectPresentation(EOGPresentationMode::ImmersiveVR, true, true));
    TestFalse(TEXT("Reject unsafe gameplay transition"), Selection.TrySelectGameplayMode(EOGGameplayMode::World, false));
    TestTrue(TEXT("Enter immersive World"), Selection.TrySelectGameplayMode(EOGGameplayMode::World, true));
    TestTrue(TEXT("Gameplay transition preserves VR"), Selection.GetPresentationMode() == EOGPresentationMode::ImmersiveVR);
    Selection.OnXRSessionLost();
    TestTrue(TEXT("Session loss resets presentation selection"), Selection.GetPresentationMode() == EOGPresentationMode::Flat);
    TestTrue(TEXT("Session loss preserves gameplay mode"), Selection.GetGameplayMode() == EOGGameplayMode::World);
    TestTrue(TEXT("Reenter VR when ready"), Selection.TrySelectPresentation(EOGPresentationMode::ImmersiveVR, true, true));
    TestTrue(TEXT("Explicit exit to flat"), Selection.TrySelectPresentation(EOGPresentationMode::Flat, false, true));
    return true;
}
#endif
