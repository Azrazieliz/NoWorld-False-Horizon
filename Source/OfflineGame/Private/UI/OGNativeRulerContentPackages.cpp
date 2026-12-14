#include "UI/OGGate12NativeRulerWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/ComboBoxString.h"
#include "Components/EditableTextBox.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Overlay.h"
#include "Components/SizeBox.h"
#include "Components/ScrollBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "World/OGWorldRegionManifest.h"
#include "Events/OGWorldEvent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGAndroidBackupDocumentBridge.h"
#include "Runtime/OGAndroidPackageAccess.h"
#include "Runtime/OGAndroidStorageMove.h"
#include "Runtime/OGAuthenticatedPackageDelivery.h"
#include "Runtime/OGDeliveryApplicationReview.h"
#include "Runtime/OGSignedDeliverySet.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Persistence/OGWorldStore.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "Engine/GameInstance.h"
#include "Misc/Paths.h"
#if PLATFORM_ANDROID
#include "UI/OGContentStorageReview.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformTime.h"
#include <cstdio>
#endif

namespace
{
const FLinearColor ContentMuted(.62f,.64f,.69f,1.f);
const FLinearColor ContentGold(.79f,.69f,.49f,1.f);
const FLinearColor ContentWarning(.91f,.65f,.43f,1.f);
const FName ContentGroups[]={NAME_None,TEXT("worlds"),TEXT("characters"),TEXT("audio"),TEXT("presentation"),TEXT("systems"),TEXT("other")};
FText CategoryLabel(FName Group)
{
    return Group.IsNone()?NSLOCTEXT("NoWorld","AllContentCategories","All categories"):
        FOGNativeContentLibrary::GroupLabel(Group);
}
FText FilterLabel(int32 Index)
{
    if (Index==1) return NSLOCTEXT("NoWorld","EnabledContentFilter","Enabled and included");
    if (Index==2) return FOGNativeContentLibrary::StateLabel(EOGNativeContentState::Disabled);
    if (Index==3) return FOGNativeContentLibrary::StateLabel(EOGNativeContentState::NeedsAttention);
    return NSLOCTEXT("NoWorld","AllContentStates","All content");
}
FString FormatContentBytes(int64 Bytes)
{
    FNumberFormattingOptions Format;
    Format.SetMaximumFractionalDigits(1);
    if (Bytes>=1024ll*1024ll*1024ll)
        return FText::Format(NSLOCTEXT("NoWorld","ContentSizeGiB","{0} GiB"),
            FText::AsNumber(static_cast<double>(Bytes)/(1024.0*1024.0*1024.0),&Format)).ToString();
    if (Bytes>=1024ll*1024ll)
        return FText::Format(NSLOCTEXT("NoWorld","ContentSizeMiB","{0} MiB"),
            FText::AsNumber(static_cast<double>(Bytes)/(1024.0*1024.0),&Format)).ToString();
    return FText::Format(NSLOCTEXT("NoWorld","ContentSizeBytes","{0} bytes"),FText::AsNumber(Bytes)).ToString();
}
FString MeasuredSize(const FOGNativeContentLibraryEntry& Entry)
{
    if (!Entry.bNativeSnapshotMatches || !Entry.Native.FileSizeBytes.IsSet() || Entry.Native.FileSizeBytes.GetValue()<0)
        return TEXT("Size unavailable");
    return FormatContentBytes(Entry.Native.FileSizeBytes.GetValue());
}
#if PLATFORM_ANDROID
void SetContentStorageCaption(UTextBlock& Summary,const FOGContentStorageReview& Review)
{
    FString Caption=Review.BaseCaption;
    const auto& Observation=Review.Read();
    if (Observation.IsSet())
    {
        Caption+=TEXT("\n");
        if (Observation->bComplete)
        {
            Caption+=FText::Format(NSLOCTEXT("NoWorld","ContentStorageObserved",
                "Package files: {0} including retained copies · Import drafts: {1}"),
                FText::FromString(FormatContentBytes(Observation->Managed)),
                FText::FromString(FormatContentBytes(Observation->Drafts))).ToString();
            Caption+=TEXT("\n")+NSLOCTEXT("NoWorld","ContentStorageObservedScope",
                "File sizes at refresh, not free space. Selected files are already included when managed here.").ToString();
        }
        else Caption+=NSLOCTEXT("NoWorld","ContentStorageObservationUnavailable",
            "Storage changed or could not be measured. Refresh the library to try again.").ToString();
    }
    Summary.SetText(FText::FromString(Caption));
}

FString DeliveryStageRoot()
{
    return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("OfflineGame"),TEXT("DeliveryStaging")));
}
bool IsDeliveryStageId(const FString& Name)
{
    FGuid Parsed;
    // Android storage may have normalized the casing of a generated GUID.
    return Name.Len()==32 && FGuid::ParseExact(Name,EGuidFormats::Digits,Parsed) && Parsed.IsValid() &&
        Name.Equals(Parsed.ToString(EGuidFormats::Digits),ESearchCase::IgnoreCase);
}
FString DeliveryStageDirectory(const FString& Name)
{
    if (!IsDeliveryStageId(Name)) return FString();
    const FString Root=DeliveryStageRoot(),Directory=FPaths::Combine(Root,Name);
    if (Root.IsEmpty() || !FPaths::IsUnderDirectory(Directory,Root)) return FString();
    IPlatformFile& Platform=FPlatformFileManager::Get().GetPlatformFile();
    for (FString Part=Directory; !Part.IsEmpty(); )
    {
        if (Platform.IsSymlink(*Part)==ESymlinkResult::Symlink) return FString();
        const FString Parent=FPaths::GetPath(Part);
        if (Parent==Part) break;
        Part=Parent;
    }
    for (const TCHAR* Leaf:{TEXT("delivery.json"),TEXT("chosen.json"),TEXT("content.pak"),TEXT("installed.txt"),TEXT("delivery_index.json")})
        if (Platform.IsSymlink(*FPaths::Combine(Directory,Leaf))==ESymlinkResult::Symlink) return FString();
    return Directory;
}
bool DeliveryTransferPending()
{
    FString Detail;
    const FName State=FOGAndroidBackupDocumentBridge::GetTransferState(Detail);
    return State==FName(TEXT("pending_export")) || State==FName(TEXT("pending_import"));
}
FString ImportProblem(const FString& Path)
{
    const FName Outcome=FOGAndroidBackupDocumentBridge::GetImportOutcome(Path);
    if (Outcome==TEXT("wrong_revision")) return TEXT("That archive does not match the selected revision. Choose its matching file.");
    if (Outcome==TEXT("invalid_document")) return TEXT("The document is empty, unreadable or too large. Choose another file.");
    if (Outcome==TEXT("cancelled")) return TEXT("Selection cancelled. Previously staged files are unchanged.");
    if (Outcome==TEXT("error")) return TEXT("The transfer was interrupted. Check available storage and choose the file again.");
    return FString();
}
bool ReadDeliveryDocument(const FString& Path,FString& Envelope,FString& Error)
{
    const int64 Size=IFileManager::Get().FileSize(*Path);
    if (Size>0 && Size<=FOGAuthenticatedPackageDelivery::MaxEnvelopeCharacters &&
        FFileHelper::LoadFileToString(Envelope,*Path)) return true;
    Error=TEXT("Choose a complete signed delivery document.");
    return false;
}
bool UseChosenDelivery(const FString& Directory,FString& Error)
{
    const FString Chosen=FPaths::Combine(Directory,TEXT("chosen.json"));
    FString Envelope;
    FOGTrustedOptionalPackageInstall Expected;
    if (!ReadDeliveryDocument(Chosen,Envelope,Error) ||
        !FOGAuthenticatedPackageDelivery::VerifyForInstalledApplication(Envelope,Expected,Error)) return false;
    IFileManager& Files=IFileManager::Get();
    const FString From=Files.ConvertToAbsolutePathForExternalAppForWrite(*Chosen);
    const FString To=Files.ConvertToAbsolutePathForExternalAppForWrite(*FPaths::Combine(Directory,TEXT("delivery.json")));
    // Same-directory POSIX replacement: interrupted selection never erases a
    // previously accepted document or exposes an incompletely copied one.
    if (From.IsEmpty() || To.IsEmpty() || From==To || FPaths::GetPath(From)!=FPaths::GetPath(To) ||
        std::rename(TCHAR_TO_UTF8(*From),TCHAR_TO_UTF8(*To))!=0)
    { Error=TEXT("The chosen document could not replace the staged copy. Try again."); return false; }
    return true;
}
bool RemoveDeliveryCopies(const FString& Name)
{
    const FString Directory=DeliveryStageDirectory(Name);
    if (Directory.IsEmpty() || DeliveryTransferPending()) return false;
    IFileManager& Files=IFileManager::Get();
    if (FOGSignedDeliverySet::IsFolder(Directory))
    {
        IPlatformFile& Platform=FPlatformFileManager::Get().GetPlatformFile();
        TArray<FString> Members;
        Files.FindFiles(Members,*FPaths::Combine(Directory,TEXT("*")),false,true);
        for (const FString& Ordinal:Members)
        {
            if (!FOGSignedDeliverySet::IsOrdinal(Ordinal)) return false;
            const FString Member=FPaths::Combine(Directory,Ordinal);
            if (Platform.IsSymlink(*Member)==ESymlinkResult::Symlink) return false;
            for (const TCHAR* Leaf:{TEXT("content.pak"),TEXT("content.pak.pending"),TEXT("delivery.json"),TEXT("delivery.json.pending")})
            {
                const FString Path=FPaths::Combine(Member,Leaf);
                if (Platform.IsSymlink(*Path)==ESymlinkResult::Symlink ||
                    (Files.FileExists(*Path) && !Files.Delete(*Path,false,false,true))) return false;
            }
            if (!Files.DeleteDirectory(*Member,false,false) && Files.DirectoryExists(*Member)) return false;
        }
        // Keep the index for a resumable partial cleanup, never traverse a
        // provider path or delete the entire directory recursively.
        const FString Catalog=FPaths::Combine(Directory,TEXT("distribution_catalog.json"));
        if (Platform.IsSymlink(*Catalog)==ESymlinkResult::Symlink ||
            (Files.FileExists(*Catalog) && !Files.Delete(*Catalog,false,false,true))) return false;
        if (!Files.Delete(*FPaths::Combine(Directory,TEXT("delivery_index.json")),false,false,true)) return false;
        return Files.DeleteDirectory(*Directory,false,false) || !Files.DirectoryExists(*Directory);
    }
    // This directory is private staging, not mounted content or a SAF tree.
    // Never recursively delete it. Only remove our individual known files,
    // including the Java same-directory temporary from an interrupted copy.
    TArray<FString> Leaves;
    Files.FindFiles(Leaves,*FPaths::Combine(Directory,TEXT("og-import-*.pending")),true,false);
    for (const FString& Leaf:Leaves)
    {
        if (!Leaf.StartsWith(TEXT("og-import-"),ESearchCase::CaseSensitive) ||
            !Leaf.EndsWith(TEXT(".pending"),ESearchCase::CaseSensitive) || Leaf.Len()<=18) continue;
        const FString Number=Leaf.Mid(10,Leaf.Len()-18);
        bool Numeric=true;
        for (const TCHAR Ch:Number) if (Ch<TEXT('0') || Ch>TEXT('9')) { Numeric=false; break; }
        if (!Numeric) continue;
        const FString Path=FPaths::Combine(Directory,Leaf);
        if (FPlatformFileManager::Get().GetPlatformFile().IsSymlink(*Path)==ESymlinkResult::Symlink ||
            !Files.Delete(*Path,false,false,true)) return false;
    }
    for (const TCHAR* Leaf:{TEXT("content.pak"),TEXT("chosen.json"),TEXT("delivery.json"),TEXT("installed.txt")})
    {
        const FString Path=FPaths::Combine(Directory,Leaf);
        if (Files.FileExists(*Path) && !Files.Delete(*Path,false,false,true)) return false;
    }
    return Files.DeleteDirectory(*Directory,false,false) || !Files.DirectoryExists(*Directory);
}
#endif
bool MatchesFilter(const FOGNativeContentLibraryEntry& Entry,int32 Filter)
{
    return Filter==0 || (Filter==1 && (Entry.State==EOGNativeContentState::Enabled || Entry.State==EOGNativeContentState::Included)) ||
        (Filter==2 && Entry.State==EOGNativeContentState::Disabled) || (Filter==3 && Entry.State==EOGNativeContentState::NeedsAttention);
}
}

void UOGGate12NativeRulerWidget::ClearExternalContentReview()
{
    // Dismissal is not a deletion decision. An interrupted picker may still
    // be publishing, and this name alone says nothing about file ownership.
#if PLATFORM_ANDROID
    if (ContentRepair) ContentRepair->Dismiss();
#endif
    ContentRepair.Reset();
    if (PendingContentTransferPath==ExternalContentStage) PendingContentTransferPath.Reset();
    ExternalContentStage.Reset(); ExternalContentSource.Reset(); bExternalContentReview=false;
}

void UOGGate12NativeRulerWidget::HandleExternalContentSource(const FText& Source)
{
    if (bExternalContentReview && RetainedContentTarget.IsValid()) ExternalContentSource=Source.ToString();
}

