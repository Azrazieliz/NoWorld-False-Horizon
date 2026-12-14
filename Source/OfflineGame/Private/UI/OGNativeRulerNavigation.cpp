#include "UI/OGGate12NativeRulerWidget.h"
#include "UI/OGNativeAcquisitionPlanWidget.h"
#include "UI/OGNativeDomainConceptWidget.h"
#include "UI/OGNativeMilitaryWidget.h"
#include "UI/OGNativeLogisticsWidget.h"
#include "Narrative/OGNarrativeSessionSubsystem.h"

#include "Blueprint/WidgetTree.h"
#include "Components/ButtonSlot.h"
#include "Components/EditableTextBox.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WrapBox.h"
#include "Components/WrapBoxSlot.h"
#include "Engine/GameInstance.h"
#include "InputCoreTypes.h"
#include "GameFramework/PlayerController.h"
#include "World/OGStartingRegionPresentation.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGReactiveUiSubsystem.h"

void UOGGate12NativeRulerWidget::InvalidateRulerNavigation()
{
    // A replacement world can contain the very same ruler and character IDs.
    // Neither a queued tap nor an old scroll anchor belongs to the new world.
    bAcceptsRulerInput=false;
    PageScrollRecency.Reset();
    PageScrollOffsets.Reset();
    CurrentPageKey.Reset();
    PageSectionAnchor.Reset();
    bRestorePageScroll=false;
    OpenIdentityIndex=INDEX_NONE;
    OpenIdentityStableId={};
    InspectedManifestation={};
    ResetRosterView();
    ResetTechniqueReview();
    CharacterSkillIndex.Reset();
    CharacterSkillSearchField.Reset();
    CharacterSkillSearchDelay=0.f;
    CharacterSectionManifestation={};
    CharacterContestFirst={}; CharacterContestNext={}; CharacterContestBack.Reset();
    DisplayedLiveContest={}; DisplayedContestHistory.Reset();
    ComparedManifestation={};
    RecordsSection=-1;
    ResetVersionChoices();
    LastUiError.Reset();
    ResetTerritoryProjectOrders();
}

bool UOGGate12NativeRulerWidget::AcceptsActionFrom(const UWidget& Sender) const
{
    if (!bAcceptsRulerInput || bDispatchingRulerTap || !IsInViewport() || !WidgetTree ||
        !IsVisible() || !GetIsEnabled()) return false;
    const auto* Player=GetOwningPlayer();
    const auto* Hud=Player?Cast<AOGWorldPresentationHud>(Player->GetHUD()):nullptr;
    if ((Hud && Hud->HasPlayerHistory()) || HasAcquisitionOverlay()) return false;
    // Both the portrait Canvas and regular scroll surface live under the
    // same SafeZone. Rebuilt rows may still deliver a delayed pointer-up.
    for (const UWidget* Node=&Sender; Node; Node=Node->GetParent())
    {
        if (!Node->GetIsEnabled() || !Node->IsVisible() ||
            Node->GetVisibility()==ESlateVisibility::HitTestInvisible) return false;
        if (Node==WidgetTree->RootWidget) return true;
    }
    return false;
}

