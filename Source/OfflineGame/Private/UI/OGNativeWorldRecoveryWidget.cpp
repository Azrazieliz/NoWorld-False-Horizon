#include "UI/OGNativeWorldRecoveryWidget.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "UI/OGNativeRecoveryCatalog.h"
#include "Runtime/OGAndroidBackupDocumentBridge.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/ButtonSlot.h"
#include "Components/Overlay.h"
#include "Components/SafeZone.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "InputCoreTypes.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

namespace OGRecoveryPresentation
{
constexpr int32 PageSize=6;

FString KindTitle(FName Kind)
{
    if (Kind==TEXT("automatic")) return TEXT("Automatic snapshot");
    if (Kind==TEXT("manual")) return TEXT("Local recovery copy");
    if (Kind==TEXT("pre_migration")) return TEXT("Before a World update");
    if (Kind==TEXT("pre_import")) return TEXT("Before a restore");
    if (Kind==TEXT("import")) return TEXT("Imported copy");
    if (Kind==TEXT("export")) return TEXT("Copy prepared for export");
    if (Kind==TEXT("preserved")) return TEXT("Preserved unreadable World");
    return TEXT("Unrecognized backup");
}

FString SafeBuild(const FString& Value)
{
    if (Value.IsEmpty() || Value.Len()>80) return TEXT("unknown");
    for (const TCHAR Ch:Value)
        if (!FChar::IsAlnum(Ch) && Ch!=TEXT('.') && Ch!=TEXT('_') && Ch!=TEXT('+') && Ch!=TEXT('-'))
            return TEXT("unknown");
    return Value;
}

bool Pending(FName Transfer)
{
    return Transfer==TEXT("pending_export") || Transfer==TEXT("pending_import");
}
}

void UOGRecoveryActionButton::Invoke()
{
    if (Panel && GetIsEnabled()) Panel->Invoke(Intent,Row,Generation);
}

void UOGNativeWorldRecoveryWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    SetIsFocusable(true);
    auto* Backdrop=WidgetTree->ConstructWidget<UBorder>();
    Backdrop->SetBrushColor(FLinearColor(.006f,.006f,.012f,1.f));
    Backdrop->SetPadding(FMargin(0));
    WidgetTree->RootWidget=Backdrop;
    auto* Safe=WidgetTree->ConstructWidget<USafeZone>();
    Backdrop->AddChild(Safe);
    auto* Margin=WidgetTree->ConstructWidget<UBorder>();
    Margin->SetBrushColor(FLinearColor::Transparent);
    Margin->SetPadding(FMargin(20.f,14.f));
    Safe->AddChild(FOGNativeUiStyle::Surface(*WidgetTree,Margin,EOGNativeSurface::Panel));
    Scroll=WidgetTree->ConstructWidget<UScrollBox>();
    Margin->AddChild(Scroll);
    Body=WidgetTree->ConstructWidget<UVerticalBox>();
    Scroll->AddChild(Body);
}

void UOGNativeWorldRecoveryWidget::NativeDestruct()
{
    ++Generation;
    Command.Unbind();
    State={};
    Rows.Reset();
    Reviewed.Reset();
    DefaultAction=nullptr;
    Super::NativeDestruct();
}

void UOGNativeWorldRecoveryWidget::Open(bool bRecords,bool bImport)
{
    bFromRecords=bRecords;
    bImportFirst=bImport;
    bInvalidated=false;
    Page=0;
    Reviewed.Reset();
    Invoke(EOGRecoveryIntent::Refresh,INDEX_NONE,Generation);
}

void UOGNativeWorldRecoveryWidget::InvalidateReview()
{
    if (!State.bReview) return;
    ++Generation;
    State.bReview=false;
    Reviewed.Reset();
    bInvalidated=true;
}

void UOGNativeWorldRecoveryWidget::HandleBack()
{
    Invoke(State.bReview?EOGRecoveryIntent::Cancel:EOGRecoveryIntent::Back,INDEX_NONE,Generation);
}

