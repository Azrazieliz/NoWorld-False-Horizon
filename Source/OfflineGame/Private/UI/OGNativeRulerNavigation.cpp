#include "UI/OGGate12NativeRulerWidget.h"
#include "UI/OGNativeAcquisitionPlanWidget.h"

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
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "UI/OGNativeUiStyle.h"

FString UOGGate12NativeRulerWidget::NavigationKey() const
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session) return TEXT("unbound");
    FString Key=Session->BoundRulerId.ToString()+TEXT("/")+LexToString(static_cast<int32>(Session->CurrentDestination));
    if (bInventoryOpen) Key+=TEXT("/inventory/")+LexToString(InventorySection)+TEXT("/")+InventorySelectedItemId.ToString();
    else if (bTurnFormationOpen) Key+=TEXT("/formation");
    else if (Session->CurrentDestination==EOGRulerPrimaryDestination::Characters&&Session->OwnedRoster.IsValidIndex(OpenIdentityIndex))
        Key+=TEXT("/identity/")+Session->OwnedRoster[OpenIdentityIndex].IdentityId.ToString()+
            TEXT("/manifestation/")+Session->OwnedRoster[OpenIdentityIndex].SelectedManifestationId.ToString()+
            TEXT("/section/")+LexToString(CharacterSection);
    else if (Session->CurrentDestination==EOGRulerPrimaryDestination::Records)
        Key+=TEXT("/records/")+LexToString(RecordsSection);
    return Key;
}

void UOGGate12NativeRulerWidget::SavePageScroll()
{
    if (PageScroll&&!CurrentPageKey.IsEmpty()&&!bRestorePageScroll)
        PageScrollOffsets.Add(CurrentPageKey,PageScroll->GetScrollOffset());
}

FReply UOGGate12NativeRulerWidget::NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Event)
{
    if (Event.GetKey()==EKeys::Escape||Event.GetKey()==EKeys::Android_Back||Event.GetKey()==EKeys::Gamepad_FaceButton_Right)
    { NavigateBack(); return FReply::Handled(); }
    return Super::NativeOnKeyDown(Geometry,Event);
}

void UOGGate12NativeRulerWidget::NavigateBack()
{
    if (AcquisitionPlanPanel && AcquisitionPlanPanel->IsInViewport()) { AcquisitionPlanPanel->Close(); return; }
    auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session) return;
    if (PendingGachaRequestId.IsValid()||bGachaRatesExpanded||bGachaHistoryExpanded||bGachaResultsExpanded)
    { InvokeAction(TEXT("gacha-overlay-close")); return; }
    if (bInventoryOpen)
    {
        if (PendingStorageRequestId.IsValid() || PendingObjectRequestId.IsValid() || PendingEquipmentRequestId.IsValid())
        { ClearInventoryReview(); BuildCurrentPage(); return; }
        if (bInventoryTargetPicker) { bInventoryTargetPicker=false; BuildCurrentPage(); return; }
        if (InventorySection!=0 && !ObjectActionCounterpartyId.IsValid())
        { InvokeAction(TEXT("inventory/section/0")); return; }
        InvokeAction(TEXT("inventory/close")); return;
    }
    if (Session->CurrentDestination==EOGRulerPrimaryDestination::Territory && !AtlasTrail.IsEmpty())
    { InvokeAction(TEXT("strategy/back-place")); return; }
    if (bTurnFormationOpen) { InvokeAction(TEXT("formation/close")); return; }
    if (PendingDevelopmentRequestId.IsValid())
    { SavePageScroll(); ClearDevelopmentReview(); BuildCurrentPage(); return; }
    if (Session->CurrentDestination==EOGRulerPrimaryDestination::Characters && ExpandedDevelopmentOption.IsValid())
    { ExpandedDevelopmentOption=FOGContentId(); BuildCurrentPage(); return; }
    if (Session->CurrentDestination==EOGRulerPrimaryDestination::Characters&&OpenIdentityIndex!=INDEX_NONE)
    { InvokeAction(TEXT("back")); return; }
    if (Session->CurrentDestination==EOGRulerPrimaryDestination::Records&&RecordsSection>=0)
    {
        if (RecordsSection==4 && RetainedContentTarget.IsValid() && PendingRetainedContentChoice!=INDEX_NONE)
        { InvokeAction(TEXT("package/back-retained")); return; }
        if (RecordsSection==4 && (ContentDisableReview.IsSet() || RetainedContentTarget.IsValid()))
        { InvokeAction(TEXT("package/cancel")); return; }
        if (OpenNativeSourceEvent.IsValid()) { InvokeAction(TEXT("record-view/close-source")); return; }
        if (!OpenNativeRecordKey.IsEmpty()) { InvokeAction(TEXT("record-view/details/")+OpenNativeRecordKey); return; }
        InvokeAction(TEXT("records/back")); return;
    }
    if (Session->CurrentDestination!=EOGRulerPrimaryDestination::Home) InvokeAction(TEXT("nav/0"));
}