FString UOGGate12NativeRulerWidget::NavigationKey() const
{
    const auto* GI=GetGameInstance();
    const auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session || !Session->IsBoundToStoredRuler()) return TEXT("unbound");
    const auto Destination=Session->CurrentDestination;
    FString Key=Session->BoundRulerId.ToString()+TEXT("/")+LexToString(static_cast<int32>(Destination));
    if (bInventoryOpen)
    {
        Key+=TEXT("/inventory/")+LexToString(InventorySection)+TEXT("/")+InventorySelectedItemId.ToString()
            +TEXT("/")+InventoryContextManifestationId.ToString()+TEXT("/")+ObjectActionCounterpartyId.ToString();
        if (bInventoryTargetPicker) Key+=TEXT("/targets");
        else if (PendingEquipmentRequestId.IsValid()) Key+=TEXT("/equipment-review");
        else if (PendingObjectRequestId.IsValid()) Key+=TEXT("/object-review");
        else if (PendingStorageRequestId.IsValid()) Key+=TEXT("/storage-review");
        else if (PendingWorkRequestId.IsValid()) Key+=TEXT("/production-review");
        else if (InventorySection==0 && !InventorySelectedItemId.IsValid()) Key+=TEXT("/page/")+LexToString(InventoryPage);
    }
    else if (Destination==EOGRulerPrimaryDestination::Characters)
    {
        if (bTurnFormationOpen) Key+=bEditingRulerCommandLoadout?TEXT("/formation/commands"):TEXT("/formation");
        else if (Session->OwnedRoster.IsValidIndex(OpenIdentityIndex))
        {
            const auto& Identity=Session->OwnedRoster[OpenIdentityIndex];
            Key+=TEXT("/identity/")+Identity.IdentityId.ToString()+TEXT("/manifestation/")+
                ViewedManifestation(Identity).ToString()+TEXT("/section/")+LexToString(CharacterSection);
            if (CharacterSection==1)
            {
                if (TechniqueSheet) Key+=TechniquePageKey();
                else Key+=TEXT("/learned/")+LexToString(CharacterSkillPage)+TEXT("/")+CharacterSkillState.ToString();
            }
            if (CharacterSection==3 && DirectedDevelopment) Key+=DirectedDevelopmentPageKey();
            if (CharacterSection==7 && CharacterContestFirst.IsValid())
                Key+=TEXT("/contests/")+CharacterContestFirst.ToString();
            if (CharacterSection==6 && CharacterHistoryBefore.EventId.IsValid())
                Key+=TEXT("/history/")+CharacterHistoryBefore.EventId.ToString();
            if (CharacterSection==5 && ComparedManifestation.IsValid())
                Key+=TEXT("/compare/")+ComparedManifestation.ToString()+TEXT("/")+LexToString(ComparisonPage);
            if (CharacterSection==4)
            {
                Key+=TEXT("/forms/")+LexToString(VersionPage);
                if (PendingVersion.IsValid()) Key+=TEXT("/review");
                if (bVersionRefreshPending) Key+=TEXT("/saved");
            }
        }
        else Key+=TEXT("/roster/")+LexToString(RosterQueryRevision)+TEXT("/")+LexToString(RosterPage);
    }
    else if (Destination==EOGRulerPrimaryDestination::Records)
    {
        const auto* Narrative=GI->GetSubsystem<UOGNarrativeSessionSubsystem>();
        if (bNarrativeJournalOpen || (Narrative && Narrative->HasOpenSubject()))
        {
            Key+=TEXT("/journal");
            if (bNarrativeCodexOpen) Key+=TEXT("/codex");
            else if (OpenNarrativeQuestId.IsValid()) Key+=TEXT("/quest/")+OpenNarrativeQuestId.ToString();
            else if (OpenNarrativeDialogueId.IsValid()) Key+=TEXT("/dialogue/")+OpenNarrativeDialogueId.ToString();
            if (PendingNarrativeRequestId.IsValid()) Key+=TEXT("/review");
        }
        else Key+=TEXT("/records/")+LexToString(RecordsSection);
    }
    else if (Destination==EOGRulerPrimaryDestination::Territory)
    {
        Key+=TEXT("/holding/")+SelectedTerritoryId.ToString()+TEXT("/")+LexToString(TerritorySection);
        if (bAtlasTrail) Key+=TEXT("/trail");
        else Key+=TEXT("/atlas/")+AtlasReality.ToString()+TEXT("/")+AtlasSite.ToString();
    }
    return Key;
}

void UOGGate12NativeRulerWidget::SavePageScroll()
{
    if (!PageScroll || CurrentPageKey.IsEmpty() || bRestorePageScroll) return;
    // A presentation cache, not a limit on the roster, journal or inventory.
    // Long sessions must not retain a key for every item ever inspected.
    constexpr int32 SavedPositions=128;
    PageScrollRecency.RemoveSingle(CurrentPageKey);
    if (PageScrollRecency.Num()>=SavedPositions)
    {
        PageScrollOffsets.Remove(PageScrollRecency[0]);
        PageScrollRecency.RemoveAt(0);
    }
    PageScrollRecency.Add(CurrentPageKey);
    PageScrollOffsets.Add(CurrentPageKey,FMath::Max(0.f,PageScroll->GetScrollOffset()));
}