FReply UOGNativeWorldRecoveryWidget::NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key)
{
    if (Key.GetKey()==EKeys::Android_Back || Key.GetKey()==EKeys::Escape || Key.GetKey()==EKeys::Gamepad_FaceButton_Right)
    {
        if (!Key.IsRepeat()) HandleBack();
        return FReply::Handled();
    }
    return Super::NativeOnKeyDown(Geometry,Key);
}

void UOGNativeWorldRecoveryWidget::LoadPage()
{
    Rows.Reset();
    TArray<FOGBackupCatalogEntry> Catalog;
    FString Error;
    bCatalogReadable=FOGRecoveryCatalogService::LoadEntries(
        FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("OfflineGame"),TEXT("RecoveryCatalog.json")),Catalog,Error);
    Total=bCatalogReadable?Catalog.Num():0;
    LastPage=Total>0?(Total-1)/OGRecoveryPresentation::PageSize:0;
    Page=FMath::Clamp(Page,0,LastPage);
    // Publication order, not device time or editable dates, determines recency.
    for (int32 I=Total-1-Page*OGRecoveryPresentation::PageSize; I>=0 && Rows.Num()<OGRecoveryPresentation::PageSize; --I)
        Rows.Add(MoveTemp(Catalog[I]));
}

bool UOGNativeWorldRecoveryWidget::ReadTransfer()
{
    UntilPickerPoll=.6f;
    FString Ignored;
    const auto Current=FOGAndroidBackupDocumentBridge::GetTransferState(Ignored);
    const auto Folder=FOGAndroidBackupDocumentBridge::GetAutomaticBackupState();
    const bool bKnownPick=OGNativeRecoveryCatalog::IsImportPick(State.PickedPath);
    const FName Outcome=bKnownPick?FOGAndroidBackupDocumentBridge::GetImportOutcome(State.PickedPath):NAME_None;
    const bool bReady=bKnownPick && FOGAndroidBackupDocumentBridge::HasCompletedImport(State.PickedPath) &&
        IFileManager::Get().FileExists(*State.PickedPath);
    const bool bChanged=Current!=Transfer || Folder!=Automatic || bReady!=bPickReady || PickOutcome!=Outcome;
    PickOutcome=Outcome;
    Transfer=Current;
    Automatic=Folder;
    bPickReady=bReady;
    return bChanged;
}

void UOGNativeWorldRecoveryWidget::NativeTick(const FGeometry& Geometry,float DeltaSeconds)
{
    Super::NativeTick(Geometry,DeltaSeconds);
    if (!IsInViewport() || bBusy || !Command.IsBound()) return;
    if (bInvalidated)
    {
        bInvalidated=false;
        Invoke(EOGRecoveryIntent::Cancel,INDEX_NONE,Generation);
        return;
    }
    UntilPickerPoll-=DeltaSeconds;
    if (UntilPickerPoll>0) return;
    const FName PreviousTransfer=Transfer;
    const bool bWasReady=bPickReady;
    if (!ReadTransfer()) return;
    if (State.bReview)
    {
        if (PreviousTransfer!=Transfer || bWasReady!=bPickReady)
            Invoke(EOGRecoveryIntent::Cancel,INDEX_NONE,Generation);
        return;
    }
    // Never reopen the catalog or hash a backup on a per-frame HUD redraw.
    if (PreviousTransfer==TEXT("pending_export") && Transfer!=PreviousTransfer && bAwaitingExport)
    {
        bAwaitingExport=false;
        State.Feedback.Reset();
        if (Transfer==TEXT("exported")) State.Feedback=TEXT("Backup exported.");
        else if (Transfer==TEXT("cancelled")) State.Feedback=TEXT("Export cancelled.");
        else if (Transfer==TEXT("error")) State.Feedback=TEXT("The file transfer failed. Check access and free space, then try again.");
    }
    else if (PreviousTransfer==TEXT("pending_import") && Transfer!=PreviousTransfer)
    {
        // The global picker also serves content delivery. Do not describe a
        // collection staged in Records as a World backup or its cancellation.
        State.Feedback.Reset();
        if (PickOutcome==TEXT("cancelled")) State.Feedback=TEXT("Backup selection cancelled.");
        else if (PickOutcome==TEXT("error") || PickOutcome==TEXT("invalid_document") || PickOutcome==TEXT("wrong_revision"))
            State.Feedback=TEXT("The backup could not be copied. Check the selected file and available storage.");
    }
    Rebuild(false);
}