void UOGGate12NativeRulerWidget::ClearContentPackageReview()
{
#if PLATFORM_ANDROID
    if (ContentArchive) ContentArchive->Cancel();
    if (ContentMove) ContentMove->Cancel();
#endif
    ContentArchive.Reset();
    ContentMove.Reset();
    ContentDeliveryDiscardToken.Invalidate();
    ClearExternalContentReview(); RetainedContentReviewToken.Invalidate();
    ContentDisableReview=FOGNativeContentDisableReview();
    RetainedContentTarget=FOGContentId(); RetainedContentCurrent=FOGContentPackageRecord();
    RetainedContentChoices.Reset(); PendingRetainedContentChoice=INDEX_NONE;
}

void UOGGate12NativeRulerWidget::SuspendContentDeliveryReview()
{
    if (ContentRepair) ClearExternalContentReview();
    ContentStorage.Reset();
#if PLATFORM_ANDROID
    if (ContentArchive)
    {
        ContentArchive->Cancel();
        ContentArchive.Reset();
        ContentPackageFeedback=TEXT("Archive check stopped. Select the content again to continue.");
    }
    if (ContentMove)
    {
        ContentMove->Cancel();
        ContentPackageFeedback=ContentMove->Phase()==FOGAndroidStorageMove::EPhase::Cancelled?
            TEXT("Storage move stopped. The previous location was kept."):
            TEXT("Storage review stopped after publication began. Keep both copies until the selection is checked.");
        ContentMove.Reset();
    }
    // Drop the authorization context even when a synchronous callback
    // briefly retains the review. No worker owns a widget or WorldStore.
    if (ContentDeliveryApplication) ContentDeliveryApplication->Dismiss();
#endif
    if (ContentDeliverySet && (ContentDeliverySet->IsReviewing() || ContentDeliverySet->IsInstalling()))
        ContentPackageFeedback=TEXT("Review stopped. Check the files again to continue. Earlier installations remain in place.");
    ContentDeliveryApplication.Reset();
    ContentDeliverySet.Reset();
    PendingCatalogReviewStage.Reset();
}

void UOGGate12NativeRulerWidget::ResetContentPackages()
{
    if (auto* Library=ContentObservedLibrary.Get()) Library->OnDefinitionsChanged.Remove(ContentLibraryHandle);
    ContentObservedLibrary.Reset(); ContentLibraryHandle.Reset();
    VisibleContentPackages.Reset(); ContentLibrary=FOGNativeContentLibrary();
    ClearContentPackageReview();
    ContentPackageRulerId=FOGEntityId(); ExpandedContentPackage=FOGContentId();
    ContentDeliveryStage.Reset();
    SuspendContentDeliveryReview(); LastStagedMemberCount=INDEX_NONE;
    PendingContentTransferPath.Reset(); NextContentTransferCheck=0.0;
    ContentPackageFeedback.Reset(); ContentPackageSearch.Reset(); ContentPackageFocusAction.Reset(); ContentPackageGroup=NAME_None;
    ContentPackageStateFilter=0; ContentPackageVisibleLimit=24; LastContentLibraryWidth=0.f;
    if (auto* Rows=ContentPackageRows.Get()) Rows->ClearChildren();
    if (auto* Summary=ContentPackageSummary.Get()) Summary->SetText(FText::GetEmpty());
    ContentPackageRows.Reset(); ContentPackageSummary.Reset(); bContentPackagesRefresh=false;
}

void UOGGate12NativeRulerWidget::BuildContentPackages(UOGGate12RulerSessionSubsystem& Session)
{
    if (!Content || !WidgetTree) return;
    if (ContentPackageRulerId!=Session.BoundRulerId)
    { ResetContentPackages(); ContentPackageRulerId=Session.BoundRulerId; }
    if (auto* Library=UOGDefinitionLibrary::Get(); Library && ContentObservedLibrary.Get()!=Library)
    {
        if (auto* Previous=ContentObservedLibrary.Get()) Previous->OnDefinitionsChanged.Remove(ContentLibraryHandle);
        ContentObservedLibrary=Library;
        ContentLibraryHandle=Library->OnDefinitionsChanged.AddWeakLambda(this,[this](int64){bContentPackagesRefresh=true;});
    }
    AddAction(Content,TEXT("BACK TO RECORDS"),TEXT("records/back"));
    AddMessage(Content,TEXT("CONTENT LIBRARY"),28,ContentGold);
    AddMessage(Content,TEXT("Manage the Worlds, characters and media available to your journey."),17,ContentMuted);
    auto* Search=WidgetTree->ConstructWidget<UEditableTextBox>();
    Search->SetHintText(NSLOCTEXT("NoWorld","SearchContentLibrary","Search content"));
    Search->SetText(FText::FromString(ContentPackageSearch));
    FOGNativeUiStyle::StyleSearch(*Search);
    Search->OnTextChanged.AddDynamic(this,&ThisClass::HandleContentPackageSearch);
    Content->AddChildToVerticalBox(Search)->SetPadding(FMargin(0.f,12.f,0.f,8.f));
    auto* Filters=WidgetTree->ConstructWidget<UHorizontalBox>();
    auto* Categories=WidgetTree->ConstructWidget<UComboBoxString>();
    for (FName Group:ContentGroups) Categories->AddOption(CategoryLabel(Group).ToString());
    Categories->SetSelectedOption(CategoryLabel(ContentPackageGroup).ToString());
    Categories->OnSelectionChanged.AddDynamic(this,&ThisClass::HandleContentPackageCategory);
    auto* States=WidgetTree->ConstructWidget<UComboBoxString>();
    for (int32 I=0;I<4;++I) States->AddOption(FilterLabel(I).ToString());
    States->SetSelectedOption(FilterLabel(ContentPackageStateFilter).ToString());
    States->OnSelectionChanged.AddDynamic(this,&ThisClass::HandleContentPackageState);
    for (auto* Control:{Categories,States})
    {
        auto* Bounds=WidgetTree->ConstructWidget<USizeBox>();
        Bounds->SetMinDesiredHeight(48.f); Bounds->AddChild(Control);
        auto* Slot=Filters->AddChildToHorizontalBox(Bounds);
        Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill)); Slot->SetPadding(FMargin(0.f,0.f,8.f,0.f));
    }
    Content->AddChildToVerticalBox(Filters);
    auto* Summary=WidgetTree->ConstructWidget<UTextBlock>();
    FOGNativeUiStyle::StyleText(*Summary,EOGNativeTextRole::Caption);
    Content->AddChildToVerticalBox(Summary)->SetPadding(FMargin(0.f,12.f));
    ContentPackageSummary=Summary;
    AddAction(Content,TEXT("REFRESH LIBRARY"),TEXT("package/refresh"));
    auto* Rows=WidgetTree->ConstructWidget<UVerticalBox>();
    Content->AddChildToVerticalBox(Rows); ContentPackageRows=Rows;
    RefreshContentPackages();
}

void UOGGate12NativeRulerWidget::RefreshContentPackages()
{
#if PLATFORM_ANDROID
    if (ContentStorage) ContentStorage->Invalidate();
#endif
    UGameInstance* GI=GetGameInstance();
    auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    VisibleContentPackages.Reset(); ContentLibrary=FOGNativeContentLibrary();
    if (!Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=ContentPackageRulerId ||
        !Store || !Store->IsOpen())
    {
        ContentStorage.Reset();
        ClearContentPackageReview(); ContentPackageFeedback=TEXT("The content library is unavailable while your World is being opened.");
        RebuildContentPackageRows(); return;
    }
    FString Error;
    if (!FOGNativeContentLibrary::Read(*Store,Core->GetOptionalPackageHost(),Core->GetDefinitionPackageRestoreFailures(),
        Core->GetCanonicalWorldTick(),ContentLibrary,Error))
    {
        ContentStorage.Reset();
        ClearContentPackageReview(); ContentPackageFeedback=FOGNativeUiStyle::ActionFailure(TEXT("content"),Error).ToString();
        RebuildContentPackageRows(); return;
    }
#if PLATFORM_ANDROID
    if (!ContentStorage) ContentStorage=MakeShared<FOGContentStorageReview>();
#endif
    for (const auto& Entry:ContentLibrary.Entries) VisibleContentPackages.Add(Entry.Record.PackageId,Entry.Record);
    if (ExpandedContentPackage.IsValid() && !ContentLibrary.Find(ExpandedContentPackage)) ExpandedContentPackage=FOGContentId();
    if (ContentDisableReview.IsSet() && !ContentLibrary.Find(ContentDisableReview.Target)) ClearContentPackageReview();
    if (RetainedContentTarget.IsValid())
    {
        const auto* Current=ContentLibrary.Find(RetainedContentTarget);
        if (!Current || !FOGNativeContentLibrary::SameRecord(Current->Record,RetainedContentCurrent))
        {
            ClearContentPackageReview();
            ContentPackageFeedback=TEXT("The selected content changed. Review it again before restoring a copy.");
        }
    }
    RebuildContentPackageRows();
}

void UOGGate12NativeRulerWidget::HandleContentPackageSearch(const FText& Search)
{
    ContentPackageSearch=Search.ToString(); ContentPackageVisibleLimit=24;
    RebuildContentPackageRows(); // Keep the native text editor and its keyboard/focus alive.
}
void UOGGate12NativeRulerWidget::HandleContentPackageCategory(FString Selected,ESelectInfo::Type)
{
    for (FName Group:ContentGroups) if (Selected==CategoryLabel(Group).ToString()) { ContentPackageGroup=Group; break; }
    ContentPackageVisibleLimit=24; RebuildContentPackageRows();
}
void UOGGate12NativeRulerWidget::HandleContentPackageState(FString Selected,ESelectInfo::Type)
{
    for (int32 I=0;I<4;++I) if (Selected==FilterLabel(I).ToString()) { ContentPackageStateFilter=I; break; }
    ContentPackageVisibleLimit=24; RebuildContentPackageRows();
}