FReply UOGGate12NativeRulerWidget::NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Event)
{
    if (Event.GetKey()==EKeys::Escape || Event.GetKey()==EKeys::Android_Back || Event.GetKey()==EKeys::Gamepad_FaceButton_Right)
    {
        if (!Event.IsRepeat()) HandleBack();
        return FReply::Handled();
    }
    return Super::NativeOnKeyDown(Geometry,Event);
}

void UOGGate12NativeRulerWidget::HandleBack()
{
    if (!bAcceptsRulerInput || bDispatchingRulerTap || !IsInViewport() || !IsVisible()) return;
    if (auto* Player=GetOwningPlayer())
        if (auto* Hud=Cast<AOGWorldPresentationHud>(Player->GetHUD()); Hud && Hud->BackFromPlayerHistory()) return;
    NavigateBack();
}

bool UOGGate12NativeRulerWidget::HasAcquisitionOverlay() const
{
    return AcquisitionPlanPanel && AcquisitionPlanPanel->IsInViewport() && AcquisitionPlanPanel->IsVisible();
}

void UOGGate12NativeRulerWidget::NavigateBack()
{
    if (HasAcquisitionOverlay()) { AcquisitionPlanPanel->NavigateBack(); return; }
    auto* GI=GetGameInstance();
    auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session || !Session->IsBoundToStoredRuler()) return;
    const auto Destination=Session->CurrentDestination;
    // A dismissal always follows the button's existing cancellation path. No
    // Back gesture is an authorization to confirm, submit or retry anything.
    if (bInventoryOpen)
    {
        if (bInventoryCommandInFlight) return;
        if (PendingStorageRequestId.IsValid() || PendingObjectRequestId.IsValid() ||
            PendingEquipmentRequestId.IsValid() || PendingWorkRequestId.IsValid())
        { InvokeAction(TEXT("inventory/cancel")); return; }
        if (bInventoryTargetPicker) { InvokeAction(TEXT("inventory/targets")); return; }
        if (InventorySection==0 && InventorySelectedItemId.IsValid())
        { InvokeAction(TEXT("inventory/items")); return; }
        if (InventorySection==1 && InventorySourceIdentity.IsValid())
        { InvokeAction(TEXT("inventory/close")); return; }
        if (InventorySection!=0 && !ObjectActionCounterpartyId.IsValid())
        { InvokeAction(TEXT("inventory/section/0")); return; }
        InvokeAction(TEXT("inventory/close")); return;
    }
    if (Destination==EOGRulerPrimaryDestination::Gacha)
    {
        if (bGachaCommandInFlight) return;
        if (PendingGachaRequestId.IsValid() || bGachaRatesExpanded || bGachaHistoryExpanded || bGachaResultsExpanded)
        { InvokeAction(TEXT("gacha-overlay-close")); return; }
    }
    if (Destination==EOGRulerPrimaryDestination::Territory)
    {
        if (bTerritoryCommandBusy || bProjectOrderInFlight || bGatheringBusy || bDiplomacyBusy) return;
        if (PendingTerritoryRequest.IsValid() || !PendingTerritoryAction.IsNone())
        { InvokeAction(TEXT("strategy/cancel")); return; }
        if (TerritorySection==1)
        {
            if (NativeDomainConceptPanel && NativeDomainConceptPanel->GetParent() &&
                NativeDomainConceptPanel->TryDismissReview()) return;
            if (SelectedDomainConstruction.IsValid()) { InvokeAction(TEXT("strategy/cancel")); return; }
        }
        if (TerritorySection==2 && bProjectOrdersOpen && PendingProjectReviewId.IsValid())
        { InvokeAction(TEXT("project-orders/cancel")); return; }
        if (TerritorySection==3 && bGatheringOpen && GatheringRequest.IsValid())
        { InvokeAction(TEXT("gathering/cancel")); return; }
        if (TerritorySection==4 && NativeMilitaryPanel && NativeMilitaryPanel->GetParent() &&
            NativeMilitaryPanel->TryDismissReview()) return;
        if (TerritorySection==5 && NativeLogisticsPanel && NativeLogisticsPanel->GetParent() &&
            NativeLogisticsPanel->TryDismissReview()) return;
        if ((TerritorySection==6 || TerritoryChoices.IsEmpty()) && bDiplomacyOpen)
        {
            if (DiplomacyRequest.IsValid()) { InvokeAction(TEXT("diplomacy/cancel")); return; }
            if (TerritoryChoices.IsEmpty()) { InvokeAction(TEXT("diplomacy/toggle")); return; }
        }
        if (TerritorySection!=0) { InvokeAction(TEXT("strategy/section/0")); return; }
        if (ReturnToSourceRecord(*Session)) return;
        if (bAtlasTrail) { InvokeAction(TEXT("strategy/atlas")); return; }
        if (!AtlasTrail.IsEmpty()) { InvokeAction(TEXT("strategy/back-place")); return; }
        if (AtlasSite.IsValid()) { InvokeAction(TEXT("strategy/sites")); return; }
        if (AtlasReality.IsValid()) { InvokeAction(TEXT("strategy/all-realities")); return; }
    }
    if (Destination==EOGRulerPrimaryDestination::Characters)
    {
        if (bDevelopmentCommandInFlight || bChangingVersion || bApplyingTechniques) return;
        if (TechniqueSheet.IsValid()) { InvokeAction(TEXT("techniques/back")); return; }
        if (PendingVersion.IsValid()) { InvokeAction(TEXT("version/cancel")); return; }
        if (bTurnFormationOpen)
        { InvokeAction(bEditingRulerCommandLoadout?TEXT("formation/commands/close"):TEXT("formation/close")); return; }
        if (CharacterSection==3 && DirectedDevelopment) { InvokeAction(TEXT("development/earned/back")); return; }
        if (PendingDevelopmentRequestId.IsValid()) { InvokeAction(TEXT("development/cancel")); return; }
        if (ExpandedDevelopmentOption.IsValid()) { ExpandedDevelopmentOption={}; BuildCurrentPage(); return; }
        if (CharacterSection==7 && !CharacterContestBack.IsEmpty())
        { InvokeAction(TEXT("character/contests-newer")); return; }
        if (CharacterSection==6 && !CharacterHistoryBack.IsEmpty())
        { InvokeAction(TEXT("character/history-previous")); return; }
        if (CharacterSection==1 && CharacterSkillRows && CharacterSkillIndex)
        {
            if (CharacterSkillSearchDelay>0.f) return;
            if (CharacterSkillPage>0) { InvokeAction(TEXT("character/skills-previous")); return; }
            if (!CharacterSkillQuery.IsEmpty() || !CharacterSkillState.IsNone())
            { InvokeAction(TEXT("character/skills-clear")); return; }
        }
        if (ComparedManifestation.IsValid() && CharacterSection==5)
        { InvokeAction(TEXT("character/compare-clear")); return; }
        if (OpenIdentityIndex!=INDEX_NONE) { InvokeAction(TEXT("back")); return; }
        if (RosterGrid && bRosterFiltersOpen) { InvokeAction(TEXT("roster/filters")); return; }
        if (RosterGrid && !RosterSearchQuery.IsEmpty()) { InvokeAction(TEXT("roster/clear-search")); return; }
    }
    if (Destination==EOGRulerPrimaryDestination::Records)
    {
        if (bContentPackageCommandInFlight || bNativeRecordCommandBusy) return;
        const auto* Narrative=GI->GetSubsystem<UOGNarrativeSessionSubsystem>();
        const bool bJournal=bNarrativeJournalOpen || (Narrative && Narrative->HasOpenSubject());
        if (bJournal && PendingNarrativeRequestId.IsValid()) { InvokeAction(TEXT("narrative/cancel")); return; }
        if ((bJournal?bNarrativeCodexOpen:RecordsSection==2) && ExpandedCodexEntry.IsValid() &&
            VisibleCodexEntries.Contains(ExpandedCodexEntry) && NarrativeCodexRows.IsValid())
        { InvokeAction(TEXT("codex/detail/")+ExpandedCodexEntry.ToString()); return; }
        if (bJournal)
        {
            if (!Narrative) { ResetNarrativePage(); BuildCurrentPage(); return; }
            if (bNarrativeCodexOpen || OpenNarrativeQuestId.IsValid() || OpenNarrativeDialogueId.IsValid())
            { InvokeAction(TEXT("narrative/list")); return; }
            InvokeAction(TEXT("narrative/close")); return;
        }
        if (RecordsSection==4)
        {
            if (ContentMove || ContentArchive) { InvokeAction(TEXT("package/cancel")); return; }
            if (bExternalContentReview) { InvokeAction(TEXT("package/back-external")); return; }
            if (RetainedContentTarget.IsValid() && PendingRetainedContentChoice!=INDEX_NONE)
            { InvokeAction(TEXT("package/back-retained")); return; }
            if (ContentDisableReview.IsSet() || RetainedContentTarget.IsValid())
            { InvokeAction(TEXT("package/cancel")); return; }
            if (!ContentDeliveryStage.IsEmpty()) { InvokeAction(TEXT("package/delivery/back")); return; }
            if (ExpandedContentPackage.IsValid() && VisibleContentPackages.Contains(ExpandedContentPackage))
            { InvokeAction(TEXT("package/details/")+ExpandedContentPackage.ToString()); return; }
        }
        if (RecordsSection>=0)
        {
            if (OpenNativeSourceEvent.IsValid()) { InvokeAction(TEXT("record-view/close-source")); return; }
            if (!OpenNativeRecordKey.IsEmpty() && NativeRecordRows.IsValid() &&
                NativeRecordEntries.ContainsByPredicate([&](const auto& Row){return Row.Key==OpenNativeRecordKey;}))
            { InvokeAction(TEXT("record-view/details/")+OpenNativeRecordKey); return; }
            InvokeAction(TEXT("records/back")); return;
        }
    }
    if (Destination!=EOGRulerPrimaryDestination::Home) InvokeAction(TEXT("nav/0"));
}