void UOGNativeWorldRecoveryWidget::Invoke(EOGRecoveryIntent Intent,int32 Row,uint64 Serial)
{
    if (!IsInViewport() || !IsVisible() || !Command.IsBound() || bBusy || Serial!=Generation) return;
    using E=EOGRecoveryIntent;
    if (State.bReview && Intent!=E::Confirm && Intent!=E::Cancel) return;
    if (!State.bReview && Intent==E::Confirm) return;
    TGuardValue<bool> Busy(bBusy,true);
    const bool bConfirm=Intent==E::Confirm;
    TOptional<FOGBackupCatalogEntry> Choice;
    if (bConfirm)
    {
        Choice=Reviewed;
        Intent=Choice.IsSet()?E::ReviewCopy:E::ReviewImport;
    }
    else if (Intent==E::ReviewCopy || Intent==E::ExportCopy)
    {
        if (!Rows.IsValidIndex(Row)) return;
        Choice=Rows[Row];
    }
    if (Intent==E::Newer && Page>0) --Page;
    if (Intent==E::Older && Page<LastPage) ++Page;
    if (Intent==E::Create || Intent==E::ExportWorld) Page=0;
    ++Generation;
    const auto Dispatch=Command; // Back can unmount the owning widget synchronously.
    FOGRecoveryMenuReply Result=Dispatch.Execute(Intent,Choice.IsSet()?&Choice.GetValue():nullptr,bConfirm);
    if (!IsInViewport() || !Command.IsBound()) return;
    State=MoveTemp(Result);
    bInvalidated=false;
    Reviewed.Reset();
    if (State.bReview) Reviewed=MoveTemp(Choice);
    else LoadPage();
    ReadTransfer();
    if (Intent==E::ExportWorld || Intent==E::ExportCopy) bAwaitingExport=Transfer==TEXT("pending_export");
    Rebuild(true);
}

void UOGNativeWorldRecoveryWidget::Text(UVerticalBox& InBody,const FString& Value,bool bTitle,bool bCaption)
{
    if (Value.IsEmpty()) return;
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>();
    Label->SetText(FText::FromString(Value));
    FOGNativeUiStyle::StyleText(*Label,bTitle?EOGNativeTextRole::Heading:
        bCaption?EOGNativeTextRole::Caption:EOGNativeTextRole::Body,bTitle);
    if (bTitle) Label->SetColorAndOpacity(FSlateColor(FLinearColor(.85f,.72f,.48f,1.f)));
    InBody.AddChildToVerticalBox(Label)->SetPadding(FMargin(4,bTitle?12.f:5.f,4,5));
}

void UOGNativeWorldRecoveryWidget::Button(UVerticalBox& InBody,const FString& Caption,EOGRecoveryIntent Intent,
    int32 Row,bool bPrimary)
{
    auto* Control=WidgetTree->ConstructWidget<UOGRecoveryActionButton>();
    Control->Panel=this;
    Control->Generation=Generation;
    Control->Row=Row;
    Control->Intent=Intent;
    if (!DefaultAction) DefaultAction=Control;
    Control->SetTouchMethod(EButtonTouchMethod::PreciseTap);
    FOGNativeUiStyle::SkinButton(*Control);
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>();
    Label->SetText(FText::FromString(Caption));
    FOGNativeUiStyle::StyleText(*Label,EOGNativeTextRole::Body,true);
    Label->SetJustification(ETextJustify::Center);
    auto* Bounds=WidgetTree->ConstructWidget<USizeBox>();
    Bounds->SetMinDesiredHeight(52.f);
    if (auto* Slot=Cast<UButtonSlot>(Control->AddChild(Label)))
    {
        Slot->SetPadding(FMargin(12,4));
        Slot->SetHorizontalAlignment(HAlign_Fill);
        Slot->SetVerticalAlignment(VAlign_Center);
    }
    Control->OnClicked.AddDynamic(Control,&UOGRecoveryActionButton::Invoke);
    Bounds->AddChild(FOGNativeUiStyle::Surface(*WidgetTree,Control,
        bPrimary?EOGNativeSurface::PrimaryAction:EOGNativeSurface::Action));
    InBody.AddChildToVerticalBox(Bounds)->SetPadding(FMargin(0,4));
}

