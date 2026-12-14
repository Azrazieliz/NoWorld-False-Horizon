#include "World/OGStartingRegionPresentation.h"
#include "GameFramework/PlayerController.h"
#include "Runtime/OGSemanticAudioRuntime.h"
#include "UI/OGMobileSettingsOverlay.h"
#include "UI/OGGate12NativeOpeningWidget.h"
#include "UI/OGGate12NativeRulerWidget.h"
#include "UI/OGNativePresentationBackdrop.h"
#include "UI/OGNativeWorldHistoryWidget.h"

FOGSemanticCaptionProjection UOGGate12NativeOpeningWidget::ReadTitleCaption() const
{
    if (PresentationBackdrop && IsInViewport() && IsVisible() && !bWorldOptions &&
        Page!=TEXT("confirm_clear") && Page!=TEXT("confirm_terminal")) return PresentationBackdrop->ReadCaption();
    return {};
}

FOGSemanticCaptionProjection UOGGate12NativeRulerWidget::ReadLobbyCaption() const
{
    if (HomeScene && IsInViewport() && IsVisible() && !HasAcquisitionOverlay()) return HomeScene->ReadCaption();
    return {};
}

bool AOGWorldPresentationHud::SynchronizeMobileSettingsOverlay(const AOGWorldPrototypeCharacter* Character,
    bool bShowSettingsShortcut,bool bTitleCaption)
{
    if (HasPlayerHistory())
    {
        if (MobileSettingsOverlay && MobileSettingsOverlay->IsInViewport()) MobileSettingsOverlay->RemoveFromParent();
        return false;
    }
    FOGSemanticCaptionProjection Caption;
    if (bTitleCaption && Gate12NativeOpeningWidget && (!NativeWorldHistoryWidget || !NativeWorldHistoryWidget->IsInViewport()))
        Caption=Gate12NativeOpeningWidget->ReadTitleCaption();
    if (!bTitleCaption && Character)
    {
        // Only the possessed player's caption bus or the visible lobby may
        // supply text. Never enumerate remote speakers or hidden actors.
        if (const auto* Audio=Character->FindComponentByClass<UOGSemanticAudioRuntime>())
            Caption=Audio->GetCurrentCaption();
        if (!Caption.bVisible && bShowSettingsShortcut && Gate12NativeRulerWidget)
            Caption=Gate12NativeRulerWidget->ReadLobbyCaption();
    }

    // A hit-transparent, empty SafeZone remains the canvas layout witness when
    // captions stop. Do not mount/unmount or move controls when speech changes.
    const bool bMeasureField=!bTitleCaption && !bInteractionMenuOpen && FoundationSurface==TEXT("world");
    if ((!bShowSettingsShortcut && !Caption.bVisible && !bMeasureField) || !PlayerOwner || !PlayerOwner->IsLocalController() || !PlayerOwner->GetLocalPlayer())
    {
        if (MobileSettingsOverlay && MobileSettingsOverlay->IsInViewport())
            MobileSettingsOverlay->RemoveFromParent();
        return false;
    }

    if (!MobileSettingsOverlay)
        MobileSettingsOverlay = CreateWidget<UOGMobileSettingsOverlay>(PlayerOwner, UOGMobileSettingsOverlay::StaticClass());
    if (!MobileSettingsOverlay) return false;

    MobileSettingsOverlay->UpdatePresentation(bShowSettingsShortcut, Caption,bTitleCaption);
    if (!MobileSettingsOverlay->IsInViewport()) MobileSettingsOverlay->AddToViewport(200);
    return MobileSettingsOverlay->IsInViewport();
}