void UOGGate12NativeRulerWidget::AddCompactAction(UWrapBox* Parent,const FString& Caption,const FString& Action,bool Selected)
{
    if (!Parent||!WidgetTree) return;
    auto* Button=WidgetTree->ConstructWidget<UOGGate12RulerActionButton>();
    Button->RulerWidget=this; Button->ActionId=Action;
    Button->SetTouchMethod(EButtonTouchMethod::PreciseTap);
    Button->OnClicked.AddDynamic(Button,&UOGGate12RulerActionButton::InvokeAction);
    FOGNativeUiStyle::SkinButton(*Button);
    auto* Text=WidgetTree->ConstructWidget<UTextBlock>();
    Text->SetText(FText::FromString(Caption));
    FOGNativeUiStyle::StyleText(*Text,EOGNativeTextRole::Caption,true);
    Text->SetJustification(ETextJustify::Center);
    if (auto* Slot=Cast<UButtonSlot>(Button->AddChild(Text))) Slot->SetPadding(FMargin(12.f,10.f));
    auto* Bounds=WidgetTree->ConstructWidget<USizeBox>();
    Bounds->SetMinDesiredHeight(48.f);
    Bounds->AddChild(FOGNativeUiStyle::Surface(*WidgetTree,Button,EOGNativeSurface::Action,Selected));
    Parent->AddChildToWrapBox(Bounds)->SetPadding(FMargin(3.f));
}

