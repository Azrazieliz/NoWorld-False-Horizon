#include "World/OGStartingRegionPresentation.h"
#include "World/OGExistentialContinuity.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGGate12LocalRulerBootstrap.h"
#include "Persistence/OGOpeningResumeValidation.h"
#include "Persistence/OGRecoveryCatalogService.h"
#include "Persistence/OGWorldStore.h"
#include "Engine/GameInstance.h"
#include "GameFramework/PlayerController.h"
#include "UI/OGGate12NativeRulerWidget.h"
#include "UI/OGNativeWorldRecoveryWidget.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Paths.h"

void AOGWorldPresentationHud::SuspendPlayerControls()
{
    InvalidateSaveReviews();
    CancelFieldReview();
    FieldVitals.Reset();
    const bool bHadInspection=bTargetOwnsInput;
    DismissTargetInspection(nullptr,false);
    if (bHadInspection && PlayerOwner && FoundationSurface==TEXT("world") && !bInteractionMenuOpen)
        PlayerOwner->SetInputMode(FInputModeGameOnly());
    PressedWorldControls.Reset();
    PresentedFieldPawn.Reset();
    PresentedContextPawn.Reset();
    PresentedPartyPawn.Reset();
    PresentedTargetActor.Reset();
    if (auto* Pawn=PlayerOwner?Cast<AOGWorldPrototypeCharacter>(PlayerOwner->GetPawn()):nullptr)
    {
        Pawn->InvalidateTargetObservations();
        Pawn->CancelSuspendedWorldInput();
    }
}

void AOGWorldPresentationHud::ObserveSaveReviews()
{
    if (!ReviewBackgroundHandle.IsValid())
    {
        ReviewBackgroundHandle=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(
            this,&AOGWorldPresentationHud::SuspendPlayerControls);
        ReviewDeactivateHandle=FCoreDelegates::ApplicationWillDeactivateDelegate.AddUObject(
            this,&AOGWorldPresentationHud::SuspendPlayerControls);
    }
    auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    if (ReviewCore.Get()==Core) return;
    if (auto* Old=ReviewCore.Get()) Old->OnCanonicalRuntimeReleasing.Remove(ReviewReleaseHandle);
    InvalidateSaveReviews();
    ReviewCore=Core;
    if (Core) ReviewReleaseHandle=Core->OnCanonicalRuntimeReleasing.AddUObject(
        this,&AOGWorldPresentationHud::SuspendPlayerControls);
}

void AOGWorldPresentationHud::ReleaseSaveReviews()
{
    ClosePlayerHistory();
    SynchronizeNativeWorldRecovery(false);
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(ReviewBackgroundHandle);
    FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(ReviewDeactivateHandle);
    ReviewBackgroundHandle.Reset();
    ReviewDeactivateHandle.Reset();
    if (auto* Core=ReviewCore.Get()) Core->OnCanonicalRuntimeReleasing.Remove(ReviewReleaseHandle);
    ReviewReleaseHandle.Reset();
    ReviewCore.Reset();
    InvalidateSaveReviews();
}

void AOGWorldPresentationHud::ForgetRestoreConfirmation()
{
    PendingBackupRestoreId.Reset();
    PendingBackupRestorePath.Reset();
    PendingBackupRestoreHash.Reset();
    PendingPickedImportHash.Reset();
}

void AOGWorldPresentationHud::InvalidateSaveReviews()
{
    ForgetRestoreConfirmation();
    if (NativeRecoveryWidget) NativeRecoveryWidget->InvalidateReview();
    ReviewedClearRuler={};
    if (OpeningPage==TEXT("confirm_clear") || OpeningPage==TEXT("confirm_terminal"))
    {
        OpeningPage=TEXT("main");
        LastNativeOpeningRefreshAtSeconds=-1000.0;
        FoundationStatusMessage.Reset();
    }
}

bool AOGWorldPresentationHud::ReadClearSubject(FOGEntityId& Ruler) const
{
    Ruler={};
    if (FoundationSurface!=TEXT("opening") || bTerminalLife || bTerminalTransitionBusy) return false;
    auto* Game=GetGameInstance();
    const auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Core || Core!=ReviewCore.Get() || !Core->IsCoreReady() ||
        !Session || !Session->IsBoundToStoredRuler()) return false;
    const FString Db=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("OfflineGame"),TEXT("WorldState.db"));
    auto* Store=Core->GetWorldStore();
    if (FOGRecoveryCatalogService::HasInterruptedWorldImport(Db) ||
        !FOGOpeningResumeValidation::HasLiveReadableWorld(Store,Db,true)) return false;
    FOGExistentialContinuityView Life;
    FString Error;
    bool Found=false;
    // A concluded life can only use the terminal-history transition. Never
    // grant Clear on file presence, an unbound profile, or a stale session.
    return FOGGate12LocalRulerBootstrap::TryLoad(*Store,Found,Ruler,Error) && Found && Ruler.IsValid() &&
        Ruler==Session->BoundRulerId && Core->ReadLocalContinuity(Life,Error) &&
        Life.bWorldMayContinue && !Life.bMayInitiateNewWorld && !Life.TerminalReceipt.IsValid();
}

bool AOGWorldPresentationHud::ShowNativeRecoveryFromRuler()
{
    if (FoundationSurface!=TEXT("ruler") || !Gate12NativeRulerWidget ||
        !Gate12NativeRulerWidget->IsInViewport() || bInteractionMenuOpen || bTerminalTransitionBusy) return false;
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (Session && Session->IsBoundToStoredRuler() &&
        Session->CurrentDestination!=EOGRulerPrimaryDestination::Records) return false;
    InvalidateSaveReviews();
    bRecoveryFromRuler=true;
    RecoveryBackupPage=0;
    OpeningPage=TEXT("recover");
    RulerDestination=TEXT("records");
    RecordsDestination=TEXT("recovery");
    FoundationStatusMessage.Reset();
    SynchronizeGate12NativeRulerUMG(false);
    return true;
}

bool AOGWorldPresentationHud::SynchronizeNativeWorldRecovery(bool bShow)
{
    if (!bShow)
    {
        if (NativeRecoveryWidget)
        {
            ForgetRestoreConfirmation();
            NativeRecoveryWidget->Command.Unbind();
            NativeRecoveryWidget->RemoveFromParent();
            NativeRecoveryWidget=nullptr;
        }
        return false;
    }
    if (!PlayerOwner || !PlayerOwner->IsLocalController() || !PlayerOwner->GetLocalPlayer() || !GetWorld()) return false;
    if (NativeRecoveryWidget && NativeRecoveryWidget->IsInViewport()) return true;
    ForgetRestoreConfirmation();
    NativeRecoveryWidget=CreateWidget<UOGNativeWorldRecoveryWidget>(PlayerOwner,UOGNativeWorldRecoveryWidget::StaticClass());
    if (!NativeRecoveryWidget) return false;
    NativeRecoveryWidget->Command.BindUObject(this,&AOGWorldPresentationHud::HandleNativeRecoveryIntent);
    NativeRecoveryWidget->AddToViewport(85);
    NativeRecoveryWidget->Open(bRecoveryFromRuler,OpeningPage==TEXT("import"));
    return NativeRecoveryWidget && NativeRecoveryWidget->IsInViewport();
}