void UOGNativeWorldRecoveryWidget::Describe(UVerticalBox& InBody,const FOGBackupCatalogEntry& Entry)
{
    const FName Kind=OGNativeRecoveryCatalog::Kind(Entry);
    FDateTime Created;
    const FString Date=FDateTime::ParseIso8601(*Entry.CreatedUtc,Created)
        ? Created.ToString(TEXT("%Y-%m-%d  %H:%M:%S UTC")):FString(TEXT("Date unavailable"));
    Text(InBody,OGRecoveryPresentation::KindTitle(Kind),true);
    Text(InBody,Date);
    const FString Schema=Entry.SchemaVersion>0?LexToString(Entry.SchemaVersion):FString(TEXT("unknown"));
    const FString World=Kind.IsNone()?FString(TEXT("World not verified")):FString(TEXT("Local World"));
    Text(InBody,FString::Printf(TEXT("%s   ·   Schema %s   ·   Build %s"),*World,*Schema,
        *OGRecoveryPresentation::SafeBuild(Entry.SourceBuildVersion)),false,true);
    if (Kind.IsNone()) Text(InBody,TEXT("Kept for inspection only. No recognized local recovery record."),false,true);
    else if (Entry.ValidationState!=TEXT("validated") || Kind==TEXT("preserved"))
        Text(InBody,TEXT("Preserved, not validated for restore."),false,true);
    else if (!OGNativeRecoveryCatalog::IsActionable(Entry))
        Text(InBody,TEXT("The file or its integrity record is missing."),false,true);
    else Text(InBody,TEXT("Validated when saved. The copy will be checked again before restoration."),false,true);
}