void UOGGate12NativeRulerWidget::BuildRosterControls()
{
    RefreshRosterFilterChoices();
    FOGPlayerProfileSettings Profile; FString Error;
    if (FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(),Profile,Error))
        RosterColumns=Profile.RosterDensity==TEXT("comfortable")?2:3;
    auto* Tools=WidgetTree->ConstructWidget<UWrapBox>();
    Tools->SetExplicitWrapSize(false);
    Content->AddChildToVerticalBox(Tools)->SetPadding(FMargin(0.f,8.f,0.f,4.f));
    static const TCHAR* Sorts[]={TEXT("Name"),TEXT("Rank"),TEXT("Class"),TEXT("Rarity"),TEXT("World Fantasm"),TEXT("Level"),TEXT("Manifestations")};
    AddCompactAction(Tools,FString(TEXT("Sort: "))+Sorts[FMath::Clamp(RosterSortMode,0,6)],TEXT("roster/sort"));
    AddCompactAction(Tools,bRosterDescending?TEXT("Descending"):TEXT("Ascending"),TEXT("roster/direction"));
    AddCompactAction(Tools,FString::Printf(TEXT("%d columns"),RosterColumns),TEXT("roster/density"));
    const int32 Count=int32(RosterRankFilter.IsValid())+int32(RosterClassFilter.IsValid())+
        int32(RosterFantasmFilter.IsValid())+int32(!RosterRarityFilter.IsNone())+
        int32(bRosterFavoritesOnly)+int32(bRosterProtectedOnly);
    AddCompactAction(Tools,Count?FString::Printf(TEXT("Filters · %d"),Count):FString(TEXT("Filters")),
        TEXT("roster/filters"),bRosterFiltersOpen || Count>0);
    if (Count && !bRosterFiltersOpen) AddCompactAction(Tools,TEXT("Clear filters"),TEXT("roster/clear"));
    if (!bRosterFiltersOpen) return;
    auto* Filters=WidgetTree->ConstructWidget<UWrapBox>();
    Filters->SetExplicitWrapSize(false);
    Content->AddChildToVerticalBox(Filters)->SetPadding(FMargin(0.f,0.f,0.f,8.f));
    auto Caption=[](const TCHAR* Prefix,const TArray<FOGNativeUiLabel>& Options,const FOGContentId& Selected)
    {
        const auto* Value=Options.FindByPredicate([&](const auto& O){return O.ContentId==Selected;});
        return FString(Prefix)+(Value?Value->Label.ToString():TEXT("All"));
    };
    if (!RosterRankOptions.IsEmpty()) AddCompactAction(Filters,Caption(TEXT("Rank: "),RosterRankOptions,RosterRankFilter),TEXT("roster/rank"));
    if (!RosterClassOptions.IsEmpty()) AddCompactAction(Filters,Caption(TEXT("Class: "),RosterClassOptions,RosterClassFilter),TEXT("roster/class"));
    if (!RosterFantasmOptions.IsEmpty()) AddCompactAction(Filters,Caption(TEXT("Fantasm: "),RosterFantasmOptions,RosterFantasmFilter),TEXT("roster/fantasm"));
    if (!RosterRarityOptions.IsEmpty()) AddCompactAction(Filters,TEXT("Rarity: ")+(RosterRarityFilter.IsNone()?FString(TEXT("All")):RosterRarityFilter.ToString()),TEXT("roster/rarity"));
    AddCompactAction(Filters,TEXT("Favorites"),TEXT("roster/favorites"),bRosterFavoritesOnly);
    AddCompactAction(Filters,TEXT("Protected"),TEXT("roster/protected"),bRosterProtectedOnly);
    AddCompactAction(Filters,TEXT("Clear filters"),TEXT("roster/clear"));
}

