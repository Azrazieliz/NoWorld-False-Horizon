#include "World/OGStartingRegionPresentation.h"
#include "GameFramework/PlayerController.h"
#include "Runtime/OGImmersivePresentationSubsystem.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGSemanticAudioRuntime.h"
#include "UI/OGMobileSettingsOverlay.h"

bool AOGWorldPresentationHud::SynchronizeMobileSettingsOverlay(const AOGWorldPrototypeCharacter* Character,
    bool bShowSettingsShortcut)
{
    FOGSemanticCaptionProjection Caption;
    if (Character)
        if (const auto* Audio = Character->FindComponentByClass<UOGSemanticAudioRuntime>())
            Caption = Audio->GetCurrentCaption();

    if (Character)
        if (const auto* VR = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOGImmersivePresentationSubsystem>() : nullptr;
            VR && VR->IsImmersive()) bShowSettingsShortcut = true;

    if ((!bShowSettingsShortcut && !Caption.bVisible) || !PlayerOwner || !PlayerOwner->IsLocalController() || !PlayerOwner->GetLocalPlayer())
    {
        DismissNativeWidget(MobileSettingsOverlay);
        return false;
    }

    if (!MobileSettingsOverlay)
        MobileSettingsOverlay = CreateWidget<UOGMobileSettingsOverlay>(PlayerOwner, UOGMobileSettingsOverlay::StaticClass());
    if (!MobileSettingsOverlay) return false;

    MobileSettingsOverlay->UpdatePresentation(bShowSettingsShortcut, Caption);
    PresentNativeWidget(MobileSettingsOverlay, 200);
    return IsNativeWidgetPresented(MobileSettingsOverlay);
}