void UOGNativeWorldRecoveryWidget::Rebuild(bool bResetScroll)
{
    if (!Body || !Scroll) return;
    using E=EOGRecoveryIntent;
    const bool bReturnFocus=bResetScroll || HasFocusedDescendants();
    const float Previous=Scroll->GetScrollOffset();
    ++Generation;
    Body->ClearChildren();
    DefaultAction=nullptr;
    ON_SCOPE_EXIT
    {
        if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
        if (bReturnFocus && DefaultAction && GetOwningPlayer()) DefaultAction->SetUserFocus(GetOwningPlayer());
        if (bResetScroll) Scroll->ScrollToStart();
        else Scroll->SetScrollOffset(Previous);
    };
    if (State.bReview)
    {
        Text(*Body,TEXT("REPLACE THE CURRENT WORLD?"),true);
        Button(*Body,TEXT("KEEP CURRENT WORLD"),E::Cancel,INDEX_NONE,true);
        if (Reviewed.IsSet()) Describe(*Body,Reviewed.GetValue());
        else
        {
            Text(*Body,TEXT("Selected backup from Android Files. Choosing it has not changed your World."));
            const int64 Bytes=IFileManager::Get().FileSize(*State.PickedPath);
            if (Bytes>=0) Text(*Body,FString::Printf(TEXT("Selected copy   ·   %.2f MiB"),double(Bytes)/(1024.0*1024.0)),false,true);
        }
        Text(*Body,TEXT("Restore checks the selected copy, preserves any existing World and then replaces it. Progress since that copy will not be merged."));
        Button(*Body,TEXT("CONFIRM RESTORE"),E::Confirm);
        return;
    }
    Text(*Body,bImportFirst?TEXT("IMPORT BACKUP"):TEXT("BACKUPS & RECOVERY"),true);
    Button(*Body,bFromRecords?TEXT("RETURN TO RULER"):TEXT("RETURN TO TITLE"),E::Back);
    Text(*Body,State.Feedback);
    const bool bWaiting=OGRecoveryPresentation::Pending(Transfer);
#if PLATFORM_ANDROID
    if (bWaiting) Text(*Body,TEXT("Waiting for Android Files to finish the transfer."));
    else
    {
        if (bPickReady)
        {
            Text(*Body,TEXT("Backup selected. Your World has not changed."));
            Button(*Body,TEXT("REVIEW SELECTED BACKUP"),E::ReviewImport,INDEX_NONE,true);
        }
        Button(*Body,bPickReady?TEXT("CHOOSE ANOTHER BACKUP"):TEXT("CHOOSE BACKUP FROM FILES"),E::ChooseImport);
    }
#endif
    if (State.bMayCapture)
    {
        Text(*Body,TEXT("CURRENT WORLD"),true);
        Button(*Body,TEXT("CREATE LOCAL COPY"),E::Create);
#if PLATFORM_ANDROID
        if (!bWaiting) Button(*Body,TEXT("EXPORT CURRENT WORLD"),E::ExportWorld);
#endif
    }
    else Text(*Body,TEXT("The current World is not available for a new snapshot. You can still review existing backups."));
#if PLATFORM_ANDROID
    if (Automatic==TEXT("writing")) Text(*Body,TEXT("Saving an automatic backup…"));
    else
    {
        const bool bPending=Automatic==TEXT("backup_pending");
        const bool bConfigured=bPending || Automatic==TEXT("folder_ready") || Automatic==TEXT("backed_up");
        if (bPending) Text(*Body,TEXT("An interrupted copy is waiting for the next automatic save. Changing folders leaves it in place."));
        else if (bConfigured) Text(*Body,Automatic==TEXT("backed_up")?TEXT("Automatic copy saved."):TEXT("Automatic backup folder enabled."));
        else if (Automatic==TEXT("backup_failed") || Automatic==TEXT("folder_unavailable"))
            Text(*Body,TEXT("Automatic backup needs your attention. Check free space, then choose a folder again. Earlier copies were kept."));
        if (!bWaiting) Button(*Body,bConfigured?TEXT("CHANGE AUTOMATIC BACKUP FOLDER"):TEXT("CHOOSE AUTOMATIC BACKUP FOLDER"),E::ChooseFolder);
    }
#endif
    Text(*Body,TEXT("SAVED COPIES"),true);
    if (!bCatalogReadable) Text(*Body,TEXT("The backup list could not be read. The original list has been left in place."));
    else if (!Total) Text(*Body,TEXT("No local copies are registered yet."));
    else Text(*Body,FString::Printf(TEXT("%d %s   ·   Page %d of %d"),Total,
        Total==1?TEXT("copy"):TEXT("copies"),Page+1,LastPage+1),false,true);
    Button(*Body,TEXT("REFRESH COPIES"),E::Refresh);
    if (Page>0) Button(*Body,TEXT("NEWER COPIES"),E::Newer);
    for (int32 I=0;I<Rows.Num();++I)
    {
        const auto& Entry=Rows[I];
        auto* Card=WidgetTree->ConstructWidget<UVerticalBox>();
        Describe(*Card,Entry);
        if (!bWaiting && OGNativeRecoveryCatalog::IsActionable(Entry))
        {
            Button(*Card,TEXT("REVIEW RESTORE"),E::ReviewCopy,I);
#if PLATFORM_ANDROID
            Button(*Card,TEXT("EXPORT COPY"),E::ExportCopy,I);
#endif
        }
        auto* Padding=WidgetTree->ConstructWidget<UBorder>();
        Padding->SetBrushColor(FLinearColor::Transparent);
        Padding->SetPadding(FMargin(14,6,14,12));
        Padding->AddChild(Card);
        Body->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,Padding,EOGNativeSurface::Panel))->SetPadding(FMargin(0,8));
    }
    if (Page<LastPage) Button(*Body,TEXT("OLDER COPIES"),E::Older);
}