bool UOGGate12NativeRulerWidget::HandleRosterControl(const FString& Action)
{
    if (!Action.StartsWith(TEXT("roster/"))) return false;
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!RosterGrid || !Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=RosterViewRuler ||
        Session->CurrentDestination!=EOGRulerPrimaryDestination::Characters || OpenIdentityIndex!=INDEX_NONE ||
        bInventoryOpen || bTurnFormationOpen) return true;
    if (Action.StartsWith(TEXT("roster/page/")))
    {
        if (RosterSearchDelay>0.f || RosterPageCount<=1) return true;
        int32 Next=RosterPage;
        if (Action==TEXT("roster/page/first")) Next=0;
        else if (Action==TEXT("roster/page/last")) Next=RosterPageCount-1;
        else if (Action==TEXT("roster/page/next")) ++Next;
        else if (Action==TEXT("roster/page/previous")) --Next;
        if (Next<0 || Next==RosterPage || Next>=RosterPageCount) return true;
        RosterPage=Next;
        RebuildRosterGrid();
        CurrentPageKey=NavigationKey();
        PageScrollOffsets.Remove(CurrentPageKey);
        PageScrollRecency.RemoveSingle(CurrentPageKey);
        PageSectionAnchor=RosterResultCount.Get();
        bRestorePageScroll=true;
        if (auto* Player=GetOwningPlayer()) SetUserFocus(Player);
        if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
        return true;
    }
    SavePageScroll();
    FString Error;
    auto Cycle=[](const TArray<FOGNativeUiLabel>& Values,FOGContentId& Selected)
    {
        const int32 Index=Values.IndexOfByPredicate([&](const auto& V){return V.ContentId==Selected;});
        Selected=Values.IsValidIndex(Index+1)?Values[Index+1].ContentId:FOGContentId();
    };
    if (Action==TEXT("roster/sort")) RosterSortMode=(RosterSortMode+1)%7;
    else if (Action==TEXT("roster/direction")) bRosterDescending=!bRosterDescending;
    else if (Action==TEXT("roster/filters")) bRosterFiltersOpen=!bRosterFiltersOpen;
    else if (Action==TEXT("roster/favorites")) bRosterFavoritesOnly=!bRosterFavoritesOnly;
    else if (Action==TEXT("roster/protected")) bRosterProtectedOnly=!bRosterProtectedOnly;
    else if (Action==TEXT("roster/rank")) Cycle(RosterRankOptions,RosterRankFilter);
    else if (Action==TEXT("roster/class")) Cycle(RosterClassOptions,RosterClassFilter);
    else if (Action==TEXT("roster/fantasm")) Cycle(RosterFantasmOptions,RosterFantasmFilter);
    else if (Action==TEXT("roster/rarity"))
    {
        const int32 Next=RosterRarityOptions.IndexOfByKey(RosterRarityFilter)+1;
        RosterRarityFilter=RosterRarityOptions.IsValidIndex(Next)?RosterRarityOptions[Next]:NAME_None;
    }
    else if (Action==TEXT("roster/clear-search")) RosterSearchQuery.Reset();
    else if (Action==TEXT("roster/clear"))
    {
        RosterRankFilter=FOGContentId(); RosterClassFilter=FOGContentId(); RosterFantasmFilter=FOGContentId();
        RosterRarityFilter=NAME_None; bRosterFavoritesOnly=false; bRosterProtectedOnly=false;
    }
    else if (Action==TEXT("roster/density"))
    {
        FOGPlayerProfileSettings Profile;
        if (FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(),Profile,Error))
        {
            Profile.RosterDensity=RosterColumns==3?FName(TEXT("comfortable")):FName(TEXT("dense"));
            FOGPlayerProfileSettingsService::Save(FOGPlayerProfileSettingsService::DefaultProfilePath(),Profile,Error);
        }
    }
    else return true;
    if (Action!=TEXT("roster/filters") && Action!=TEXT("roster/density"))
    {
        RosterPage=0;
        ++RosterQueryRevision;
    }
    LastUiError=Error;
    PlayerActionContext=TEXT("roster");
    PageScrollOffsets.Remove(NavigationKey());
    PageScrollRecency.RemoveSingle(NavigationKey());
    bRestorePageScroll=true;
    BuildCurrentPage();
    return true;
}