void UOGGate12NativeRulerWidget::AddCompactAction(UWrapBox* Parent,const FString& Caption,const FString& Action,bool Selected)
{
    if (!Parent||!WidgetTree) return;
    auto* Button=WidgetTree->ConstructWidget<UOGGate12RulerActionButton>();
    Button->RulerWidget=this; Button->ActionId=Action;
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

void UOGGate12NativeRulerWidget::RefreshRosterFilterChoices()
{
    RosterRankOptions.Reset(); RosterClassOptions.Reset(); RosterFantasmOptions.Reset(); RosterRarityOptions.Reset();
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session) return;
    auto Add=[](TArray<FOGNativeUiLabel>& Options,FName Kind,const FOGContentId& Id)
    {
        if (!Id.IsValid()||Options.ContainsByPredicate([&](const auto& O){return O.ContentId==Id;})) return;
        FOGNativeUiLabel Label;
        if (UOGNativeUiContentDefinition::FindLabel(Kind,Id,Label)) Options.Add(MoveTemp(Label));
    };
    for (const auto& Identity:Session->OwnedRoster)
        for (const auto& Manifestation:Identity.Manifestations)
        {
            Add(RosterRankOptions,TEXT("rank"),Manifestation.RankId);
            Add(RosterFantasmOptions,TEXT("world_fantasm"),Manifestation.WorldFantasmGradeId);
            for (const auto& Class:Manifestation.ClassIds) Add(RosterClassOptions,TEXT("class"),Class);
            if (!Manifestation.CurrentRarity.IsNone()) RosterRarityOptions.AddUnique(Manifestation.CurrentRarity);
        }
    auto Sort=[](TArray<FOGNativeUiLabel>& Options)
    {
        Options.Sort([](const auto& A,const auto& B)
        { return A.DisplayOrder!=B.DisplayOrder?A.DisplayOrder<B.DisplayOrder:A.Label.CompareTo(B.Label)<0; });
    };
    Sort(RosterRankOptions); Sort(RosterClassOptions); Sort(RosterFantasmOptions);
    RosterRarityOptions.Sort([](FName A,FName B){return A.LexicalLess(B);});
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
    AddCompactAction(Tools,TEXT("Filters"),TEXT("roster/filters"),bRosterFiltersOpen);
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

bool UOGGate12NativeRulerWidget::MatchesRosterFilters(const FOGRosterIdentityViewModel& Identity) const
{
    if (bRosterFavoritesOnly&&!Identity.bFavorite) return false;
    if (bRosterProtectedOnly&&!Identity.bProtected) return false;
    return Identity.Manifestations.ContainsByPredicate([&](const auto& M)
    {
        return (!RosterRankFilter.IsValid()||M.RankId==RosterRankFilter)&&
            (!RosterClassFilter.IsValid()||M.ClassIds.Contains(RosterClassFilter))&&
            (!RosterFantasmFilter.IsValid()||M.WorldFantasmGradeId==RosterFantasmFilter)&&
            (RosterRarityFilter.IsNone()||M.CurrentRarity==RosterRarityFilter);
    });
}

bool UOGGate12NativeRulerWidget::HandleRosterControl(const FString& Action)
{
    if (!Action.StartsWith(TEXT("roster/"))) return false;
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
    LastUiError=Error;
    PageScrollOffsets.Add(NavigationKey(),0.f);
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

void UOGGate12NativeRulerWidget::CommitManifestationLabel(const FText&,ETextCommit::Type Method)
{
    if (Method==ETextCommit::OnEnter) HandleManifestationManagement(TEXT("manifestation/save-label"));
}

bool UOGGate12NativeRulerWidget::HandleManifestationManagement(const FString& Action)
{
    if (!Action.StartsWith(TEXT("manifestation/"))) return false;
    auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session||!ManagementIdentity.IsValid()||!ManagementManifestation.IsValid()) return true;
    const auto* Identity=Session->OwnedRoster.FindByPredicate([&](const auto& I){return I.IdentityId==ManagementIdentity;});
    const auto* Copy=Identity?Identity->Manifestations.FindByPredicate([&](const auto& M){return M.ManifestationId==ManagementManifestation;}):nullptr;
    if (!Copy||Identity->SelectedManifestationId!=ManagementManifestation) return true;
    SavePageScroll();
    FString Error;
    bool Applied=false;
    if (Action==TEXT("manifestation/save-label")&&ManifestationLabelEditor)
        Applied=Session->RenameOwnedManifestation(ManagementIdentity,ManagementManifestation,ManifestationLabelEditor->GetText().ToString(),Error);
    else
    {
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
