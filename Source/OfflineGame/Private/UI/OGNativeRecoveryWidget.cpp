#include "UI/OGNativeRecoveryWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Persistence/OGRecoveryCatalogService.h"
#include "Runtime/OGAndroidBackupDocumentBridge.h"
#include "Styling/CoreStyle.h"
#include "UI/OGUiViewModelService.h"
#include "World/OGStartingRegionPresentation.h"

namespace
{
FString RecoveryCatalogPath()
{
    return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("OfflineGame"), TEXT("RecoveryCatalog.json"));
}
}

void UOGNativeRecoveryButton::Invoke()
{
    if (Screen) Screen->Activate(Command);
}

UOGNativeRecoveryButton* UOGNativeRecoveryWidget::AddAction(UVerticalBox& Panel, const FString& Label,
    FName Command, UTextBlock** OutLabel)
{
    auto* Button = WidgetTree->ConstructWidget<UOGNativeRecoveryButton>();
    Button->Screen = this;
    Button->Command = Command;
    Button->OnClicked.AddDynamic(Button, &UOGNativeRecoveryButton::Invoke);
    auto* Text = WidgetTree->ConstructWidget<UTextBlock>();
    Text->SetText(FText::FromString(Label));
    Text->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), 23));
    Text->SetMargin(FMargin(14.f, 7.f));
    Text->SetAutoWrapText(true);
    Text->SetVisibility(ESlateVisibility::HitTestInvisible);
    Button->AddChild(Text);
    Panel.AddChildToVerticalBox(Button)->SetPadding(FMargin(0.f, 3.f));
    if (OutLabel) *OutLabel = Text;
    return Button;
}

void UOGNativeRecoveryWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    if (!WidgetTree) return;
    auto* Panel = WidgetTree->ConstructWidget<UBorder>();
    Panel->SetBrushColor(FLinearColor(.025f, .019f, .042f, .98f));
    Panel->SetPadding(FMargin(34.f));
    WidgetTree->RootWidget = Panel;
    auto* Scroll = WidgetTree->ConstructWidget<UScrollBox>();
    Panel->SetContent(Scroll);
    auto* Column = WidgetTree->ConstructWidget<UVerticalBox>();
    Scroll->AddChild(Column);

    auto Text = [&](const FString& Value, int32 PointSize)
    {
        auto* Label = WidgetTree->ConstructWidget<UTextBlock>();
        Label->SetText(FText::FromString(Value));
        Label->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), PointSize));
        Label->SetAutoWrapText(true);
        Column->AddChildToVerticalBox(Label)->SetPadding(FMargin(12.f, 7.f));
        return Label;
    };
    Text(TEXT("World backups"), 34);
    Status = Text(FString(), 22);
    Transfer = Text(FString(), 22);
    AddAction(*Column, TEXT("Back to opening"), TEXT("OG.Recovery.BackToOpening"));
    AddAction(*Column, TEXT("Create backup"), TEXT("OG.Recovery.CreateBackup"));
    AddAction(*Column, TEXT("Export current World"), TEXT("OG.Recovery.ExportCurrent"));
    AddAction(*Column, TEXT("Choose backup to import"), TEXT("OG.Recovery.PickImport"));
    UTextBlock* Label = nullptr;
    RestoreImport = AddAction(*Column, TEXT("Review selected backup"), TEXT("OG.Recovery.RestorePickedImport"), &Label);
    RestoreLabel = Label;
#if PLATFORM_ANDROID
    AddAction(*Column, TEXT("Choose automatic backup folder"), TEXT("OG.Recovery.ChooseFolder"));
#endif
    Backups = WidgetTree->ConstructWidget<UVerticalBox>();
    Column->AddChildToVerticalBox(Backups);
}

void UOGNativeRecoveryWidget::BindHud(AOGWorldPresentationHud* Hud)
{
    BoundHud = Hud;
    Refresh(true);
}

void UOGNativeRecoveryWidget::Activate(FName Command)
{
    if (auto* Hud = BoundHud.Get()) Hud->NotifyHitBoxClick(Command);
    Refresh(true);
}

void UOGNativeRecoveryWidget::NativeTick(const FGeometry& Geometry, float DeltaSeconds)
{
    Super::NativeTick(Geometry, DeltaSeconds);
    RefreshElapsed += DeltaSeconds;
    if (RefreshElapsed < .4f) return;
    RefreshElapsed = 0.f;
    Refresh(false);
}

void UOGNativeRecoveryWidget::Refresh(bool bCatalogChanged)
{
    const auto* Hud = BoundHud.Get();
    if (!Hud || !Status || !RestoreLabel || !RestoreImport || !Transfer) return;
    const FString Message = Hud->GetRecoveryStatus();
    const FText StatusText = FText::FromString(Message);
    if (!Status->GetText().EqualTo(StatusText)) Status->SetText(StatusText);
    Status->SetVisibility(Message.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);

    FString Detail;
    const FName TransferState = FOGAndroidBackupDocumentBridge::GetTransferState(Detail);
    const FText TransferText = FText::FromString(Detail);
    if (!Transfer->GetText().EqualTo(TransferText)) Transfer->SetText(TransferText);
    Transfer->SetVisibility(Detail.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
    RestoreImport->SetIsEnabled(TransferState == TEXT("imported"));
    RestoreLabel->SetText(FText::FromString(Hud->IsImportedBackupAwaitingConfirmation() ?
        TEXT("Confirm restore selected backup") : TEXT("Review selected backup")));

    const FDateTime CurrentTime = IFileManager::Get().GetTimeStamp(*RecoveryCatalogPath());
    const FString RestoreId = Hud->GetBackupAwaitingConfirmation();
    if (bCatalogChanged || CurrentTime != CatalogTime || RestoreId != LastRestoreId)
    {
        CatalogTime = CurrentTime;
        LastRestoreId = RestoreId;
        RebuildCatalog();
    }
}

void UOGNativeRecoveryWidget::RebuildCatalog()
{
    if (!Backups) return;
    Backups->ClearChildren();
    TArray<FOGBackupCatalogEntry> Entries;
    FString Error;
    if (!FOGRecoveryCatalogService::LoadEntries(RecoveryCatalogPath(), Entries, Error)) return;

    const auto ViewModel = FOGUiViewModelService::BuildBackupManager(Entries);
    for (const FOGBackupEntryViewModel& Backup : ViewModel.Backups)
    {
        const FString Summary = Backup.CreatedUtc + TEXT(" · ") + Backup.SnapshotKind.ToString() +
            TEXT(" · ") + Backup.ValidationState.ToString();
        AddAction(*Backups, TEXT("Export · ") + Summary,
            FName(*(TEXT("OG.Recovery.Export.id/") + Backup.BackupId)));
        AddAction(*Backups, (LastRestoreId == Backup.BackupId ? TEXT("Confirm restore · ") : TEXT("Review restore · ")) + Summary,
            FName(*(TEXT("OG.Recovery.Restore.id/") + Backup.BackupId)));
    }
}
