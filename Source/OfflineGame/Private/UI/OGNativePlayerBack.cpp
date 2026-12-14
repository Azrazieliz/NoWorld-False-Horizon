#include "World/OGStartingRegionPresentation.h"

#include "GameFramework/PlayerController.h"
#include "UI/OGGate12NativeOpeningWidget.h"
#include "UI/OGGate12NativeRulerWidget.h"
#include "UI/OGNativeBattleWidget.h"
#include "UI/OGNativeCombatHistoryWidget.h"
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
    if (HasTargetInspection()) { DismissTargetInspection(); return; }
    if (CancelFieldReview()) return;
    if (BackFromPlayerHistory()) return;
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
    if (Character.IsFoundationPauseMenuOpen() && CloseFieldPoses()) return;
    if (bDiagnosticMenuOpen)
    {
        NotifyHitBoxClick(TEXT("OG.Diagnostics.Close"));
        return;
    }
    if (NativeBattleWidget && NativeBattleWidget->IsForCharacter(&Character) &&
        NativeBattleWidget->TryDismissInspection()) return;
    Character.SetFoundationPauseMenuOpen(!Character.IsFoundationPauseMenuOpen());
}


bool AOGWorldPresentationHud::HasPlayerHistory() const
{
    return bOpeningPlayerHistory || (NativeWorldHistoryWidget && NativeWorldHistoryWidget->IsInViewport()) ||
        (PlayerCombatHistory.IsValid() && PlayerCombatHistory->IsInViewport());
}

bool AOGWorldPresentationHud::BackFromPlayerHistory()
{
    if (bOpeningPlayerHistory) return true;
    if (auto* Active=PlayerCombatHistory.Get(); Active && Active->IsInViewport())
    { Active->NavigateBack(); return true; }
    if (NativeWorldHistoryWidget && NativeWorldHistoryWidget->IsInViewport())
    { NativeWorldHistoryWidget->HandleBack(); return true; }
    return false;
}

void AOGWorldPresentationHud::ClosePlayerHistory()
{
    HistoryReturnFocus.Reset();
    if (auto* Active=PlayerCombatHistory.Get(); Active && Active->IsInViewport()) Active->Close();
    PlayerCombatHistory.Reset();
    if (NativeWorldHistoryWidget) NativeWorldHistoryWidget->RemoveFromParent();
    NativeWorldHistoryWidget=nullptr;
}

void AOGWorldPresentationHud::RestoreHistoryFocus()
{
    if (HasPlayerHistory()) return;
    auto* Parent=HistoryReturnFocus.Get();
    HistoryReturnFocus.Reset();
    if (!Parent || !PlayerOwner || !Parent->IsInViewport() || !Parent->IsVisible() ||
        Parent->GetOwningPlayer()!=PlayerOwner || Parent->HasFocusedDescendants()) return;
    if ((FoundationSurface==TEXT("opening") && Parent==Gate12NativeOpeningWidget.Get()) ||
        (FoundationSurface==TEXT("ruler") && Parent==Gate12NativeRulerWidget.Get()))
        Parent->SetUserFocus(PlayerOwner);
}

void UOGGate12NativeRulerWidget::ShowHistoryUnavailable()
{
    PlayerActionContext=TEXT("history");
    LastUiError=TEXT("The requested historical reader could not be opened.");
    BuildCurrentPage();
}

bool AOGWorldPresentationHud::OpenPlayerHistory(bool bCombat,const FOGEntityId& Battle)
{
    if (!PlayerOwner || !PlayerOwner->IsLocalController() || HasPlayerHistory() ||
        (PlayerVoicePanel.IsValid() && PlayerVoicePanel->IsInViewport()) ||
        (NativeRecoveryWidget && NativeRecoveryWidget->IsInViewport()) || bTerminalTransitionBusy) return false;
    const bool bTitle=FoundationSurface==TEXT("opening");
    if (bTitle)
    {
        if (bCombat || OpeningPage==TEXT("confirm_clear") || OpeningPage==TEXT("confirm_terminal")) return false;
    }
    else if (FoundationSurface!=TEXT("ruler") || !Gate12NativeRulerWidget ||
        !Gate12NativeRulerWidget->IsInViewport() || Gate12NativeRulerWidget->HasAcquisitionOverlay()) return false;
    TGuardValue<bool> InFlight(bOpeningPlayerHistory,true);
    if (bTitle) HistoryReturnFocus=Gate12NativeOpeningWidget.Get();
    else HistoryReturnFocus=Gate12NativeRulerWidget.Get();
    SynchronizeMobileSettingsOverlay(nullptr,false);
    SynchronizeUrgentReportOverlay(false);
    if (bCombat)
    {
        auto* Reader=CreateWidget<UOGNativeCombatHistoryWidget>(PlayerOwner,UOGNativeCombatHistoryWidget::StaticClass());
        if (Reader)
        {
            PlayerCombatHistory=Reader;
            Reader->AddToViewport(90);
            Reader->Open(Battle);
            if (Reader->IsInViewport()) return true;
        }
    }
    else
    {
        NativeWorldHistoryWidget=CreateWidget<UOGNativeWorldHistoryWidget>(PlayerOwner,UOGNativeWorldHistoryWidget::StaticClass());
        if (NativeWorldHistoryWidget)
        {
            NativeWorldHistoryWidget->AddToViewport(90);
            NativeWorldHistoryWidget->Open();
            if (NativeWorldHistoryWidget->IsInViewport()) return true;
        }
    }
    if (!bTitle && Gate12NativeRulerWidget) Gate12NativeRulerWidget->ShowHistoryUnavailable();
    return false;
}