void UOGGate12NativeRulerWidget::BuildManifestationManagement(const FOGRosterIdentityViewModel& Identity,
    const FOGRosterManifestationViewModel& Selected,UVerticalBox* Parent)
{
    if (!Parent) return;
    ManagementIdentity=Identity.IdentityId;
    ManagementManifestation=Selected.ManifestationId;
    auto* Tools=WidgetTree->ConstructWidget<UWrapBox>();
    Tools->SetExplicitWrapSize(false);
    Parent->AddChildToVerticalBox(Tools)->SetPadding(FMargin(0.f,8.f));
    AddCompactAction(Tools,Selected.bFavorite?TEXT("Favorited"):TEXT("Favorite"),TEXT("manifestation/favorite"),Selected.bFavorite);
    AddCompactAction(Tools,Selected.bProtected?TEXT("Protected"):TEXT("Protect"),TEXT("manifestation/protected"),Selected.bProtected);
    AddCompactAction(Tools,Selected.bLocked?TEXT("Unlock"):TEXT("Lock"),TEXT("manifestation/locked"),Selected.bLocked);
    ManifestationLabelEditor=WidgetTree->ConstructWidget<UEditableTextBox>();
    ManifestationLabelEditor->SetHintText(NSLOCTEXT("NoWorld","BuildName","Build name"));
    ManifestationLabelEditor->SetText(FText::FromString(Selected.BuildLabel));
    FOGNativeUiStyle::StyleSearch(*ManifestationLabelEditor);
    ManifestationLabelEditor->OnTextCommitted.AddDynamic(this,&ThisClass::CommitManifestationLabel);
    Parent->AddChildToVerticalBox(ManifestationLabelEditor)->SetPadding(FMargin(3.f,4.f));
    auto* Save=WidgetTree->ConstructWidget<UWrapBox>();
    Parent->AddChildToVerticalBox(Save);
    AddCompactAction(Save,TEXT("Save build name"),TEXT("manifestation/save-label"));
}

