#include "World/OGStartingRegionPresentation.h"
#include "World/OGExistentialContinuity.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGNativeWorldHistoryWidget.h"
#include "UI/OGGate12NativeRulerWidget.h"
#include "UI/OGNativeUiStyle.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineSettings/GameMapsSettings.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/PackageName.h"

void AOGWorldPresentationHud::RefreshLifeContinuity()
{
    if (!GetWorld() || bTerminalTransitionBusy) return;
    const double Now=GetWorld()->GetRealTimeSeconds();
    if (LastLifeContinuityPoll>=0 && Now-LastLifeContinuityPoll<.75) return;
    LastLifeContinuityPoll=Now;
    auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    FOGExistentialContinuityView View; FString Error;
    if (!Core || !Core->ReadLocalContinuity(View,Error))
    { bTerminalLife=false; CurrentTerminalReceipt={}; LocalContinuityDescription=FText::GetEmpty(); return; }
    bTerminalLife=View.bMayInitiateNewWorld && !View.bWorldMayContinue && View.TerminalReceipt.IsValid();
    CurrentTerminalReceipt=bTerminalLife?View.TerminalReceipt:FOGEntityId();
    LocalContinuityDescription=View.Status==TEXT("alive")?FText::GetEmpty():View.Description;
    if (bTerminalLife && ObservedTerminalReceipt!=CurrentTerminalReceipt)
    {
        ObservedTerminalReceipt=CurrentTerminalReceipt; OpeningPage=TEXT("main");
        LifeTransitionFeedback.Reset();
        // A genuine terminal consequence ends direct control; ordinary defeat,
        // incapacity and recoverable death never take this route.
        SetFoundationSurface(TEXT("opening")); LastNativeOpeningRefreshAtSeconds=-1000.0;
    }
}
bool AOGWorldPresentationHud::HandleLifeOpeningAction(FName Action)
{
    if (Action!=TEXT("OG.Opening.Histories") && Action!=TEXT("OG.Opening.TerminalNew") &&
        Action!=TEXT("OG.Opening.TerminalCancel") && Action!=TEXT("OG.Opening.TerminalConfirm") &&
        Action!=TEXT("OG.Opening.TerminalRecords")) return false;
    if (bTerminalTransitionBusy || FoundationSurface!=TEXT("opening")) return true;
    if (Action==TEXT("OG.Opening.Histories"))
    {
        if (NativeWorldHistoryWidget) NativeWorldHistoryWidget->RemoveFromParent();
        NativeWorldHistoryWidget=CreateWidget<UOGNativeWorldHistoryWidget>(PlayerOwner,UOGNativeWorldHistoryWidget::StaticClass());
        if (NativeWorldHistoryWidget) { NativeWorldHistoryWidget->AddToViewport(90); NativeWorldHistoryWidget->Open(); }
        return true;
    }
    if (Action==TEXT("OG.Opening.TerminalCancel"))
    { OpeningPage=TEXT("main"); LifeTransitionFeedback.Reset(); return true; }
    auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    FOGExistentialContinuityView View; FString Error;
    if (!Core || !Core->ReadLocalContinuity(View,Error) || !View.bMayInitiateNewWorld ||
        View.bWorldMayContinue || !View.TerminalReceipt.IsValid())
    {
        OpeningPage=TEXT("main"); LifeTransitionFeedback=TEXT("This life's current state must be recovered before a new World can begin.");
        if (!Error.IsEmpty()) FOGNativeUiStyle::ActionFailure(TEXT("recovery"),Error);
        LastLifeContinuityPoll=-1; return true;
    }
    if (Action==TEXT("OG.Opening.TerminalNew"))
    { CurrentTerminalReceipt=View.TerminalReceipt; OpeningPage=TEXT("confirm_terminal"); LifeTransitionFeedback.Reset(); return true; }
    if (Action==TEXT("OG.Opening.TerminalRecords"))
    {
        auto* Session=GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>();
        if (Session && (!Session->IsBoundToStoredRuler()?Session->TryRestoreLocalRuler(Error):true) &&
            Session->Navigate(EOGRulerPrimaryDestination::Records,Error))
        {
            OpeningPage=TEXT("main"); RulerDestination=TEXT("records"); RecordsDestination=TEXT("chronicle");
            SetFoundationSurface(TEXT("ruler"));
            if (Gate12NativeRulerWidget) Gate12NativeRulerWidget->RefreshFromCanonical();
        }
        else LifeTransitionFeedback=FOGNativeUiStyle::ActionFailure(TEXT("recovery"),Error).ToString();
        return true;
    }
    if (Action==TEXT("OG.Opening.TerminalConfirm") && OpeningPage==TEXT("confirm_terminal") &&
        CurrentTerminalReceipt==View.TerminalReceipt)
    {
        TGuardValue<bool> Guard(bTerminalTransitionBusy,true); FString Archive; bool Retired=false;
        if (Core->StartWorldAfterTerminal(CurrentTerminalReceipt,Archive,Error,&Retired))
        {
            const FString Package=FPackageName::ObjectPathToPackageName(UGameMapsSettings::GetGameDefaultMap());
            if (FPackageName::IsValidLongPackageName(Package)) UGameplayStatics::OpenLevel(this,FName(*Package));
            else LifeTransitionFeedback=TEXT("The concluded World is preserved. Restart the application to enter the new World.");
        }
        else
        {
            FOGNativeUiStyle::ActionFailure(TEXT("recovery"),Error);
            LifeTransitionFeedback=Retired?TEXT("The concluded World is preserved. Open Recovery before continuing the new World."):
                TEXT("The new World could not begin. Your existing World and available recovery copies have been retained.");
        }
        OpeningPage=TEXT("main"); LastLifeContinuityPoll=-1;
    }
    return true;
}
