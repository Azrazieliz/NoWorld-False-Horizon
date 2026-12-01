#include "World/OGStartingRegionPresentation.h"
#include "GameFramework/PlayerController.h"
#include "Runtime/OGSemanticAudioRuntime.h"
#include "UI/OGMobileSettingsOverlay.h"

bool AOGWorldPresentationHud::SynchronizeMobileSettingsOverlay(const AOGWorldPrototypeCharacter* Character,
    bool bShowSettingsShortcut)
{
    FOGSemanticCaptionProjection Caption;
    if (Character)
        if (const auto* Audio = Character->FindComponentByClass<UOGSemanticAudioRuntime>())
            Caption = Audio->GetCurrentCaption();

    if ((!bShowSettingsShortcut && !Caption.bVisible) || !PlayerOwner || !PlayerOwner->IsLocalController() || !PlayerOwner->GetLocalPlayer())
    {
        if (MobileSettingsOverlay && MobileSettingsOverlay->IsInViewport())
            MobileSettingsOverlay->RemoveFromParent();
        return false;
    }

    if (!MobileSettingsOverlay)
        MobileSettingsOverlay = CreateWidget<UOGMobileSettingsOverlay>(PlayerOwner, UOGMobileSettingsOverlay::StaticClass());
    if (!MobileSettingsOverlay) return false;

    MobileSettingsOverlay->UpdatePresentation(bShowSettingsShortcut, Caption);
    if (!MobileSettingsOverlay->IsInViewport()) MobileSettingsOverlay->AddToViewport(200);
    return MobileSettingsOverlay->IsInViewport();
}