void UOGGate12NativeRulerWidget::RebuildContentPackageRows()
{
    auto* Rows=ContentPackageRows.Get();
    if (!Rows || !WidgetTree) return;
    if (ContentPackageFocusAction.IsEmpty())
        WidgetTree->ForEachWidget([this](UWidget* Widget)
        {
            if (const auto* Button=Cast<UOGGate12RulerActionButton>(Widget); Button &&
                Button->ActionId.StartsWith(TEXT("package/")) && Button->HasKeyboardFocus())
                ContentPackageFocusAction=Button->ActionId;
        });
    Rows->ClearChildren();
    const float Width=Rows->GetCachedGeometry().GetLocalSize().X;
    LastContentLibraryWidth=Width;
    const bool bTwoColumns=Width>=900.f;
    if (!ContentPackageFeedback.IsEmpty()) AddMessage(Rows,ContentPackageFeedback,17,ContentGold);
#if PLATFORM_ANDROID
    if (ContentArchive)
    {
        const bool bActivate=ContentArchive->Intent()==FOGAndroidPackageAccess::EIntent::Activate;
        AddMessage(Rows,bActivate?
            TEXT("Checking the selected content and its requirements before enabling them."):
            TEXT("Checking the selected archive before opening Android Files."),18,ContentMuted);
        AddMessage(Rows,TEXT("Keep this page open. The check waits if the device needs to cool down."),16,ContentMuted);
        AddAction(Rows,TEXT("STOP CHECK"),TEXT("package/cancel"));
        return;
    }
    if (ContentMove)
    {
        const bool bRetiring=ContentMove->Phase()==FOGAndroidStorageMove::EPhase::Retiring;
        AddMessage(Rows,bRetiring?
            TEXT("The new location is selected. Checking both files again before retiring the old copy."):
            TEXT("Preparing the move as the device allows. The old file stays in place during copying and verification."),
            18,ContentMuted);
        AddAction(Rows,bRetiring?TEXT("KEEP BOTH COPIES"):TEXT("STOP MOVE"),TEXT("package/cancel"));
        return;
    }
#endif
    if (ContentDisableReview.IsSet())
    {
        const auto* Target=ContentLibrary.Find(ContentDisableReview.Target);
        AddMessage(Rows,Target?TEXT("Disable ")+Target->Title.ToString()+TEXT("?"):TEXT("Disable content?"),24,ContentGold);
        AddMessage(Rows,TEXT("Content that depends on this will also be disabled. Your owned characters, progress and saved history are retained."),17);
        for (const auto& Source:ContentDisableReview.Affected)
        {
            if (!(Source.bHasRecord && Source.Record.bActivated) && !(Source.bHasNativeSnapshot && Source.Native.bContentAdmitted)) continue;
            // No names, identifiers, counts, or metadata for undiscovered content.
            if (const auto* Visible=ContentLibrary.Find(Source.Id)) AddMessage(Rows,Visible->Title.ToString(),17,ContentMuted);
        }
        if (ContentDisableReview.DomainDependencies.bHasRetainedReceipts)
            AddMessage(Rows,TEXT("Saved Domain constructions retain sources in this content. Their origins remain saved; restoring those powers requires the exact recorded sources to be available."),17,ContentWarning);
        if (!ContentDisableReview.DomainDependencies.bComplete)
            AddMessage(Rows,TEXT("Some saved Domain source details could not be checked. Their saved history is retained."),17,ContentWarning);
        const auto& Saved=ContentDisableReview.GameplayDependencies;
        if (Saved.bEncounter)
            AddMessage(Rows,TEXT("Resuming a saved encounter may require restoring this exact content version."),17,ContentWarning);
        if (Saved.bHistorical)
            AddMessage(Rows,TEXT("Past encounters keep their original content references. Their records will remain available."),17,ContentMuted);
        // Keep private identities, geography and undiscovered activities out of the review.
        if (Saved.bWorld || Saved.bActivity || Saved.bIdentity)
            AddMessage(Rows,TEXT("Some saved activity uses this content. You may need to restore the recorded version to continue."),17,ContentWarning);
        if (!Saved.bComplete)
            AddMessage(Rows,TEXT("Some older content requirements could not be verified. Your progress will be kept."),17,ContentWarning);
        if (ContentDisableReview.HasLiveConsumers())
            AddMessage(Rows,TEXT("Some of this content is currently in use. Leave the active World or close the activity using it before disabling it."),17,ContentWarning);
        AddAction(Rows,TEXT("CONFIRM DISABLE"),TEXT("package/disable/")+ContentDisableReview.Target.ToString());
        AddAction(Rows,TEXT("KEEP ENABLED"),TEXT("package/cancel"));
        if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
        return;
    }
    if (RetainedContentTarget.IsValid())
    {
        const auto* Entry=ContentLibrary.Find(RetainedContentTarget);
        if (!Entry) { ClearContentPackageReview(); return; }
        AddMessage(Rows,TEXT("RETAINED CONTENT · ")+Entry->Title.ToString(),24,ContentGold);
        AddMessage(Rows,FString::Printf(TEXT("Currently selected version: %d"),RetainedContentCurrent.Version),17,ContentMuted);
        if (RetainedContentChoices.IsValidIndex(PendingRetainedContentChoice))
        {
            const auto& Choice=RetainedContentChoices[PendingRetainedContentChoice];
            AddMessage(Rows,FString::Printf(TEXT("Select retained version %d?"),Choice.Version),22,ContentGold);
            AddMessage(Rows,TEXT("The saved copy will be checked before replacing the selected installation. Your owned characters and saved history remain intact. Enable the content separately when it is ready."),17);
            if (bExternalContentReview)
            {
                AddMessage(Rows,TEXT("Choose an archive containing this exact previously installed revision. It must match the original authenticated content. A different file cannot replace it."),17,ContentMuted);
#if PLATFORM_ANDROID
                if (ContentRepair && ContentRepair->PreparingInstall())
                {
                    AddMessage(Rows,TEXT("Checking the archive and preparing an exact copy. Going back stops the repair and keeps the draft."),16,ContentMuted);
                }
                else if (ContentRepair)
                {
                    const bool bPicking=!PendingContentTransferPath.IsEmpty();
                    AddAction(Rows,ExternalContentStage.IsEmpty()?TEXT("CHOOSE FILE"):TEXT("CHOOSE ANOTHER FILE"),
                        TEXT("package/pick-external/")+RetainedContentReviewToken.ToString(),!bPicking);
                    if (!ExternalContentStage.IsEmpty())
                    {
                        const bool bSaved=ContentRepair->IsRecoveredDraft(ExternalContentStage);
                        const bool bReceived=!bPicking && (bSaved || FOGAndroidBackupDocumentBridge::HasCompletedImport(ExternalContentStage));
                        const FString Problem=bSaved?FString():ImportProblem(ExternalContentStage);
                        if (!Problem.IsEmpty()) AddMessage(Rows,Problem,16,ContentWarning);
                        else if (bSaved) AddMessage(Rows,TEXT("An earlier repair draft was found. Its contents still need to be verified."),16,ContentMuted);
                        else AddMessage(Rows,bReceived?TEXT("File received. After successful replacement the temporary copy can be removed. Your original stays in Android Files."):
                            TEXT("Complete the file selection in Android Files, then verify the received file."),16,ContentMuted);
                        AddAction(Rows,bSaved?TEXT("VERIFY AND REPAIR FROM SAVED DRAFT"):TEXT("VERIFY AND REPAIR FROM FILE"),
                            TEXT("package/confirm-external/")+RetainedContentReviewToken.ToString(),bReceived);
                    }
                }
#else
                auto* Path=WidgetTree->ConstructWidget<UEditableTextBox>();
                Path->SetHintText(FText::FromString(TEXT("Absolute path to the content archive (.pak)")));
                Path->SetText(FText::FromString(ExternalContentSource)); FOGNativeUiStyle::StyleSearch(*Path);
                Path->OnTextChanged.AddDynamic(this,&ThisClass::HandleExternalContentSource);
                Rows->AddChildToVerticalBox(Path)->SetPadding(FMargin(0,8));
                AddAction(Rows,TEXT("VERIFY AND INSTALL FILE"),TEXT("package/confirm-external/")+RetainedContentReviewToken.ToString());
#endif
                AddAction(Rows,TEXT("BACK TO VERSION"),TEXT("package/back-external"));
            }
            else
            {
                AddAction(Rows,TEXT("VERIFY AND RESTORE"),TEXT("package/confirm-retained/")+RetainedContentReviewToken.ToString(),Choice.bFilePresent);
                AddAction(Rows,TEXT("REPAIR FROM ARCHIVE"),TEXT("package/external-review/")+RetainedContentReviewToken.ToString());
                AddAction(Rows,TEXT("CHOOSE ANOTHER VERSION"),TEXT("package/back-retained"));
            }
        }
        else
        {
            AddMessage(Rows,TEXT("Previously installed copies. Integrity and compatibility are checked when you restore one."),17,ContentMuted);
            for (int32 I=0;I<RetainedContentChoices.Num();++I)
            {
                const auto& Choice=RetainedContentChoices[I];
                FString Label=FString::Printf(TEXT("Version %d"),Choice.Version);
                Label+=Choice.Version==RetainedContentCurrent.Version&&Choice.ContentHash==RetainedContentCurrent.ContentHash?
                    TEXT(" · Repair current selection"):Choice.Version>RetainedContentCurrent.Version?TEXT(" · Newer retained copy"):TEXT(" · Earlier retained copy");
                Label+=Choice.bFilePresent?TEXT(" · Copy found"):TEXT(" · File missing");
                AddAction(Rows,Label,TEXT("package/choose-retained/")+FString::FromInt(I));
            }
            if (RetainedContentChoices.IsEmpty()) AddMessage(Rows,TEXT("No retained copies are available on this device."),17,ContentMuted);
        }
        AddAction(Rows,TEXT("RETURN TO LIBRARY"),TEXT("package/cancel"));
        if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
        return;
    }
#if PLATFORM_ANDROID
    {
        IFileManager& Files=IFileManager::Get();
        const bool bTrusted=FOGAuthenticatedPackageDelivery::HasConfiguredTrust();
        const bool bPending=DeliveryTransferPending();
        const FString Directory=DeliveryStageDirectory(ContentDeliveryStage);
        if (bTrusted && !ContentDeliveryApplication)
        {
            ContentDeliveryApplication=MakeShared<FOGDeliveryApplicationReview>(
                FSimpleDelegate::CreateWeakLambda(this,[this]()
                {
                    // A trip to the system picker may keep the selected
                    // locator, but never a checked installation or its token.
                    if (ContentDeliverySet && !ContentDeliverySet->IsAwaitingCopy())
                    {
                        ContentDeliverySet.Reset();
                        ContentPackageFeedback=TEXT("Review paused. Check the files again. Earlier installations remain in place.");
                    }
                }));
        }
        if (Directory.IsEmpty())
        {
            if (ContentDeliveryApplication) ContentDeliveryApplication->Dismiss();
            PendingCatalogReviewStage.Reset();
        }
        if (bTrusted) AddMessage(Rows,TEXT("INSTALL OR REPAIR SIGNED CONTENT"),22,ContentGold);
        FString TransferStage;
        int32 Staged=0,Total=0;
        FName Problem;
        if (bPending && FOGAndroidBackupDocumentBridge::DeliveryFolderStatus(TransferStage,Staged,Total,Problem))
        {
            PendingContentTransferPath=DeliveryStageRoot();
            LastStagedMemberCount=Staged;
            AddMessage(Rows,Total>0?FString::Printf(TEXT("Copying delivery folder · %d of %d filesets staged"),Staged,Total):
                FString(TEXT("Choose the folder containing the delivery index and packages.")),17,ContentMuted);
            AddMessage(Rows,TEXT("Nothing will be installed until you review the signed files."),16,ContentMuted);
            AddAction(Rows,TEXT("STOP COPYING"),TEXT("package/delivery/stop-folder"));
            if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
            return;
        }
        if (!Directory.IsEmpty())
        {
            const bool bEnvelope=Files.FileSize(*FPaths::Combine(Directory,TEXT("delivery.json")))>0;
            const bool bChosen=Files.FileExists(*FPaths::Combine(Directory,TEXT("chosen.json")));
            const int64 PakSize=Files.FileSize(*FPaths::Combine(Directory,TEXT("content.pak")));
            const bool bPak=PakSize>0;
            const bool bNeedsCheck=bChosen || bEnvelope || FOGSignedDeliverySet::IsFolder(Directory);
            if (bTrusted && bNeedsCheck && !bPending && !ContentDeliveryDiscardToken.IsValid())
                ContentDeliveryApplication->Request();
            if (bPak) AddMessage(Rows,TEXT("Temporary archive · ")+FormatContentBytes(PakSize),17,ContentMuted);
            if (ContentDeliveryDiscardToken.IsValid())
            {
                AddMessage(Rows,TEXT("Remove only this delivery’s temporary copies? Your original files, installed versions and saved journey stay intact."),17,ContentWarning);
                AddAction(Rows,TEXT("REMOVE TEMPORARY COPIES"),TEXT("package/delivery/remove/")+ContentDeliveryDiscardToken.ToString(),!bPending);
                AddAction(Rows,TEXT("KEEP THESE FILES"),TEXT("package/delivery/back"),!bPending);
            }
            else
            {
                if (!bTrusted) AddMessage(Rows,TEXT("This version of the game cannot verify signed deliveries. Keep your original files."),17,ContentWarning);
                else if (bNeedsCheck && !bPending && !ContentDeliveryApplication->Ready())
                {
                    if (ContentDeliveryApplication->Failed())
                    {
                        AddMessage(Rows,TEXT("The installed game could not be verified. Your delivery files are still here."),17,ContentWarning);
                        AddAction(Rows,TEXT("CHECK GAME AGAIN"),TEXT("package/delivery/retry-game"));
                    }
                    else AddMessage(Rows,TEXT("Checking this installation. You can leave and return to these files."),17,ContentMuted);
                }
                else if (ContentDeliveryApplication->PreparingInstall() && !ContentDeliverySet)
                {
                    AddMessage(Rows,TEXT("Copying and verifying the archive. Your earlier files and activation choices are unchanged."),17,ContentMuted);
                    AddAction(Rows,TEXT("STOP INSTALLING"),TEXT("package/delivery/stop-set"));
                    if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
                    return;
                }
                else if (FOGSignedDeliverySet::IsFolder(Directory))
                {
                    if (ContentDeliverySet && !ContentDeliverySet->BelongsTo(Directory)) ContentDeliverySet.Reset();
                    const auto& Set=ContentDeliverySet;
                    if (Set && (Set->IsReviewing() || Set->IsInstalling()))
                    {
                        AddMessage(Rows,Set->IsReviewing()?
                            FString::Printf(TEXT("Checking signatures and archives · %d of %d"),Set->Checked(),Set->Count()):
                            FString::Printf(TEXT("Verifying installations · %d of %d confirmed"),Set->Installed(),Set->Count()),18,ContentMuted);
                        AddMessage(Rows,TEXT("Stopping leaves completed installations in place. No activation choices change."),16,ContentMuted);
                        AddAction(Rows,Set->IsReviewing()?TEXT("STOP CHECKING"):TEXT("STOP INSTALLING"),TEXT("package/delivery/stop-set"));
                        if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
                        return;
                    }
                    if (Set && Set->IsBrowsing())
                    {
                        AddMessage(Rows,TEXT("Verified catalog · ")+Set->Title(),19,ContentGold);
                        AddMessage(Rows,TEXT("Choose one edition. Each size includes its required files. Allow space for both the temporary copies and the installation."),16,ContentMuted);
                        const int32 First=Set->ChoicePage();
                        const int32 End=FMath::Min(First+4,Set->ChoiceCount());
                        const FString Token=Set->Confirmation()+TEXT("/");
                        for (int32 I=First;I<End;++I)
                        {
                            const auto& Choice=Set->Choice(I);
                            AddMessage(Rows,Choice.Title,18,ContentGold);
                            AddMessage(Rows,FString::Printf(TEXT("%s · %d deliveries"),*FormatContentBytes(Choice.Bytes),
                                Choice.Members.Num()),17,ContentMuted);
                            AddAction(Rows,TEXT("COPY FROM ORIGINAL FOLDER"),TEXT("package/delivery/copy-choice/")+Token+LexToString(I),!bPending);
                            AddAction(Rows,TEXT("CHECK EXISTING COPIES"),TEXT("package/delivery/check-choice/")+Token+LexToString(I),!bPending);
                        }
                        if (First>0) AddAction(Rows,TEXT("PREVIOUS CHOICES"),TEXT("package/delivery/catalog-page/")+Token+LexToString(FMath::Max(0,First-4)));
                        if (End<Set->ChoiceCount()) AddAction(Rows,TEXT("MORE CHOICES"),TEXT("package/delivery/catalog-page/")+Token+LexToString(End));
                        AddMessage(Rows,TEXT("To copy, select the same delivery folder again. You can review each choice without installing it."),16,ContentMuted);
                    }
                    else if (Set && Set->IsReady())
                    {
                        if (Set->HasCatalog()) AddMessage(Rows,Set->Title()+TEXT(" · ")+Set->SelectedTitle(),18,ContentGold);
                        AddMessage(Rows,FString::Printf(TEXT("%d individually signed deliveries match this installation."),Set->Count()),18,ContentGold);
                        AddMessage(Rows,TEXT("Install in the checked dependency order? Each installation is separate. If one fails, earlier changes remain. Nothing is enabled or granted automatically."),17,ContentMuted);
                        AddAction(Rows,TEXT("INSTALL CHECKED DELIVERIES"),TEXT("package/delivery/install-set/")+Set->Confirmation(),!bPending);
                    }
                    else
                    {
                        const bool bCatalog=Files.FileExists(*FPaths::Combine(Directory,TEXT("distribution_catalog.json")));
                        AddMessage(Rows,bCatalog?TEXT("Verify the catalog before viewing editions or copying their archives."):
                            TEXT("No signed catalog. Check the individual signatures, required versions and archive contents. A folder listing alone cannot authorize installation."),17,ContentMuted);
                        AddAction(Rows,bCatalog?TEXT("VERIFY CATALOG"):TEXT("CHECK DELIVERY SET"),TEXT("package/delivery/review-set"),!bPending);
                        AddAction(Rows,TEXT("RESUME FROM ORIGINAL FOLDER"),TEXT("package/delivery/folder"),!bPending);
                    }
                }
                else
                {
                    AddMessage(Rows,bPending?TEXT("Finish the Android Files transfer, then check the staged files."):
                        bChosen?TEXT("Check the chosen document against this installation before using it. Your earlier files stay in place until the check succeeds."):
                        bEnvelope && bPak?TEXT("Verify the document and archive together. Installation does not grant ownership or change activation."):
                        bEnvelope?TEXT("Choose the archive supplied with this document."):
                        TEXT("Choose the signed delivery document supplied with your content."),17,ContentMuted);
                    if (bChosen)
                    {
                        AddAction(Rows,TEXT("VERIFY AND USE DOCUMENT"),TEXT("package/delivery/use"),!bPending);
                        if (bEnvelope) AddAction(Rows,TEXT("KEEP EARLIER DOCUMENT"),TEXT("package/delivery/keep"),!bPending);
                    }
                    else if (bEnvelope)
                    {
                        if (bPak) AddAction(Rows,TEXT("VERIFY AND INSTALL"),TEXT("package/delivery/confirm"),!bPending);
                        AddAction(Rows,bPak?TEXT("CHOOSE ANOTHER ARCHIVE"):TEXT("CHOOSE CONTENT ARCHIVE"),TEXT("package/delivery/pak"),!bPending);
                    }
                    AddAction(Rows,bEnvelope || bChosen?TEXT("CHOOSE ANOTHER DOCUMENT"):TEXT("CHOOSE SIGNED DOCUMENT"),TEXT("package/delivery/document"),!bPending);
                    AddAction(Rows,TEXT("CHECK STAGED FILES"),TEXT("package/delivery/check"));
                }
                AddAction(Rows,TEXT("DISCARD TEMPORARY COPIES"),TEXT("package/delivery/discard"),!bPending);
                AddAction(Rows,TEXT("RETURN TO STAGED DELIVERIES"),TEXT("package/delivery/back"),!bPending);
            }
            if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
            return;
        }
        else
        {
            if (bTrusted)
            {
                AddMessage(Rows,TEXT("Open a delivery folder to browse signed editions before copying. Older sets without a catalog copy all files for individual review."),16,ContentMuted);
                AddAction(Rows,TEXT("CHOOSE DELIVERY FOLDER"),TEXT("package/delivery/folder"),!bPending);
                AddAction(Rows,TEXT("CHOOSE INDIVIDUAL FILES"),TEXT("package/delivery/new"),!bPending);
            }
            // Picker publication is atomic. A restarted process can resume
            // complete staged documents, but only after explicit user selection.
            TArray<FString> Directories;
            Files.FindFiles(Directories,*FPaths::Combine(DeliveryStageRoot(),TEXT("*")),false,true);
            struct FStageView { FString Id; FDateTime Time; int64 Bytes; bool bSet; };
            TArray<FStageView> Stages;
            for (const FString& Name:Directories)
            {
                const FString Candidate=DeliveryStageDirectory(Name);
                if (Candidate.IsEmpty()) continue;
                const int64 Bytes=Files.FileSize(*FPaths::Combine(Candidate,TEXT("content.pak")));
                const bool Chosen=Files.FileExists(*FPaths::Combine(Candidate,TEXT("chosen.json")));
                const bool IsSet=FOGSignedDeliverySet::IsFolder(Candidate);
                if (!IsSet && Bytes<0 && !Chosen)
                {
                    // Finishable pre-upgrade stages remain selectable. A legacy
                    // marker alone is never authorization to install or delete.
                    if (Files.FileExists(*FPaths::Combine(Candidate,TEXT("installed.txt")))) continue;
                    if (!Files.FileExists(*FPaths::Combine(Candidate,TEXT("delivery.json"))))
                    {
                        TArray<FString> Pending;
                        Files.FindFiles(Pending,*FPaths::Combine(Candidate,TEXT("og-import-*.pending")),true,false);
                        if (Pending.IsEmpty()) continue;
                    }
                }
                Stages.Add(FStageView{Name,Files.GetTimeStamp(*Candidate),Bytes,IsSet});
            }
            Stages.Sort([](const FStageView& A,const FStageView& B)
            { return A.Time!=B.Time?A.Time>B.Time:A.Id<B.Id; });
            for (int32 Index=0;Index<FMath::Min(Stages.Num(),ContentPackageVisibleLimit);++Index)
            {
                const FStageView& Stage=Stages[Index];
                FString Caption=!bTrusted?TEXT("REVIEW TEMPORARY FILES"):
                    Stage.bSet?TEXT("REVIEW DELIVERY SET"):TEXT("RESUME DELIVERY");
                if (Stage.Time!=FDateTime::MinValue()) Caption+=TEXT(" · ")+FText::AsDateTime(Stage.Time).ToString();
                else Caption+=TEXT(" · ")+FText::AsNumber(Index+1).ToString();
                if (Stage.Bytes>0) Caption+=TEXT(" · ")+FormatContentBytes(Stage.Bytes);
                AddAction(Rows,Caption,TEXT("package/delivery/resume/")+Stage.Id,!bPending);
            }
            if (Stages.Num()>ContentPackageVisibleLimit) AddAction(Rows,TEXT("SHOW MORE DELIVERIES"),TEXT("package/more"));
        }
        if (bTrusted) AddMessage(Rows,TEXT("Only a delivery authorized for this exact application can be installed. Existing content must be disabled before replacement."),15,ContentMuted);
    }
#endif
    const FString Query=ContentPackageSearch.TrimStartAndEnd();
    int32 Matching=0,Shown=0,Enabled=0,Attention=0;
    int64 MeasuredBytes=0;
    bool bSizeOverflow=false;
    TSet<FString> MeasuredPaths;
    FName LastGroup;
    UHorizontalBox* Pair=nullptr;
    int32 PairCount=0;
    const auto FinishPair=[&]()
    {
        if (bTwoColumns && Pair && PairCount==1)
        {
            auto* Empty=WidgetTree->ConstructWidget<USizeBox>();
            Pair->AddChildToHorizontalBox(Empty)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        }
    };
    for (const auto& Entry:ContentLibrary.Entries)
    {
        if (Entry.State==EOGNativeContentState::Enabled || Entry.State==EOGNativeContentState::Included) ++Enabled;
        if (Entry.State==EOGNativeContentState::NeedsAttention) ++Attention;
        // Count actual measured selected files only. Do not extrapolate to
        // unmounted collections, retained revisions, or free device space.
        if (Entry.bExternal && Entry.bNativeSnapshotMatches && Entry.Native.FileSizeBytes.IsSet() &&
            !Entry.Record.InstallUri.IsEmpty() && Entry.Native.FileSizeBytes.GetValue()>=0 &&
            !MeasuredPaths.Contains(Entry.Record.InstallUri))
        {
            MeasuredPaths.Add(Entry.Record.InstallUri);
            const int64 Bytes=Entry.Native.FileSizeBytes.GetValue();
            if (Bytes>MAX_int64-MeasuredBytes) bSizeOverflow=true;
            else MeasuredBytes+=Bytes;
        }
        if ((!ContentPackageGroup.IsNone() && Entry.Group!=ContentPackageGroup) || !MatchesFilter(Entry,ContentPackageStateFilter)) continue;
        const FString SearchText=Entry.Title.ToString()+TEXT(" ")+Entry.Description.ToString()+TEXT(" ")+FOGNativeContentLibrary::GroupLabel(Entry.Group).ToString();
        if (!Query.IsEmpty() && !SearchText.Contains(Query,ESearchCase::IgnoreCase)) continue;
        ++Matching;
        if (Shown>=ContentPackageVisibleLimit && ExpandedContentPackage!=Entry.Record.PackageId) continue;
        ++Shown;
        if (LastGroup!=Entry.Group)
        {
            FinishPair();
            LastGroup=Entry.Group; Pair=nullptr; PairCount=0;
            AddMessage(Rows,FOGNativeContentLibrary::GroupLabel(Entry.Group).ToString().ToUpper(),21,ContentGold);
        }
        auto* Body=WidgetTree->ConstructWidget<UVerticalBox>();
        auto* Padding=WidgetTree->ConstructWidget<UBorder>();
        Padding->SetBrushColor(FLinearColor::Transparent); Padding->SetPadding(FMargin(16.f)); Padding->AddChild(Body);
        auto* Card=FOGNativeUiStyle::Surface(*WidgetTree,Padding,EOGNativeSurface::Panel,
            ExpandedContentPackage==Entry.Record.PackageId);
        if (bTwoColumns)
        {
            if (!Pair || PairCount==2)
            { Pair=WidgetTree->ConstructWidget<UHorizontalBox>(); Rows->AddChildToVerticalBox(Pair); PairCount=0; }
            auto* Slot=Pair->AddChildToHorizontalBox(Card);
            Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill)); Slot->SetPadding(FMargin(0.f,6.f,8.f,6.f));
            ++PairCount;
        }
        else Rows->AddChildToVerticalBox(Card)->SetPadding(FMargin(0.f,6.f));
        AddMessage(Body,Entry.Title.ToString(),23);
        FString State=FOGNativeContentLibrary::StateLabel(Entry.State).ToString();
        if (Entry.bExternal && Entry.State==EOGNativeContentState::Enabled)
            State+=Entry.bNativeReady?TEXT(" · Available now"):TEXT(" · Loads when needed");
        AddMessage(Body,State,16,Entry.State==EOGNativeContentState::NeedsAttention?ContentWarning:ContentGold);
        AddMessage(Body,FString::Printf(TEXT("Version %d · %s"),Entry.Record.Version,*MeasuredSize(Entry)),15,ContentMuted);
        AddMessage(Body,FOGNativeContentLibrary::StorageLabel(Entry).ToString(),15,ContentMuted);
        if (Entry.State==EOGNativeContentState::NeedsAttention)
        {
            const TCHAR* Guidance=Entry.bHasNativeSnapshot && !Entry.bNativeSnapshotMatches?
                TEXT("Another revision is still loaded. Close the activity using it before changing this content."):
                !Entry.bRecordedInstalled?TEXT("Restore the installed files to use this content again. Your saved history remains available."):
                TEXT("This content could not be made available. Try enabling it again, or restore its installed files.");
            AddMessage(Body,Guidance,16,ContentWarning);
        }
        const FString Id=Entry.Record.PackageId.ToString();
        if (Entry.bExternal)
        {
            if (Entry.Record.bActivated)
            {
                if (Entry.State==EOGNativeContentState::NeedsAttention) AddAction(Body,TEXT("TRY ENABLING AGAIN"),TEXT("package/activate/")+Id);
                AddAction(Body,TEXT("DISABLE CONTENT"),TEXT("package/review-disable/")+Id);
            }
            else if (Entry.bRecordedInstalled) AddAction(Body,TEXT("ENABLE CONTENT"),TEXT("package/activate/")+Id);
        }
        const bool bExpanded=ExpandedContentPackage==Entry.Record.PackageId;
        AddAction(Body,bExpanded?TEXT("CLOSE DETAILS"):TEXT("DETAILS AND REQUIREMENTS"),TEXT("package/details/")+Id);
        if (!bExpanded) continue;
        if (!Entry.Description.IsEmpty()) AddMessage(Body,Entry.Description.ToString(),17);
        AddMessage(Body,TEXT("Updates have not been checked."),15,ContentMuted);
        if (Entry.bExternal && !Entry.bNativeReady)
            AddMessage(Body,TEXT("Local files and compatibility are checked when this content is loaded."),15,ContentMuted);
        AddMessage(Body,TEXT("REQUIRED CONTENT"),18,ContentGold);
        bool bHiddenRequirement=false;
        if (Entry.Requirements.IsEmpty()) AddMessage(Body,TEXT("No additional content is required."),16,ContentMuted);
        for (const auto& Required:Entry.Requirements)
        {
            const auto* Dependency=ContentLibrary.Find(Required.DependencyPackageId);
            if (!Dependency) { bHiddenRequirement=true; continue; }
            const auto* Pin=Entry.ExactRequirements.Find(Required.DependencyPackageId);
            const bool bExactVersion=Pin && Pin->ExactVersion>0;
            const FString VersionLabel=bExactVersion?FString::Printf(TEXT("Version %d"),Pin->ExactVersion):
                FString::Printf(TEXT("Version %d or newer"),Required.MinimumVersion);
            AddMessage(Body,Dependency->Title.ToString()+TEXT(" · ")+VersionLabel,16);
            const bool bVersionReady=bExactVersion?Dependency->Record.Version==Pin->ExactVersion:
                Dependency->Record.Version>=Required.MinimumVersion;
            const bool bPayloadReady=!Pin || Pin->ExactContentHash.IsEmpty() ||
                Dependency->Record.ContentHash.Equals(Pin->ExactContentHash,ESearchCase::IgnoreCase);
            AddMessage(Body,bVersionReady && bPayloadReady?FOGNativeContentLibrary::StateLabel(Dependency->State).ToString():
                (bExactVersion || !bPayloadReady?TEXT("This content requires a specific revision."):TEXT("A newer version is required.")),
                15,bVersionReady && bPayloadReady?ContentMuted:ContentWarning);
            AddAction(Body,TEXT("VIEW ")+Dependency->Title.ToString(),TEXT("package/inspect/")+Dependency->Record.PackageId.ToString());
        }
        if (bHiddenRequirement) AddMessage(Body,TEXT("Additional required content is not currently available to this World."),16,ContentMuted);
        if (Entry.bExternal && !Entry.Record.bActivated)
            AddAction(Body,TEXT("RESTORE A RETAINED VERSION"),TEXT("package/retained/")+Id);
        if (Entry.bExternal && !Entry.Record.bActivated && Entry.bRecordedInstalled)
        {
            AddAction(Body,Entry.Record.StorageClass==TEXT("managed_external")?TEXT("MOVE TO APP STORAGE"):TEXT("MOVE TO MANAGED STORAGE"),
                TEXT("package/move/")+Id);
#if PLATFORM_ANDROID
            AddAction(Body,TEXT("EXPORT CONTENT ARCHIVE"),TEXT("package/archive/")+Id);
#endif
        }
    }
    FinishPair();
    if (auto* Summary=ContentPackageSummary.Get())
    {
        FString Caption=FText::Format(
            NSLOCTEXT("NoWorld","ContentLibrarySummary","{0} content collections · {1} enabled · {2} need attention"),
            FText::AsNumber(ContentLibrary.Entries.Num()),FText::AsNumber(Enabled),FText::AsNumber(Attention)).ToString();
        if (!MeasuredPaths.IsEmpty() && !bSizeOverflow)
            Caption+=TEXT("\n")+FText::Format(NSLOCTEXT("NoWorld","MeasuredContentStorage","Measured selected files: {0} across {1} files"),
                FText::FromString(FormatContentBytes(MeasuredBytes)),FText::AsNumber(MeasuredPaths.Num())).ToString();
#if PLATFORM_ANDROID
        if (ContentStorage)
        {
            ContentStorage->BaseCaption=Caption;
            SetContentStorageCaption(*Summary,*ContentStorage);
        }
        else Summary->SetText(FText::FromString(Caption));
#else
        Caption+=TEXT("\n")+NSLOCTEXT("NoWorld","ContentStorageScope","Unmeasured content and retained copies are not included in this storage figure.").ToString();
        Summary->SetText(FText::FromString(Caption));
#endif
        Summary->SetAutoWrapText(true);
    }
    if (Matching==0) AddMessage(Rows,ContentLibrary.Entries.IsEmpty()?TEXT("No content is available in this library yet."):
        TEXT("No content matches these filters."),18,ContentMuted);
    else if (Matching>Shown) AddAction(Rows,TEXT("SHOW MORE CONTENT"),TEXT("package/more"));
    if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
}

