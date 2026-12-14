#include "World/OGStartingRegionPresentation.h"

#include "GameFramework/PlayerController.h"
#include "UI/OGGate12NativeOpeningWidget.h"
#include "UI/OGGate12NativeRulerWidget.h"
#include "UI/OGNativeBattleWidget.h"
#include "UI/OGNativeInteractionWidget.h"
#include "UI/OGNativeVoiceLanguageWidget.h"
#include "UI/OGNativeWorldHistoryWidget.h"
#include "UI/OGNativeWorldRecoveryWidget.h"

// This is the viewport fallback only. Focused Slate owners stop routing at
// their own layer, so a single hardware press never means "cancel, then leave".
void AOGWorldPresentationHud::RoutePlayerBack(AOGWorldPrototypeCharacter& Character)
{
    if (!PlayerOwner || PlayerOwner->GetPawn()!=&Character || bTerminalTransitionBusy) return;
    if (auto* Panel=PlayerVoicePanel.Get(); Panel && Panel->IsInViewport())
    {
        Panel->RemoveFromParent();
        PlayerVoicePanel.Reset();
        return;
    }
    if (NativeWorldHistoryWidget && NativeWorldHistoryWidget->IsInViewport())
    {
        NativeWorldHistoryWidget->HandleBack();
        return;
    }
    if (NativeRecoveryWidget && NativeRecoveryWidget->IsInViewport())
    {
        NativeRecoveryWidget->HandleBack();
        return;
    }
    if (Character.IsFoundationSettingsOpen())
    {
        NotifyHitBoxClick(TEXT("OG.Settings.Toggle"));
        return;
    }
    if (NativeInteractionWidget && NativeInteractionWidget->IsInViewport() && NativeInteractionWidget->IsVisible())
    {
        // The actual host decides whether it can be suspended safely.
        NativeInteractionWidget->Activate(TEXT("screen_close"));
        return;
    }
    if (FoundationSurface==TEXT("opening"))
    {
        if (Gate12NativeOpeningWidget && Gate12NativeOpeningWidget->IsInViewport())
            Gate12NativeOpeningWidget->HandleBack();
        else if (OpeningPage==TEXT("confirm_clear"))
            OnGate12NativeOpeningAction(TEXT("OG.Opening.ClearCancel"));
        else if (OpeningPage==TEXT("confirm_terminal"))
            OnGate12NativeOpeningAction(TEXT("OG.Opening.TerminalCancel"));
        return;
    }
    if (FoundationSurface==TEXT("ruler"))
    {
        if (RulerDestination==TEXT("records") && RecordsDestination==TEXT("recovery") &&
            (OpeningPage==TEXT("recover") || OpeningPage==TEXT("import")))
        {
            const bool bReview=!PendingBackupRestoreHash.IsEmpty() || !PendingPickedImportHash.IsEmpty();
            NotifyHitBoxClick(bReview?TEXT("OG.Recovery.CancelReview"):TEXT("OG.Recovery.BackToOpening"));
        }
        else if (Gate12NativeRulerWidget && Gate12NativeRulerWidget->IsInViewport())
            Gate12NativeRulerWidget->HandleBack();
        else if (!GachaOverlay.IsNone())
            NotifyHitBoxClick(TEXT("OG.Presentation.Close"));
        return;
    }
    if (FoundationSurface!=TEXT("world") || bInteractionMenuOpen) return;
    if (bDiagnosticMenuOpen)
    {
        NotifyHitBoxClick(TEXT("OG.Diagnostics.Close"));
        return;
    }
    if (NativeBattleWidget && NativeBattleWidget->IsForCharacter(&Character) &&
        NativeBattleWidget->TryDismissInspection()) return;
    Character.SetFoundationPauseMenuOpen(!Character.IsFoundationPauseMenuOpen());
}