void UOGGate12NativeRulerWidget::CommitManifestationLabel(const FText& Text,ETextCommit::Type Method)
{
    if (Method==ETextCommit::OnEnter && ManifestationLabelEditor && ManifestationLabelEditor->GetText().EqualTo(Text) &&
        AcceptsActionFrom(*ManifestationLabelEditor)) HandleManifestationManagement(TEXT("manifestation/save-label"));
}

bool UOGGate12NativeRulerWidget::HandleManifestationManagement(const FString& Action)
{
    if (!Action.StartsWith(TEXT("manifestation/"))) return false;
    auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session || !Session->IsBoundToStoredRuler() || Session->CurrentDestination!=EOGRulerPrimaryDestination::Characters ||
        !ManagementIdentity.IsValid() || !ManagementManifestation.IsValid() || OpenIdentityStableId!=ManagementIdentity ||
        DisplayedDetailManifestation!=ManagementManifestation) return true;
    const auto* Identity=Session->OwnedRoster.FindByPredicate([&](const auto& I){return I.IdentityId==ManagementIdentity;});
    const auto* Copy=Identity?Identity->Manifestations.FindByPredicate([&](const auto& M){return M.ManifestationId==ManagementManifestation;}):nullptr;
    if (!Copy || ViewedManifestation(*Identity)!=ManagementManifestation || Copy->ActiveVersionId!=DisplayedDetailVersion) return true;
    SavePageScroll();
    FString Error;
    bool Applied=false;
    if (Action==TEXT("manifestation/save-label")&&ManifestationLabelEditor)
        Applied=Session->RenameOwnedManifestation(ManagementIdentity,ManagementManifestation,ManifestationLabelEditor->GetText().ToString(),Error);
    else
    {
        if (Action!=TEXT("manifestation/favorite") && Action!=TEXT("manifestation/protected") &&
            Action!=TEXT("manifestation/locked")) return true;
        const FName Flag(*Action.Mid(14));
        const bool Current=Flag==TEXT("favorite")?Copy->bFavorite:Flag==TEXT("protected")?Copy->bProtected:Copy->bLocked;
        Applied=Session->SetOwnedManifestationFlag(ManagementIdentity,ManagementManifestation,Flag,!Current,Error);
    }
    if (Applied&&!Error.IsEmpty())
    {
        UE_LOG(LogTemp,Warning,TEXT("Manifestation metadata committed; projection refresh pending: %s"),*Error);
        LastUiError.Reset();
    }
    else LastUiError=Error;
    BuildCurrentPage();
    return true;
}