void UOGGate12NativeRulerWidget::RestoreContentPackageFocus()
{
    const auto FocusAction=[this]()
    {
        if (ContentPackageFocusAction.IsEmpty() || !WidgetTree) return;
        const FString Requested=MoveTemp(ContentPackageFocusAction);
        WidgetTree->ForEachWidget([&](UWidget* Widget)
        {
            if (auto* Button=Cast<UOGGate12RulerActionButton>(Widget); Button && Button->ActionId==Requested)
            {
                if (auto* Player=GetOwningPlayer()) Button->SetUserFocus(Player);
                else Button->SetKeyboardFocus();
            }
        });
    };
#if PLATFORM_ANDROID
    if (const auto Access=ContentArchive)
    {
        if (bContentPackageCommandInFlight) return;
        auto* Instance=GetGameInstance();
        auto* Session=Instance?Instance->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
        auto* Core=Instance?Instance->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        if (!Session || !Core || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=ContentPackageRulerId ||
            Session->CurrentDestination!=EOGRulerPrimaryDestination::Records || RecordsSection!=4)
        { SuspendContentDeliveryReview(); return; }
        TGuardValue<bool> InFlight(bContentPackageCommandInFlight,true);
        using EPhase=FOGAndroidPackageAccess::EPhase;
        FString Error;
        const auto Phase=Access->Pump(*Core,Error);
        if (Access!=ContentArchive) return;
        if (Phase==EPhase::Checking) { FocusAction(); return; }
        ContentArchive.Reset();
        ContentStorage.Reset();
        ContentPackageFeedback=Phase==EPhase::Activated?TEXT("Content enabled."):
            Phase==EPhase::Picker?TEXT("Choose where to save this content in Android Files."):
            Phase==EPhase::Stopped?TEXT("Archive check stopped. Select the content again to continue."):
            FOGNativeUiStyle::ActionFailure(TEXT("content"),Error).ToString();
        if (Phase==EPhase::Activated) RefreshFromCanonical(); else RefreshContentPackages();
        return;
    }
    if (const auto Move=ContentMove)
    {
        if (bContentPackageCommandInFlight) return;
        auto* Instance=GetGameInstance();
        auto* Session=Instance?Instance->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
        auto* Core=Instance?Instance->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        if (!Session || !Core || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=ContentPackageRulerId ||
            Session->CurrentDestination!=EOGRulerPrimaryDestination::Records || RecordsSection!=4)
        { SuspendContentDeliveryReview(); return; }
        TGuardValue<bool> InFlight(bContentPackageCommandInFlight,true);
        using EPhase=FOGAndroidStorageMove::EPhase;
        FString Error;
        const auto Before=Move->Phase();
        const auto Phase=Move->Pump(*Core,Error);
        if (Move!=ContentMove) return;
        if (Phase==EPhase::Copying || Phase==EPhase::Retiring)
        {
            if (Before!=Phase) RebuildContentPackageRows();
            FocusAction();
            return;
        }
        ContentMove.Reset();
        ContentStorage.Reset();
        ContentPackageFeedback=Phase==EPhase::Complete?TEXT("Content moved. The new copy was verified."):
            Phase==EPhase::Deferred?TEXT("The new location was selected. Old-file cleanup is incomplete. Keep both copies."):
            Phase==EPhase::Unconfirmed?TEXT("The storage selection could not be confirmed. Keep both copies."):
            TEXT("Storage move stopped. Check the original file and available space before trying again.");
        RefreshContentPackages();
        return;
    }
    const auto Application=ContentDeliveryApplication;
    if ((Application && Application->Suspended()) || (ContentRepair && ContentRepair->Suspended())) return;
    if (ContentStorage && ContentStorage->Pump(!PendingContentTransferPath.IsEmpty() ||
        (Application && Application->PreparingInstall()) || (ContentRepair && ContentRepair->PreparingInstall()) ||
        (ContentDeliverySet && ContentDeliverySet->IsInstalling())))
    {
        // A storage read never rebuilds the page or steals input focus.
        if (auto* Summary=ContentPackageSummary.Get(); Summary && !ContentStorage->BaseCaption.IsEmpty())
            SetContentStorageCaption(*Summary,*ContentStorage);
    }
    if (ContentRepair && !bContentPackageCommandInFlight)
    {
        if (ContentRepair->ConsumeRepairInterruption())
        {
            RetainedContentReviewToken=FGuid::NewGuid();
            ContentPackageFeedback=TEXT("Repair stopped. Review the saved file again to continue.");
            RebuildContentPackageRows();
            return;
        }
        if (ContentRepair->InstallReadbackReady())
        {
            auto* Instance=GetGameInstance();
            auto* Session=Instance?Instance->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
            if (!Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=ContentPackageRulerId ||
                !bExternalContentReview || !RetainedContentTarget.IsValid() || !RetainedContentReviewToken.IsValid() ||
                !RetainedContentChoices.IsValidIndex(PendingRetainedContentChoice))
            { ClearContentPackageReview(); return; }
            // Only a previously confirmed, token-bound operation can arrive
            // here. Re-enter the same current selection and receipt checks.
            HandleContentPackageAction(TEXT("package/confirm-external/")+RetainedContentReviewToken.ToString(),*Session);
            return;
        }
    }
    if (Application && !bContentPackageCommandInFlight && !ContentDeliveryStage.IsEmpty() &&
        !ContentDeliveryDiscardToken.IsValid() && PendingContentTransferPath.IsEmpty())
    {
        bool bChanged=Application->Pump();
        if (bChanged && Application->Failed() && ContentDeliverySet)
        {
            ContentDeliverySet.Reset();
            ContentPackageFeedback=TEXT("The installation could not be checked. Review the copied files again.");
        }
        if (Application->Ready() && (bChanged || !PendingCatalogReviewStage.IsEmpty()))
        {
            FOGDeliveryApplicationReview::FScope Scope(Application);
            if (ContentDeliverySet && !ContentDeliverySet->MatchesCurrentApplication())
            {
                ContentDeliverySet.Reset();
                ContentPackageFeedback=TEXT("This delivery does not match the current installation. Check your original files.");
            }
            if (!PendingCatalogReviewStage.IsEmpty())
            {
                const bool bCurrent=PendingCatalogReviewStage==ContentDeliveryStage;
                PendingCatalogReviewStage.Reset();
                const FString Selected=DeliveryStageDirectory(ContentDeliveryStage);
                if (bCurrent && !Selected.IsEmpty() && FOGSignedDeliverySet::IsFolder(Selected))
                {
                    FString Failure;
                    ContentDeliverySet=FOGSignedDeliverySet::Open(Selected,Failure);
                    if (!ContentDeliverySet || !ContentDeliverySet->IsBrowsing())
                    {
                        ContentDeliverySet.Reset();
                        ContentPackageFeedback=TEXT("This catalog could not be verified for this installation. No archives were opened.");
                    }
                    else ContentPackageFeedback=TEXT("Catalog verified. No archives copied yet.");
                }
                bChanged=true;
            }
        }
        if (bChanged) RebuildContentPackageRows();
    }
    // Called by the active Records/Content page's existing tick. A long
    // provider transfer may finish well after Android resumed our activity.
    // Refresh only the matching review, never a later picker or another page.
    if (!PendingContentTransferPath.IsEmpty() && !bContentPackageCommandInFlight &&
        FPlatformTime::Seconds()>=NextContentTransferCheck)
    {
        NextContentTransferCheck=FPlatformTime::Seconds()+0.25;
        const bool bPending=DeliveryTransferPending();
        if (PendingContentTransferPath==DeliveryStageRoot())
        {
            FString Stage;
            FName Problem;
            int32 Complete=0,Total=0;
            const bool bFolder=FOGAndroidBackupDocumentBridge::DeliveryFolderStatus(Stage,Complete,Total,Problem);
            if (!bPending)
            {
                PendingContentTransferPath.Reset();
                const FName Outcome=FOGAndroidBackupDocumentBridge::GetImportOutcome(DeliveryStageRoot());
                if (bFolder && FOGSignedDeliverySet::IsFolder(DeliveryStageDirectory(Stage)))
                    ContentDeliveryStage=Stage;
                FString Failure;
                const FString Selected=DeliveryStageDirectory(Stage);
                const bool bCopied=Outcome==TEXT("staged_collection") && bFolder && Complete==Total &&
                    !Selected.IsEmpty() && FOGSignedDeliverySet::IsFolder(Selected);
                if (bCopied && Total==0)
                {
                    PendingCatalogReviewStage=Stage;
                    ContentPackageFeedback=TEXT("Catalog received. No archives copied yet.");
                }
                else if (bCopied && ContentDeliverySet && ContentDeliverySet->IsAwaitingCopy())
                {
                    if (!ContentDeliverySet->BelongsTo(Selected) || !ContentDeliverySet->CopyCompleted(Complete,Failure))
                    {
                        ContentDeliverySet.Reset();
                        ContentPackageFeedback=TEXT("The copied files don’t match your choice. Verify the catalog again.");
                    }
                    else ContentPackageFeedback=TEXT("Files copied. Checking individual deliveries before installation.");
                }
                else if (bCopied && Total>0)
                    ContentPackageFeedback=FString::Printf(TEXT("Staged %d deliveries. Nothing has been installed yet."),Total);
                else if (Problem==TEXT("space"))
                    ContentPackageFeedback=TEXT("There isn’t enough room to copy and install this selection. Free space or choose a smaller edition.");
                else if (Problem==TEXT("cancelled") || Outcome==TEXT("cancelled"))
                    ContentPackageFeedback=TEXT("Copying stopped. Completed copies are kept. Nothing was installed.");
                else ContentPackageFeedback=FString::Printf(
                    TEXT("Staged %d of %d deliveries. No installation was attempted. Check the original folder and select it again."),Complete,Total);
                if (ContentDeliverySet && ContentDeliverySet->IsAwaitingCopy()) ContentDeliverySet.Reset();
                RebuildContentPackageRows();
            }
            else if (bFolder && Complete!=LastStagedMemberCount) RebuildContentPackageRows();
        }
        else if (!bPending)
        {
            const FString Reviewed=MoveTemp(PendingContentTransferPath);
            PendingContentTransferPath.Reset();
            const bool External=bExternalContentReview && Reviewed==ExternalContentStage;
            const FString Directory=DeliveryStageDirectory(ContentDeliveryStage);
            if (External || (!Directory.IsEmpty() && FPaths::GetPath(Reviewed)==Directory))
            {
                ContentPackageFeedback=ImportProblem(Reviewed);
                if (ContentPackageFeedback.IsEmpty() && FOGAndroidBackupDocumentBridge::HasCompletedImport(Reviewed))
                {
                    if (External) ContentPackageFocusAction=TEXT("package/confirm-external/")+RetainedContentReviewToken.ToString();
                    else ContentPackageFocusAction=FPaths::GetCleanFilename(Reviewed)==TEXT("chosen.json")?
                        TEXT("package/delivery/use"):TEXT("package/delivery/confirm");
                }
                RebuildContentPackageRows();
            }
        }
    }
    // The existing active page tick owns one bounded member transition at
    // a time. Never start installation from a folder callback, relaunch,
    // navigation event or incomplete review.
    const auto Set=ContentDeliverySet;
    if (Application && Application==ContentDeliveryApplication && Application->Ready() &&
        !Set && Application->InstallReadbackReady() && !bContentPackageCommandInFlight)
    {
        TGuardValue<bool> InFlight(bContentPackageCommandInFlight,true);
        FOGDeliveryApplicationReview::FScope Scope(Application);
        UGameInstance* GI=GetGameInstance();
        auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
        auto* Store=Core?Core->GetWorldStore():nullptr;
        const FString ReviewedStage=ContentDeliveryStage;
        const FString Directory=DeliveryStageDirectory(ReviewedStage);
        FString Envelope,Uri,Error;
        bool bPending=false;
        const bool bOk=Core && Core->IsCoreReady() && Store && Store->IsOpen() &&
            !Store->IsWriteTransactionActive() && Session && Session->IsBoundToStoredRuler() &&
            Session->BoundRulerId==ContentPackageRulerId && Session->CurrentDestination==EOGRulerPrimaryDestination::Records &&
            RecordsSection==4 && !Directory.IsEmpty() && !FOGSignedDeliverySet::IsFolder(Directory) &&
            !ContentDeliveryDiscardToken.IsValid() && !DeliveryTransferPending() &&
            !IFileManager::Get().FileExists(*FPaths::Combine(Directory,TEXT("chosen.json"))) &&
            ReadDeliveryDocument(FPaths::Combine(Directory,TEXT("delivery.json")),Envelope,Error) &&
            FOGDeliveryApplicationReview::AdvanceInstall(*Core,Envelope,FPaths::Combine(Directory,TEXT("content.pak")),
                Uri,bPending,Error) && !bPending;
        if (!bOk) Application->StopInstall();
        if (ContentDeliveryApplication!=Application || !IsValid(Core) || Core->GetWorldStore()!=Store ||
            !IsValid(Session) || Session->BoundRulerId!=ContentPackageRulerId ||
            Session->CurrentDestination!=EOGRulerPrimaryDestination::Records || RecordsSection!=4 ||
            ReviewedStage!=ContentDeliveryStage) return;
        if (bOk)
        {
            const bool bCleaned=RemoveDeliveryCopies(ReviewedStage);
            ContentDeliveryStage.Reset();
            ContentPackageFeedback=bCleaned?TEXT("Signed installation verified. Your activation choices are unchanged."):
                TEXT("Signed installation verified. Some temporary copies remain; you can remove them from staged deliveries.");
            RefreshFromCanonical();
        }
        else
        {
            ContentPackageFeedback=TEXT("Installation stopped. Check storage and the original delivery before trying again. Your staged files are kept.");
            RebuildContentPackageRows();
        }
        return;
    }
    if (Application && Application==ContentDeliveryApplication && Application->Ready() &&
        (!Application->PreparingInstall() || Application->InstallReadbackReady()) &&
        Set && (Set->IsReviewing() || Set->IsInstalling()) && !bContentPackageCommandInFlight &&
        !ContentDeliveryDiscardToken.IsValid() && FPlatformTime::Seconds()>=NextContentTransferCheck)
    {
        TGuardValue<bool> InFlight(bContentPackageCommandInFlight,true);
        FOGDeliveryApplicationReview::FScope Scope(Application);
        const FString Directory=DeliveryStageDirectory(ContentDeliveryStage);
        UGameInstance* GI=GetGameInstance();
        auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
        if (!Core || !Core->IsCoreReady() || !Core->GetWorldStore() || !Core->GetWorldStore()->IsOpen() ||
            Core->GetWorldStore()->IsWriteTransactionActive() || !Session || !Session->IsBoundToStoredRuler() ||
            Session->BoundRulerId!=ContentPackageRulerId ||
            !Set->BelongsTo(Directory) || !FOGSignedDeliverySet::IsFolder(Directory) || DeliveryTransferPending())
        {
            Application->StopInstall();
            ContentDeliverySet.Reset();
            ContentPackageFeedback=TEXT("Delivery paused. Review the selected folder again. Earlier installations remain in place.");
            RebuildContentPackageRows(); return;
        }
        const bool bInstalling=Set->IsInstalling();
        const int32 Before=Set->Checked();
        FString Error;
        const bool bOk=Set->MatchesCurrentApplication() &&
            (bInstalling?Set->InstallNext(*Core,Error):Set->ReviewNext(Error));
        NextContentTransferCheck=FPlatformTime::Seconds()+0.1;
        if (ContentDeliverySet!=Set || !IsValid(Session) || !IsValid(Core) || Session->BoundRulerId!=ContentPackageRulerId ||
            Session->CurrentDestination!=EOGRulerPrimaryDestination::Records || RecordsSection!=4) return;
        if (!bOk)
        {
            Application->StopInstall();
            ContentPackageFeedback=bInstalling?
                FString::Printf(TEXT("Stopped at delivery %d of %d. %d installations confirmed and retained. Check available space and disable any active revision before retrying."),
                    Set->Installed()+1,Set->Count(),Set->Installed()):
                FString::Printf(TEXT("Couldn’t verify delivery %d of %d. Nothing installed by this review. Select the original folder again."),
                    Set->Checked()+1,Set->Count());
            ContentDeliverySet.Reset();
            RefreshContentPackages(); return;
        }
        if (Set->IsFinished())
        {
            const bool bRemoved=Set->HasCatalog()?Set->ReleaseSelectedCopies():RemoveDeliveryCopies(ContentDeliveryStage);
            ContentPackageFeedback=FString::Printf(TEXT("%d individual installations confirmed. Activation choices are unchanged."),Set->Installed());
            if (Set->HasCatalog()) ContentPackageFeedback+=TEXT(" Your catalog is still available.");
            if (!bRemoved) ContentPackageFeedback+=TEXT(" Some temporary files remain.");
            ContentDeliverySet.Reset(); ContentDeliveryStage.Reset();
            RefreshContentPackages(); return;
        }
        if (bInstalling || Set->Checked()!=Before) RebuildContentPackageRows();
    }
#endif
    if (ContentPackageFocusAction.IsEmpty() || !WidgetTree) return;
#if PLATFORM_ANDROID
    // Keep a picker return's focus request until that action actually exists.
    if (Application && !Application->Ready() && !Application->Failed() &&
        (ContentPackageFocusAction==TEXT("package/delivery/use") ||
         ContentPackageFocusAction==TEXT("package/delivery/confirm"))) return;
#endif
    FocusAction();
}

void UOGGate12NativeRulerWidget::HandleContentPackageReleaseEvents(const TArray<FOGWorldEvent>& Events)
{
    // Events invalidate the projection. Discovery is re-read from its own
    // exact release authority, never inferred from an event label.
    if (Events.ContainsByPredicate([](const FOGWorldEvent& Event)
        { return Event.EventType==TEXT("world_director.activated"); })) bContentPackagesRefresh=true;
}

void UOGGate12NativeRulerWidget::HandleContentPackageAction(const FString& Action,UOGGate12RulerSessionSubsystem& Session)
{
    if (bContentPackageCommandInFlight || RecordsSection!=4 ||
        Session.CurrentDestination!=EOGRulerPrimaryDestination::Records ||
        !Session.IsBoundToStoredRuler() || Session.BoundRulerId!=ContentPackageRulerId) return;
#if PLATFORM_ANDROID
    if (ContentArchive)
    {
        if (Action!=TEXT("package/cancel")) return;
        ContentArchive->Cancel();
        ContentArchive.Reset();
        ContentPackageFeedback=TEXT("Archive check stopped.");
        ContentStorage.Reset();
        RefreshContentPackages();
        return;
    }
    if (ContentMove)
    {
        if (Action!=TEXT("package/cancel")) return;
        ContentMove->Cancel();
        ContentPackageFeedback=ContentMove->Phase()==FOGAndroidStorageMove::EPhase::Cancelled?
            TEXT("Move stopped. The original location was kept."):
            TEXT("Cleanup stopped. Both files were kept. Check the selected location.");
        ContentMove.Reset();
        ContentStorage.Reset();
        RefreshContentPackages();
        return;
    }
#endif
    if (Action==TEXT("package/cancel"))
    {
        ContentPackageFocusAction=RetainedContentTarget.IsValid()?TEXT("package/retained/")+RetainedContentTarget.ToString():
            TEXT("package/review-disable/")+ContentDisableReview.Target.ToString();
        ClearContentPackageReview(); RebuildContentPackageRows(); return;
    }
    if (Action==TEXT("package/refresh"))
    {
        SuspendContentDeliveryReview();
        ClearContentPackageReview(); ContentPackageFeedback.Reset(); RefreshContentPackages(); return;
    }
    if (Action==TEXT("package/more"))
    {
        ContentPackageVisibleLimit=FMath::Min<int64>(MAX_int32,static_cast<int64>(ContentPackageVisibleLimit)+24);
        RebuildContentPackageRows(); return;
    }
    TGuardValue<bool> InFlight(bContentPackageCommandInFlight,true);
    UGameInstance* GI=GetGameInstance();
    auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    auto* Host=Core?Core->GetOptionalPackageHost():nullptr;
    if (RetainedContentTarget.IsValid())
    {
        if (Action==TEXT("package/back-retained"))
        { ClearExternalContentReview(); RetainedContentReviewToken.Invalidate(); PendingRetainedContentChoice=INDEX_NONE; RebuildContentPackageRows(); return; }
        if (Action==TEXT("package/back-external"))
        { ClearExternalContentReview(); RetainedContentReviewToken=FGuid::NewGuid(); RebuildContentPackageRows(); return; }
        if (Action.StartsWith(TEXT("package/choose-retained/")))
        {
            const FString IndexText=Action.Mid(FString(TEXT("package/choose-retained/")).Len());
            const int32 Index=FCString::Atoi(*IndexText);
            if (IndexText==FString::FromInt(Index) && RetainedContentChoices.IsValidIndex(Index))
            { ClearExternalContentReview(); PendingRetainedContentChoice=Index; RetainedContentReviewToken=FGuid::NewGuid(); RebuildContentPackageRows(); }
            return;
        }
        if (!RetainedContentReviewToken.IsValid() || !RetainedContentChoices.IsValidIndex(PendingRetainedContentChoice)) return;
        const FString Token=RetainedContentReviewToken.ToString();
        if (!bExternalContentReview && Action==TEXT("package/external-review/")+Token)
        {
#if PLATFORM_ANDROID
            if ((ContentDeliveryApplication && ContentDeliveryApplication->PreparingInstall()) ||
                (ContentDeliverySet && (ContentDeliverySet->IsInstalling() || ContentDeliverySet->IsReviewing())) ||
                DeliveryTransferPending())
            { ContentPackageFeedback=TEXT("Finish the current transfer before repairing another version."); RebuildContentPackageRows(); return; }
#endif
            ClearExternalContentReview();
            bExternalContentReview=true;
            RetainedContentReviewToken=FGuid::NewGuid();
#if PLATFORM_ANDROID
            ContentRepair=MakeShared<FOGDeliveryApplicationReview>(FSimpleDelegate());
            ContentRepair->SelectRepairDraft(RetainedContentTarget,RetainedContentChoices[PendingRetainedContentChoice],
                false,ExternalContentStage);
#endif
            RebuildContentPackageRows();
            return;
        }
#if PLATFORM_ANDROID
        if (bExternalContentReview && Action==TEXT("package/pick-external/")+Token)
        {
            if (!ContentRepair || ContentRepair->Suspended() || ContentRepair->PreparingInstall()) return;
            FString Detail;
            const auto State=FOGAndroidBackupDocumentBridge::GetTransferState(Detail);
            if (State==TEXT("pending_import") || State==TEXT("pending_export"))
            { ContentPackageFeedback=TEXT("Finish the current file transfer first."); RebuildContentPackageRows(); return; }
            const auto& Choice=RetainedContentChoices[PendingRetainedContentChoice];
            const FString Digest=Choice.ContentHash;
            if (!Digest.StartsWith(TEXT("sha256:"),ESearchCase::CaseSensitive) || Digest.Len()!=71)
            { ContentPackageFeedback=TEXT("This revision lacks its original archive identity."); RebuildContentPackageRows(); return; }
            // A new selection cannot evict other interrupted repair drafts.
            RetainedContentReviewToken=FGuid::NewGuid();
            if (!ContentRepair->SelectRepairDraft(RetainedContentTarget,Choice,true,ExternalContentStage) ||
                !FOGAndroidBackupDocumentBridge::LaunchImport(ExternalContentStage,Detail,Digest.RightChop(7)))
            {
                ContentRepair->SelectRepairDraft(RetainedContentTarget,Choice,false,ExternalContentStage);
                if (Detail.IsEmpty()) Detail=TEXT("A new temporary repair directory could not be created.");
                ContentPackageFeedback=FOGNativeUiStyle::ActionFailure(TEXT("content"),Detail).ToString();
            }
            else
            {
                PendingContentTransferPath=ExternalContentStage;
                ContentPackageFeedback=TEXT("Choose the exact archive in Android Files.");
            }
            RebuildContentPackageRows(); return;
        }
#endif
        const bool bExternal=bExternalContentReview && Action==TEXT("package/confirm-external/")+Token;
        if (!bExternal && (bExternalContentReview || Action!=TEXT("package/confirm-retained/")+Token)) return;
        FString Failure; bool Found=false; FOGContentPackageRecord Current;
        if (!Core || !Store || !RetainedContentChoices.IsValidIndex(PendingRetainedContentChoice) ||
            !Store->TryReadContentPackageRecord(RetainedContentTarget,Found,Current,Failure) || !Found ||
            !FOGNativeContentLibrary::SameRecord(Current,RetainedContentCurrent))
        {
            ClearContentPackageReview(); ContentPackageFeedback=TEXT("The selected content changed. Review it again."); RefreshContentPackages(); return;
        }
        FString Source;
        if (bExternal)
        {
#if PLATFORM_ANDROID
            if (!ContentRepair || ContentRepair->Suspended()) return;
            if (ExternalContentStage.IsEmpty() || !PendingContentTransferPath.IsEmpty() || DeliveryTransferPending() ||
                (!ContentRepair->IsRecoveredDraft(ExternalContentStage) &&
                 !FOGAndroidBackupDocumentBridge::HasCompletedImport(ExternalContentStage)))
            {
                ContentRepair->StopInstall();
                RetainedContentReviewToken=FGuid::NewGuid();
                ContentPackageFeedback=ImportProblem(ExternalContentStage);
                if (ContentPackageFeedback.IsEmpty())
                    ContentPackageFeedback=TEXT("No completed file selection yet. Choose the exact archive and try again.");
                RebuildContentPackageRows(); return;
            }
            Source=ExternalContentStage;
#else
            Source=ExternalContentSource.TrimStartAndEnd();
#endif
            if (Source.IsEmpty() || FPaths::IsRelative(Source) || !FPaths::GetExtension(Source).Equals(TEXT("pak"),ESearchCase::IgnoreCase))
            { ContentPackageFeedback=TEXT("Choose an absolute .pak archive path."); RebuildContentPackageRows(); return; }
        }
        const auto Choice=RetainedContentChoices[PendingRetainedContentChoice];
        const auto Target=RetainedContentTarget;
        bool bReleased=true;
#if PLATFORM_ANDROID
        const auto Repair=ContentRepair;
        if (bExternal && !Repair) return;
        bool bPending=false;
        const bool Restored=bExternal?Repair->AdvanceRepair(*Core,Target,Choice,Source,RetainedContentReviewToken,
            bPending,bReleased,Failure):Core->RestorePlayerRetainedPackageRevision(Target,Choice,Failure);
        if (bExternal && Repair!=ContentRepair) return;
        if (bPending)
        {
            ContentPackageFeedback.Reset();
            RebuildContentPackageRows();
            return;
        }
#else
        const bool Restored=bExternal?Core->RepairPlayerRetainedPackageFile(Target,Choice,Source,Failure):
            Core->RestorePlayerRetainedPackageRevision(Target,Choice,Failure);
#endif
        if (!IsValid(Core) || Core->GetWorldStore()!=Store || !IsValid(&Session) || Session.BoundRulerId!=ContentPackageRulerId ||
            Session.CurrentDestination!=EOGRulerPrimaryDestination::Records || RecordsSection!=4) return;
        if (Restored || !bExternal) ClearContentPackageReview();
        else RetainedContentReviewToken=FGuid::NewGuid(); // Same review may be retried, never replay a queued confirm.
        ContentPackageFeedback=Restored?TEXT("Retained version restored. Enable it when you are ready."):
            FOGNativeUiStyle::ActionFailure(TEXT("content"),Failure).ToString();
        if (Restored && !bReleased) ContentPackageFeedback+=TEXT(" The temporary archive was kept.");
        if (Restored) RefreshFromCanonical(); else RefreshContentPackages();
        return;
    }
    if (ContentDisableReview.IsSet() && !Action.StartsWith(TEXT("package/disable/"))) return;
#if PLATFORM_ANDROID
    if (Action.StartsWith(TEXT("package/delivery/")))
    {
        if (!Core || !Store || !Store->IsOpen() || !Host) return;
        const FString Verb=Action.Mid(17);
        if (ContentDeliveryApplication && ContentDeliveryApplication->Suspended() &&
            Verb!=TEXT("back") && Verb!=TEXT("stop-folder") && Verb!=TEXT("stop-set")) return;
        if (Verb==TEXT("stop-folder") && PendingContentTransferPath==DeliveryStageRoot())
        {
            FOGAndroidBackupDocumentBridge::CancelDeliveryFolder();
            ContentPackageFeedback=TEXT("Stopping after the current read. Your original files are untouched.");
            RebuildContentPackageRows(); return;
        }
        if (DeliveryTransferPending())
        {
            ContentPackageFeedback=TEXT("Finish the pending Android Files transfer first.");
            RebuildContentPackageRows(); return;
        }
        IFileManager& Files=IFileManager::Get();
        if (ContentDeliveryApplication && ContentDeliveryApplication->PreparingInstall() && !ContentDeliverySet)
        {
            if (Verb!=TEXT("stop-set") && Verb!=TEXT("back")) return;
            ContentDeliveryApplication->StopInstall();
            ContentPackageFeedback=TEXT("Installation stopped. Your staged files are kept.");
            RebuildContentPackageRows(); return;
        }
        if (ContentDeliverySet && (ContentDeliverySet->IsReviewing() || ContentDeliverySet->IsInstalling()))
        {
            if (Verb!=TEXT("stop-set") && Verb!=TEXT("back")) return;
            if (ContentDeliveryApplication) ContentDeliveryApplication->StopInstall();
            ContentPackageFeedback=FString::Printf(TEXT("Stopped. %d of %d installations confirmed in this pass. Earlier changes are still in place."),
                ContentDeliverySet->Installed(),ContentDeliverySet->Count());
            ContentDeliverySet.Reset();
            RefreshContentPackages(); return;
        }
        if (Verb==TEXT("back"))
        {
            if (ContentDeliveryDiscardToken.IsValid()) ContentDeliveryDiscardToken.Invalidate();
            else
            {
                const FString EmptyCandidate=DeliveryStageDirectory(ContentDeliveryStage);
                if (!EmptyCandidate.IsEmpty()) Files.DeleteDirectory(*EmptyCandidate,false,false); // Empty only.
                ContentDeliverySet.Reset(); ContentDeliveryStage.Reset();
            }
            ContentPackageFeedback.Reset(); RebuildContentPackageRows(); return;
        }
        const bool bTrusted=FOGAuthenticatedPackageDelivery::HasConfiguredTrust();
        if (bTrusted && Verb==TEXT("folder") && !ContentDeliveryDiscardToken.IsValid() &&
            (ContentDeliveryStage.IsEmpty() || FOGSignedDeliverySet::IsFolder(DeliveryStageDirectory(ContentDeliveryStage))))
        {
            ContentDeliverySet.Reset();
            FString Failure;
            const FString Root=DeliveryStageRoot();
            if (DeliveryStageDirectory(FGuid::NewGuid().ToString(EGuidFormats::Digits)).IsEmpty() ||
                (!Files.DirectoryExists(*Root) && !Files.MakeDirectory(*Root,true)) ||
                !FOGAndroidBackupDocumentBridge::LaunchDeliveryFolder(Root,Failure))
                ContentPackageFeedback=TEXT("Cannot open the delivery folder picker. Check available storage and try again.");
            else
            {
                LastStagedMemberCount=INDEX_NONE; PendingContentTransferPath=Root;
                ContentPackageFeedback.Reset();
            }
            RebuildContentPackageRows(); return;
        }
        if (bTrusted && ContentDeliveryStage.IsEmpty() && Verb==TEXT("new"))
        {
            const FString Fresh=FGuid::NewGuid().ToString(EGuidFormats::Digits).ToLower();
            const FString Directory=DeliveryStageDirectory(Fresh);
            if (Directory.IsEmpty() || Files.DirectoryExists(*Directory) || !Files.MakeDirectory(*Directory,true))
                ContentPackageFeedback=TEXT("Cannot create a fresh delivery staging directory.");
            else { ContentDeliveryStage=Fresh; ContentPackageFeedback.Reset(); }
            RebuildContentPackageRows(); return;
        }
        if (ContentDeliveryStage.IsEmpty() && Verb.StartsWith(TEXT("resume/")))
        {
            const FString Name=Verb.Mid(7),Directory=DeliveryStageDirectory(Name);
            if (!Directory.IsEmpty() && Files.DirectoryExists(*Directory))
            { ContentDeliveryStage=Name; ContentPackageFeedback.Reset(); }
            RebuildContentPackageRows(); return;
        }
        const FString Directory=DeliveryStageDirectory(ContentDeliveryStage);
        if (Directory.IsEmpty() || !Files.DirectoryExists(*Directory))
        {
            ContentDeliverySet.Reset(); ContentDeliveryStage.Reset(); ContentDeliveryDiscardToken.Invalidate();
            ContentPackageFeedback=TEXT("The temporary delivery is no longer available.");
            RebuildContentPackageRows(); return;
        }
        if (ContentDeliveryDiscardToken.IsValid())
        {
            if (Verb!=TEXT("remove/")+ContentDeliveryDiscardToken.ToString()) return;
            ContentDeliverySet.Reset();
            ContentDeliveryDiscardToken.Invalidate();
            if (ContentStorage) ContentStorage->Invalidate();
            if (RemoveDeliveryCopies(ContentDeliveryStage))
            { ContentDeliveryStage.Reset(); ContentPackageFeedback=TEXT("Temporary delivery copies removed."); }
            else ContentPackageFeedback=TEXT("Some temporary files remain. No installed versions or originals were removed.");
            RebuildContentPackageRows(); return;
        }
        if (Verb==TEXT("discard"))
        {
            if (ContentDeliveryApplication) ContentDeliveryApplication->Dismiss();
            PendingCatalogReviewStage.Reset();
            ContentDeliverySet.Reset();
            ContentDeliveryDiscardToken=FGuid::NewGuid(); ContentPackageFeedback.Reset();
            RebuildContentPackageRows(); return;
        }
        if (!bTrusted || !ContentDeliveryApplication || ContentDeliveryApplication->Suspended()) return;
        if (Verb==TEXT("retry-game"))
        {
            ContentDeliveryApplication->Retry();
            ContentPackageFeedback.Reset();
            RebuildContentPackageRows(); return;
        }
        if (Verb!=TEXT("document") && Verb!=TEXT("check") && Verb!=TEXT("keep") &&
            !ContentDeliveryApplication->Ready()) return;
        FOGDeliveryApplicationReview::FScope Scope(ContentDeliveryApplication);
        if (FOGSignedDeliverySet::IsFolder(Directory))
        {
            if (ContentDeliverySet && !ContentDeliverySet->MatchesCurrentApplication())
            {
                ContentDeliverySet.Reset();
                ContentPackageFeedback=TEXT("This installation changed. Check the original delivery again.");
                RebuildContentPackageRows(); return;
            }
            FString Failure;
            if (ContentDeliverySet && ContentDeliverySet->IsBrowsing() && ContentDeliverySet->BelongsTo(Directory) &&
                !ContentDeliveryDiscardToken.IsValid() && (Verb.StartsWith(TEXT("copy-choice/")) ||
                Verb.StartsWith(TEXT("check-choice/")) || Verb.StartsWith(TEXT("catalog-page/"))))
            {
                FString Mode,Selection,Request;
                Verb.Split(TEXT("/"),&Mode,&Selection);
                ContentPackageFeedback.Reset();
                if (Mode==TEXT("catalog-page"))
                {
                    if (!ContentDeliverySet->SetPage(Selection)) ContentPackageFeedback=TEXT("Choose a visible edition.");
                }
                else if (!ContentDeliverySet->SelectChoice(Selection,Mode==TEXT("check-choice"),Request,Failure))
                {
                    ContentDeliverySet.Reset();
                    ContentPackageFeedback=TEXT("Verify the catalog again before choosing an edition.");
                }
                else if (!Request.IsEmpty())
                {
                    const FString Root=DeliveryStageRoot();
                    if (!FOGAndroidBackupDocumentBridge::LaunchDeliveryFolder(Root,Failure,Request))
                    {
                        ContentDeliverySet.Reset();
                        ContentPackageFeedback=TEXT("Cannot open the original folder. Review the catalog and try again.");
                    }
                    else
                    {
                        LastStagedMemberCount=INDEX_NONE; PendingContentTransferPath=Root;
                    }
                }
            }
            else if (Verb==TEXT("review-set"))
            {
                ContentDeliverySet=FOGSignedDeliverySet::Open(Directory,Failure);
                ContentPackageFeedback=ContentDeliverySet?FString():
                    FString(TEXT("The folder is incomplete or targets another installation. Check your original delivery."));
            }
            else if (ContentDeliverySet && ContentDeliverySet->IsReady() &&
                ContentDeliverySet->BelongsTo(Directory) && Verb==TEXT("install-set/")+ContentDeliverySet->Confirmation())
            {
                if (!ContentDeliverySet->BeginInstall(Failure))
                { ContentDeliverySet.Reset(); ContentPackageFeedback=TEXT("The set changed. Check its files again."); }
                else ContentPackageFeedback.Reset();
            }
            RebuildContentPackageRows(); return;
        }
        const FString EnvelopePath=FPaths::Combine(Directory,TEXT("delivery.json"));
        const FString ChosenPath=FPaths::Combine(Directory,TEXT("chosen.json"));
        const FString PakPath=FPaths::Combine(Directory,TEXT("content.pak"));
        FString Error;
        if (Verb==TEXT("check"))
        {
            ContentPackageFeedback=ImportProblem(ChosenPath);
            if (ContentPackageFeedback.IsEmpty()) ContentPackageFeedback=ImportProblem(PakPath);
            RebuildContentPackageRows(); return;
        }
        if (Verb==TEXT("keep") && Files.FileSize(*EnvelopePath)>0)
        {
            ContentPackageFeedback=Files.Delete(*ChosenPath,false,false,true)?
                TEXT("Earlier document kept."):TEXT("Could not remove the temporary replacement. Try again.");
            RebuildContentPackageRows(); return;
        }
        if (Verb==TEXT("use"))
        {
            if (UseChosenDelivery(Directory,Error))
                ContentPackageFeedback=TEXT("Document verified for this installation. The archive will be checked against it.");
            else ContentPackageFeedback=TEXT("This document could not be verified and used. Check that it belongs to this version of the game or choose another.");
            RebuildContentPackageRows(); return;
        }
        if (Verb==TEXT("document") || Verb==TEXT("pak"))
        {
            bool Started=false;
            if (Verb==TEXT("document"))
                Started=FOGAndroidBackupDocumentBridge::LaunchImport(ChosenPath,Error,FString(),FOGAuthenticatedPackageDelivery::MaxEnvelopeCharacters);
            else
            {
                FString Document;
                FOGTrustedOptionalPackageInstall Expected;
                if (Files.FileExists(*ChosenPath) || !ReadDeliveryDocument(EnvelopePath,Document,Error) ||
                    !FOGAuthenticatedPackageDelivery::VerifyForInstalledApplication(Document,Expected,Error))
                {
                    ContentPackageFeedback=TEXT("Choose and verify the signed document for this installation first.");
                    RebuildContentPackageRows(); return;
                }
                Started=FOGAndroidBackupDocumentBridge::LaunchImport(PakPath,Error,Expected.Sha256);
            }
            if (Started) PendingContentTransferPath=Verb==TEXT("document")?ChosenPath:PakPath;
            ContentPackageFeedback=Started?TEXT("Choose the matching file in Android Files."):
                FOGNativeUiStyle::ActionFailure(TEXT("content"),Error).ToString();
            RebuildContentPackageRows(); return;
        }
        if (Verb!=TEXT("confirm") || Files.FileExists(*ChosenPath)) return;
        FString Envelope,Uri;
        bool bPending=false;
        if (Files.FileSize(*PakPath)>0 && ReadDeliveryDocument(EnvelopePath,Envelope,Error) &&
            FOGDeliveryApplicationReview::AdvanceInstall(*Core,Envelope,PakPath,Uri,bPending,Error) && bPending)
            ContentPackageFeedback.Reset();
        else ContentPackageFeedback=TEXT("Couldn’t begin this installation. Keep your original files and check the delivery again.");
        RebuildContentPackageRows();
        return;
    }
#endif
    FString Verb,IdText;
    if (!Action.Mid(8).Split(TEXT("/"),&Verb,&IdText)) return;
    const FOGContentId Id(IdText);
    const auto* Displayed=VisibleContentPackages.Find(Id);
    FOGContentPackageRecord Current;
    bool bFound=false;
    FString Error;
    if (!Store || !Store->IsOpen() || !Displayed ||
        !Store->TryReadContentPackageRecord(Id,bFound,Current,Error) || !bFound ||
        !FOGNativeContentLibrary::SameRecord(*Displayed,Current) ||
        !FOGWorldRegionManifest::IsPlayerVisible(Current,*Store,Host,Core->GetCanonicalWorldTick()))
    {
        ClearContentPackageReview();
        ContentPackageFeedback=Error.IsEmpty()?TEXT("This content changed. Review the refreshed details before continuing."):
            FOGNativeUiStyle::ActionFailure(TEXT("content"),Error).ToString();
        RefreshContentPackages(); return;
    }
    if (Verb==TEXT("details") || Verb==TEXT("inspect"))
    {
        ClearContentPackageReview();
        ExpandedContentPackage=Verb==TEXT("details") && ExpandedContentPackage==Id?FOGContentId():Id;
        if (Verb==TEXT("inspect"))
        {
            ContentPackageSearch.Reset(); ContentPackageGroup=NAME_None; ContentPackageStateFilter=0;
            BuildCurrentPage();
        }
        else RebuildContentPackageRows();
        return;
    }
    if (!Host || Current.InstallUri.IsEmpty() || Current.InstallUri.StartsWith(TEXT("embedded:"),ESearchCase::CaseSensitive)) return;
    if (Verb==TEXT("retained") && !Current.bActivated)
    {
        ClearContentPackageReview();
        if (!Core->ListPlayerRetainedPackageRevisions(Id,RetainedContentChoices,Error))
            ContentPackageFeedback=FOGNativeUiStyle::ActionFailure(TEXT("content"),Error).ToString();
        else { RetainedContentTarget=Id; RetainedContentCurrent=Current; ContentPackageFeedback.Reset(); }
        RebuildContentPackageRows(); return;
    }
    if (Verb==TEXT("review-disable") && Current.bActivated)
    {
        if (!FOGNativeContentLibrary::ReviewDisable(*Store,*Host,Id,Core->GetCanonicalWorldTick(),ContentDisableReview,Error))
            ContentPackageFeedback=FOGNativeUiStyle::ActionFailure(TEXT("content"),Error).ToString();
        else { ContentPackageFeedback.Reset(); ContentPackageFocusAction=TEXT("package/disable/")+IdText; }
        RefreshContentPackages();
        if (PageScroll && ContentDisableReview.IsSet())
            PageScroll->ScrollWidgetIntoView(ContentPackageRows.Get(),false,EDescendantScrollDestination::TopOrLeft);
        return;
    }
    bool bOk=false;
#if PLATFORM_ANDROID
    if (Verb==TEXT("activate") || (Verb==TEXT("archive") && !Current.bActivated))
    {
        if (!PendingContentTransferPath.IsEmpty() || DeliveryTransferPending() ||
            !ContentDeliveryStage.IsEmpty() || (ContentDeliveryApplication && ContentDeliveryApplication->PreparingInstall()))
        { ContentPackageFeedback=TEXT("Finish the current delivery before checking this content."); RebuildContentPackageRows(); return; }
        using EIntent=FOGAndroidPackageAccess::EIntent;
        const bool bActivate=Verb==TEXT("activate");
        const auto* Entry=ContentLibrary.Find(Id);
        FString Name=Entry?FPaths::MakeValidFileName(Entry->Title.ToString()):FString();
        if (Name.IsEmpty()) Name=TEXT("NoWorld Content");
        ContentStorage.Reset();
        ContentArchive=FOGAndroidPackageAccess::Start(*Core,Current,bActivate?EIntent::Activate:EIntent::Export,
            bActivate?FString():Name+TEXT(".pak"),Error);
        if (ContentArchive)
        {
            ContentPackageFeedback.Reset();
            ContentPackageFocusAction=TEXT("package/cancel");
            RebuildContentPackageRows();
            return;
        }
    }
#else
    if (Verb==TEXT("activate"))
        bOk=Core->ActivateInstalledDefinitionPackage(Id,Error);
#endif
    else if (Verb==TEXT("disable") && Current.bActivated && ContentDisableReview.Target==Id)
    {
        FOGNativeContentDisableReview Actual;
        if (!FOGNativeContentLibrary::ReviewDisable(*Store,*Host,Id,Core->GetCanonicalWorldTick(),Actual,Error))
        { ClearContentPackageReview(); ContentPackageFeedback=FOGNativeUiStyle::ActionFailure(TEXT("content"),Error).ToString(); RefreshContentPackages(); return; }
        if (!ContentDisableReview.Matches(Actual))
        {
            ContentDisableReview=MoveTemp(Actual);
            ContentPackageFeedback=TEXT("Content or its current or saved sources changed. Review the updated effects before confirming.");
            RefreshContentPackages(); return;
        }
        bOk=Core->DeactivateInstalledDefinitionPackage(Id,Error);
    }
    else if (Verb==TEXT("move") && !Current.bActivated)
    {
#if PLATFORM_ANDROID
        if (!PendingContentTransferPath.IsEmpty() || DeliveryTransferPending() ||
            !ContentDeliveryStage.IsEmpty() || (ContentDeliveryApplication && ContentDeliveryApplication->PreparingInstall()))
        { ContentPackageFeedback=TEXT("Finish the current delivery before moving content."); RebuildContentPackageRows(); return; }
        ContentStorage.Reset();
        ContentMove=FOGAndroidStorageMove::Start(*Core,Current,Error);
        if (ContentMove)
        {
            ContentPackageFeedback.Reset();
            ContentPackageFocusAction=TEXT("package/cancel");
            RebuildContentPackageRows();
            return;
        }
#else
        const bool bManaged=Current.StorageClass!=FName(TEXT("managed_external"));
        const FString Root=FPaths::Combine(bManaged?FPaths::ProjectPersistentDownloadDir():FPaths::ProjectSavedDir(),
            TEXT("OfflineGame"),TEXT("Packages"));
        FString NewUri;
        bOk=Core->MoveInstalledPackageStorage(Id,Root,FName(bManaged?TEXT("managed_external"):TEXT("local_hot")),NewUri,Error);
        if (!bOk && !NewUri.IsEmpty())
        {
            // A committed selection with deferred cleanup is not a rejected
            // move. Read the actual native selection before describing it.
            FString Verified,Failure;
            FOGContentPackageRecord Selected;
            const bool bConfirmed=Core->ResolveInstalledPackageFile(Id,Verified,Failure,&Selected) &&
                Verified.Equals(NewUri,ESearchCase::CaseSensitive) && Selected.Version==Current.Version &&
                Selected.ManifestJson.Equals(Current.ManifestJson,ESearchCase::CaseSensitive) &&
                Selected.ContentHash.Equals(Current.ContentHash,ESearchCase::CaseSensitive);
            ClearContentPackageReview();
            ContentPackageFeedback=bConfirmed?
                TEXT("The new storage location is verified. Old-file cleanup is incomplete. Keep both copies for now."):
                TEXT("The storage selection changed but couldn’t be confirmed. Keep both copies and recheck this content.");
            RefreshContentPackages(); return;
        }
#endif
    }
    else Error=TEXT("Content action is no longer available.");
    ClearContentPackageReview();
    ContentPackageFeedback=bOk?(Verb==TEXT("archive")?TEXT("Choose where to save this content in Android Files."):
        Verb==TEXT("disable")?TEXT("Content disabled. Your characters and saved history are retained."):
        Verb==TEXT("move")?TEXT("Content moved to the selected storage."):TEXT("Content enabled.")):
        FOGNativeUiStyle::ActionFailure(TEXT("content"),Error.IsEmpty()?TEXT("Native content operation refused."):Error).ToString();
    if (bOk) RefreshFromCanonical(); else RefreshContentPackages();
}
