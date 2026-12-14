#include "UI/OGGate12NativeRulerWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGGate12GothicChromeWidget.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGNativeUiContent.h"
#include "Components/EditableTextBox.h"
#include "Components/WrapBox.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "World/OGItemDurabilityState.h"
#include "World/OGPhysicalItemStack.h"
#include "Objects/OGObjectActionDefinition.h"
#include "Objects/OGObjectOfferDefinition.h"
#include "Content/OGDefinitionLibrary.h"

namespace
{
const FLinearColor InventorySilver(.77f, .73f, .83f, 1.f);
const FLinearColor InventoryText(.90f, .90f, .89f, 1.f);
const FLinearColor InventoryMuted(.55f, .58f, .61f, 1.f);
const FLinearColor InventoryWarning(.88f, .57f, .43f, 1.f);
const FLinearColor InventorySuccess(.60f, .79f, .65f, 1.f);
FString InventoryLabel(FName Kind,const FOGContentId& Id,const TCHAR* Fallback)
{
    return UOGNativeUiContentDefinition::LabelOr(Kind,Id,FText::FromString(Fallback)).ToString();
}
FString InventoryProblem(const FString& Detail,const TCHAR* Guidance)
{
    if (!Detail.IsEmpty()) UE_LOG(LogTemp,Warning,TEXT("Inventory: %s"),*Detail);
    return FString(Guidance);
}
constexpr int32 InventoryItemsPerPage=20;
FString InventoryCopyLabel(const UOGGate12RulerSessionSubsystem* Session, const FOGEntityId& Id)
{
    if (!Session) return TEXT("Owned character");
    if (Id == Session->BoundRulerId) return TEXT("This Ruler");
    for (const auto& Identity : Session->OwnedRoster)
        for (int32 I = 0; I < Identity.Manifestations.Num(); ++I)
        {
            const auto& Copy = Identity.Manifestations[I];
            if (Copy.ManifestationId != Id) continue;
            const FString Name = Identity.DisplayNameKey.IsEmpty() ? TEXT("Owned character") : Identity.DisplayNameKey;
            const FString CopyName = Copy.BuildLabel.IsEmpty() ? FString::Printf(TEXT("Owned copy %d"), I + 1) :
                Copy.BuildLabel + FString::Printf(TEXT(" / owned copy %d"), I + 1);
            return Name + TEXT(" / ") + CopyName;
        }
    return TEXT("Owned character");
}
FString InventoryItemLabel(const FOGOwnedInventorySnapshot& Snapshot, const FOGOwnedInventoryItem& Row)
{
    int32 Count = 0, Ordinal = 0;
    for (const auto& Item : Snapshot.Items)
        if (Item.Item.DefinitionId == Row.Item.DefinitionId)
        {
            ++Count;
            if (Item.Item.ItemId == Row.Item.ItemId) Ordinal = Count;
        }
    return Row.DisplayName + (Count > 1 ? FString::Printf(TEXT(" / owned item %d"), Ordinal) : FString());
}
}

void UOGGate12NativeRulerWidget::ClearInventoryReview()
{
    PendingStorageReview=FOGInventoryStorageMove();
    PendingStorageRequestId=FOGEntityId();
    PendingObjectReview=FOGObjectActionPreview();
    PendingObjectRequestId=FOGEntityId();
    PendingWorkReview={}; PendingWorkRequestId={}; bPendingWorkCollect=false;
    PendingEquipmentReview = FOGOwnedEquipmentPreview();
    PendingEquipmentRequestId = FOGEntityId();
}

void UOGGate12NativeRulerWidget::ResetInventoryUi()
{
    bInventoryOpen = false;
    ClearObjectActionCounterparty();
    bInventoryTargetPicker = false;
    InventorySection=InventoryFilter=InventoryPage=InventoryActionFilter=0;
    InventorySearch.Reset(); InventoryItemRows.Reset(); WorkBefore={}; WorkNext={}; WorkBack.Reset();
    InventorySelectedItemId = FOGEntityId();
    InventoryContextRulerId = FOGEntityId();
    InventorySourceIdentity={};
    InventorySourceManifestation={};
    InventoryContextIdentityId = FOGContentId();
    InventoryContextManifestationId = FOGEntityId();
    ClearInventoryReview();
    InventoryFeedback.Reset();
    InventoryRefreshWarning.Reset();
    bInventoryFeedbackError = false;
}

bool UOGGate12NativeRulerWidget::SynchronizeInventoryContext(
    const UOGGate12RulerSessionSubsystem* Session)
{
    if (!bInventoryOpen) return false;
    if (!Session || !Session->IsBoundToStoredRuler() ||
        Session->CurrentDestination != EOGRulerPrimaryDestination::Home)
    {
        ResetInventoryUi();
        return true;
    }
    if (InventoryContextRulerId == Session->BoundRulerId &&
        InventoryContextIdentityId == Session->SelectedIdentityId &&
        InventoryContextManifestationId == Session->SelectedManifestationId) return false;
    if (InventoryContextRulerId!=Session->BoundRulerId)
    {
        ClearObjectActionCounterparty();
        InventorySourceIdentity={};
        InventorySourceManifestation={};
    }
    InventoryContextRulerId = Session->BoundRulerId;
    InventoryContextIdentityId = Session->SelectedIdentityId;
    InventoryContextManifestationId = Session->SelectedManifestationId;
    InventoryPage=0; WorkBefore={}; WorkNext={}; WorkBack.Reset();
    InventorySelectedItemId = FOGEntityId();
    ClearInventoryReview();
    InventoryFeedback.Reset();
    InventoryRefreshWarning.Reset();
    bInventoryFeedbackError = false;
    return true;
}

void UOGGate12NativeRulerWidget::BuildEquipmentReview(
    UVerticalBox* Parent, const FOGOwnedEquipmentPreview& Review)
{
    AddMessage(Parent, Review.bUnequip ? TEXT("REVIEW UNEQUIP") : TEXT("REVIEW EQUIP"), 24, InventorySilver);
    auto* GI = GetGameInstance();
    auto* Session = GI ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    AddMessage(Parent, InventoryCopyLabel(Session, Review.Target.ManifestationId), 17, InventoryText);
    FString ItemLabel = Review.ItemName;
    FOGOwnedInventorySnapshot Snapshot;
    FString ReadError;
    if (Session && Session->ReadOwnedInventory(Snapshot, ReadError))
        if (const auto* Row = Snapshot.Items.FindByPredicate([&](const auto& I) { return I.Item.ItemId == Review.Item.ItemId; }))
            ItemLabel = InventoryItemLabel(Snapshot, *Row);
    AddMessage(Parent, Review.SlotName + TEXT(" / ") + ItemLabel, 20, InventoryText);
    if (Review.bUnequip)
        AddMessage(Parent, TEXT("Remove this binding. The owned item stays in inventory."), 17, InventoryText);
    else if (Review.bHasPreviousItem)
        AddMessage(Parent, TEXT("Replaces ") + Review.PreviousItemName +
            TEXT(". The previous item stays owned and becomes unequipped."), 17, InventoryWarning);
    else AddMessage(Parent, TEXT("Equip this item in the empty slot."), 17, InventoryText);

    if (Review.StorageContainerId.IsValid())
        AddMessage(Parent,TEXT("Withdraws this item from ")+Review.StorageContainerName+TEXT("."),16,InventoryText);
    AddMessage(Parent, TEXT("EQUIPMENT STATS / BEFORE → AFTER"), 18, InventorySilver);
    if (Review.bStatsKnown)
    {
        const auto AddStat = [&](const FString& Name, const FOGLargeNumber& Before, const FOGLargeNumber& After)
        {
            AddMessage(Parent, Name + TEXT(": ") + FOGUiNumberFormatter::Format(Before, true, false) +
                TEXT(" → ") + FOGUiNumberFormatter::Format(After, true, false), 17, InventoryText);
        };
        AddStat(TEXT("Maximum HP"), Review.BeforeStats.MaxHp, Review.AfterStats.MaxHp);
        AddStat(TEXT("Attack"), Review.BeforeStats.Attack, Review.AfterStats.Attack);
        AddStat(TEXT("Defense"), Review.BeforeStats.Defense, Review.AfterStats.Defense);
        AddStat(TEXT("Speed"), FOGLargeNumber::FromInt64(Review.BeforeStats.Speed), FOGLargeNumber::FromInt64(Review.AfterStats.Speed));
        AddMessage(Parent, TEXT("Includes all resolved equipment and earned development. Current HP is preserved."), 15, InventoryMuted);
    }
    else AddMessage(Parent,InventoryProblem(Review.StatsAvailability,TEXT("A complete stat comparison is not currently available for this character.")),16,InventoryMuted);
    AddMessage(Parent, TEXT("Confirm rechecks ownership, the current slot and installed rules. It does not heal the character."),
        16, InventoryMuted);
    AddAction(Parent, Review.bUnequip ? TEXT("CONFIRM UNEQUIP") : TEXT("CONFIRM EQUIP"),
        TEXT("inventory/confirm/") + PendingEquipmentRequestId.ToString());
    AddAction(Parent, TEXT("CANCEL"), TEXT("inventory/cancel"));
}

void UOGGate12NativeRulerWidget::HandleInventorySearchChanged(const FText& Text)
{
    if (!bInventoryOpen || InventorySection!=0 || !InventoryItemRows.IsValid()) return;
    SavePageScroll();
    InventorySearch=Text.ToString(); InventoryPage=0; RebuildInventoryItemRows();
    CurrentPageKey=NavigationKey();
}
void UOGGate12NativeRulerWidget::RebuildInventoryItemRows()
{
    auto* Rows=InventoryItemRows.Get();
    auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Rows || !Session || !bInventoryOpen || InventorySection!=0) return;
    Rows->ClearChildren();
    FOGOwnedInventorySnapshot Snapshot; FString Error;
    if (!Session->ReadOwnedInventory(Snapshot,Error))
    { AddMessage(Rows,InventoryProblem(Error,TEXT("Your belongings could not be opened. Try again.")),17,InventoryWarning); return; }
    TArray<const FOGOwnedInventoryItem*> Matches;
    const FString Query=InventorySearch.TrimStartAndEnd();
    for (const auto& Row:Snapshot.Items)
    {
        if (InventoryFilter==1 && !Row.Bindings.IsEmpty()) continue;
        if (InventoryFilter==2 && Row.Bindings.IsEmpty()) continue;
        if (InventoryFilter==3 && (!Snapshot.bHasTarget ||
            (Row.Item.OwnerEntityId!=Snapshot.Target.ManifestationId &&
             !Row.Bindings.ContainsByPredicate([&](const auto& Binding){return Binding.WearerEntityId==Snapshot.Target.ManifestationId;})))) continue;
        if (!Query.IsEmpty() && !Row.DisplayName.Contains(Query,ESearchCase::IgnoreCase) &&
            !InventoryLabel(TEXT("item_rank"),Row.Item.CurrentRankId,TEXT("")).Contains(Query,ESearchCase::IgnoreCase) &&
            !InventoryLabel(TEXT("item_quality"),Row.Item.QualityId,TEXT("")).Contains(Query,ESearchCase::IgnoreCase)) continue;
        Matches.Add(&Row);
    }
    Matches.Sort([](const FOGOwnedInventoryItem& A,const FOGOwnedInventoryItem& B)
    { const int32 Order=A.DisplayName.Compare(B.DisplayName,ESearchCase::IgnoreCase);
      return Order!=0?Order<0:A.Item.ItemId.ToString()<B.Item.ItemId.ToString(); });
    const int32 LastPage=Matches.IsEmpty()?0:(Matches.Num()-1)/InventoryItemsPerPage;
    InventoryPage=FMath::Clamp(InventoryPage,0,LastPage);
    AddMessage(Rows,FString::Printf(TEXT("%s of %s items"),*FText::AsNumber(Matches.Num()).ToString(),*FText::AsNumber(Snapshot.Items.Num()).ToString()),16,InventoryMuted);
    if (Matches.IsEmpty()) { AddMessage(Rows,TEXT("No belongings match your current filters."),17,InventoryMuted); return; }
    const int32 Start=InventoryPage*InventoryItemsPerPage;
    for (int32 I=Start;I<FMath::Min(Start+InventoryItemsPerPage,Matches.Num());++I)
    {
        const auto& Row=*Matches[I];
        FString Caption=InventoryItemLabel(Snapshot,Row);
        if (!Row.Bindings.IsEmpty()) Caption+=TEXT("  ·  Equipped");
        FOGItemDurabilityState Condition; FString Problem;
        if (FOGItemDurabilityState::Read(Row.Item.DurabilityStateJson,Condition,Problem) && Condition.bBroken) Caption+=TEXT("  ·  Broken");
        auto* Actions=WidgetTree->ConstructWidget<UWrapBox>(); Rows->AddChildToVerticalBox(Actions);
        AddCompactAction(Actions,Caption,TEXT("inventory/item/")+Row.Item.ItemId.ToString(),InventorySelectedItemId==Row.Item.ItemId);
    }
    auto* Paging=WidgetTree->ConstructWidget<UWrapBox>(); Rows->AddChildToVerticalBox(Paging);
    if (InventoryPage>0) AddCompactAction(Paging,TEXT("Previous"),TEXT("inventory/previous"));
    AddMessage(Rows,FString::Printf(TEXT("Page %d of %d"),InventoryPage+1,LastPage+1),15,InventoryMuted);
    if (InventoryPage<LastPage) AddCompactAction(Paging,TEXT("Next"),TEXT("inventory/next"));
}

void UOGGate12NativeRulerWidget::BuildInventory()
{
    InventoryItemRows.Reset();
    if (!Content || !WidgetTree) return;
    UGameInstance* GI = GetGameInstance();
    UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    AddAction(Content,InventorySourceIdentity.IsValid()?TEXT("BACK TO CHARACTER"):TEXT("BACK TO HOME"),TEXT("inventory/close"));
    UOverlay* Layers = WidgetTree->ConstructWidget<UOverlay>(UOverlay::StaticClass());
    UBorder* Surface = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
    Surface->SetBrushColor(FLinearColor(.010f, .010f, .014f, .97f));
    Surface->SetPadding(FMargin(12.f, 18.f));
    UVerticalBox* Body = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
    Surface->AddChild(Body);
    UOverlaySlot* Background = Layers->AddChildToOverlay(Surface);
    Background->SetHorizontalAlignment(HAlign_Fill);
    Background->SetVerticalAlignment(VAlign_Fill);
    auto* Chrome = WidgetTree->ConstructWidget<UOGGate12GothicChromeWidget>(UOGGate12GothicChromeWidget::StaticClass());
    Chrome->Configure(InventorySilver, INDEX_NONE, false);
    Chrome->SetVisibility(ESlateVisibility::HitTestInvisible);
    UOverlaySlot* Ornament = Layers->AddChildToOverlay(Chrome);
    Ornament->SetHorizontalAlignment(HAlign_Fill);
    Ornament->SetVerticalAlignment(VAlign_Fill);
    Content->AddChildToVerticalBox(Layers)->SetPadding(FMargin(4.f, 8.f));
    AddMessage(Body, TEXT("OWNED INVENTORY"), 25, InventorySilver);
    if (!InventoryFeedback.IsEmpty())
        AddMessage(Body, InventoryFeedback, 17, bInventoryFeedbackError ? InventoryWarning : InventorySuccess);
    if (!InventoryRefreshWarning.IsEmpty()) AddMessage(Body, InventoryRefreshWarning, 16, InventoryWarning);
    if (!Session) return;
    FOGOwnedInventorySnapshot Snapshot;
    FString Error;
    if (!Session->ReadOwnedInventory(Snapshot, Error))
    {
        ClearInventoryReview();
        AddMessage(Body,InventoryProblem(Error,TEXT("Your belongings could not be opened. Return home and try again.")),17,InventoryWarning);
        return;
    }
    if (!Snapshot.Availability.IsEmpty())
        AddMessage(Body,InventoryProblem(Snapshot.Availability,TEXT("Equipment changes are currently unavailable. Finish any active encounter or check the installed character content.")),17,InventoryMuted);
    AddMessage(Body, TEXT("EQUIPMENT TARGET"), 20, InventorySilver);
    if (Snapshot.bHasTarget)
    {
        AddMessage(Body, InventoryCopyLabel(Session, Snapshot.Target.ManifestationId), 18, InventoryText);
    }
    else AddMessage(Body, TEXT("No owned Manifestation selected. Inventory can still be browsed."), 17, InventoryMuted);
    if (!Session->OwnedRoster.IsEmpty())
        AddAction(Body, bInventoryTargetPicker ? TEXT("CLOSE CHARACTER PICKER") : TEXT("CHOOSE OWNED CHARACTER"),
            TEXT("inventory/targets"));
    if (bInventoryTargetPicker)
    {
        AddMessage(Body,TEXT("Choosing a character here also changes who you control in the World."),17,InventoryMuted);
        bool bHasChoices=false;
        for (const auto& Identity:Session->OwnedRoster)
        {
            for (const auto& Copy:Identity.Manifestations)
            {
                if (Copy.bLocked || !Copy.ManifestationId.IsValid()) continue;
                bHasChoices=true;
                const bool bCurrent=Copy.ManifestationId==Session->SelectedManifestationId;
                const FString Caption=InventoryCopyLabel(Session,Copy.ManifestationId)+
                    FString::Printf(TEXT("  ·  Level %d"),Copy.Level);
                if (bCurrent) AddMessage(Body,TEXT("Selected  ·  ")+Caption,18,InventorySuccess);
                else AddAction(Body,Caption,TEXT("inventory/target/")+Identity.IdentityId.ToString()+TEXT("|")+Copy.ManifestationId.ToString());
            }
        }
        if (!bHasChoices) AddMessage(Body,TEXT("Unlock a Manifestation in Characters before selecting it."),17,InventoryMuted);
        return;
    }

    if (!PendingEquipmentReview.ConfirmationToken.IsEmpty())
    {
        FOGOwnedEquipmentPreview Fresh;
        if (Session->ReviewOwnedEquipment(PendingEquipmentReview.SlotId,
                PendingEquipmentReview.Item.ItemId, PendingEquipmentReview.bUnequip, Fresh, Error) &&
            Fresh.bCanApply && Fresh.ConfirmationToken == PendingEquipmentReview.ConfirmationToken &&
            (!PendingEquipmentReview.bStatsKnown || (Fresh.bStatsKnown && Fresh.StatPreviewToken == PendingEquipmentReview.StatPreviewToken)))
        {
            PendingEquipmentReview = MoveTemp(Fresh);
            BuildEquipmentReview(Body, PendingEquipmentReview);
            return;
        }
        ClearInventoryReview();
        AddMessage(Body, TEXT("Equipment details changed. Review the current item and slot again."), 17, InventoryWarning);
    }

    const auto* Selected = Snapshot.Items.FindByPredicate([&](const auto& I) { return I.Item.ItemId == InventorySelectedItemId; });
    if (InventorySelectedItemId.IsValid() && !Selected) { InventorySelectedItemId=FOGEntityId(); ClearInventoryReview(); }
    if (!PendingObjectReview.ConfirmationToken.IsEmpty()) { BuildObjectActions(Body,*Session); return; }
    auto* Sections=WidgetTree->ConstructWidget<UWrapBox>(); Body->AddChildToVerticalBox(Sections)->SetPadding(FMargin(0,10));
    AddCompactAction(Sections,TEXT("Belongings"),TEXT("inventory/section/0"),InventorySection==0);
    AddCompactAction(Sections,TEXT("Equipment"),TEXT("inventory/section/1"),InventorySection==1);
    AddCompactAction(Sections,ObjectActionCounterpartyId.IsValid()?TEXT("Offers"):TEXT("Craft & services"),TEXT("inventory/section/2"),InventorySection==2);
    AddCompactAction(Sections,TEXT("Production"),TEXT("inventory/section/3"),InventorySection==3);
    if (InventorySection==3) { BuildProduction(Body,*Session); return; }
    if (InventorySection==2)
    {
        if (Selected) AddMessage(Body,TEXT("Selected item: ")+InventoryItemLabel(Snapshot,*Selected),17,InventoryText);
        BuildObjectActions(Body,*Session); return;
    }
    if (InventorySection==1)
    {
    AddMessage(Body, TEXT("EQUIPMENT SLOTS"), 20, InventorySilver);
    if (!Snapshot.bHasTarget) AddMessage(Body, TEXT("Choose a character to inspect its slots."), 16, InventoryMuted);
    for (const auto& EquipmentSlot : Snapshot.Slots)
    {
        const auto* Equipped = Snapshot.Items.FindByPredicate([&](const auto& I)
        { return I.Item.ItemId == EquipmentSlot.Binding.ItemId; });
        AddMessage(Body, EquipmentSlot.DisplayName + TEXT(" / ") + (EquipmentSlot.bOccupied ?
            (Equipped ? InventoryItemLabel(Snapshot, *Equipped) : FString(TEXT("Stored item unavailable"))) : FString(TEXT("Empty"))),
            18, InventoryText);
        if (!EquipmentSlot.bAuthored)
            AddMessage(Body, TEXT("Stored binding; no approved slot rule is installed for new equipment."), 15, InventoryMuted);
        if (EquipmentSlot.bOccupied)
        {
            FOGOwnedEquipmentPreview Removal;
            if (Session->ReviewOwnedEquipment(EquipmentSlot.SlotId, EquipmentSlot.Binding.ItemId, true, Removal, Error) && Removal.bCanApply)
                AddAction(Body, TEXT("REVIEW UNEQUIP"), TEXT("inventory/unequip/") + EquipmentSlot.SlotId.ToString());
            else if (!Error.IsEmpty()) AddMessage(Body,InventoryProblem(Error,TEXT("This item cannot be removed right now.")),15,InventoryMuted);
        }
    }
    }
    if (InventorySection==0 && !Selected)
    {
        auto* Search=WidgetTree->ConstructWidget<UEditableTextBox>(); FOGNativeUiStyle::StyleSearch(*Search);
        Search->SetHintText(NSLOCTEXT("NoWorld","InventorySearch","Search belongings by name or grade"));
        Search->SetText(FText::FromString(InventorySearch));
        Body->AddChildToVerticalBox(Search)->SetPadding(FMargin(0,8));
        Search->OnTextChanged.AddDynamic(this,&ThisClass::HandleInventorySearchChanged);
        auto* Filters=WidgetTree->ConstructWidget<UWrapBox>(); Body->AddChildToVerticalBox(Filters);
        static const TCHAR* Captions[]={TEXT("All"),TEXT("Unequipped"),TEXT("Equipped"),TEXT("Selected character")};
        for (int32 I=0;I<4;++I) AddCompactAction(Filters,Captions[I],FString::Printf(TEXT("inventory/filter/%d"),I),InventoryFilter==I);
        auto* Items=WidgetTree->ConstructWidget<UVerticalBox>(); Body->AddChildToVerticalBox(Items);
        InventoryItemRows=Items; RebuildInventoryItemRows();
    }
    if (!Selected)
    {
        if (InventorySection==1) AddAction(Body,TEXT("CHOOSE AN ITEM"),TEXT("inventory/section/0"));
        return;
    }
    if (InventorySection==0)
        AddAction(Body,TEXT("BACK TO BELONGINGS"),TEXT("inventory/items"));
    AddMessage(Body, TEXT("OWNED ITEM"), 21, InventorySilver);
    AddMessage(Body, InventoryItemLabel(Snapshot, *Selected), 20, InventoryText);
    AddMessage(Body, TEXT("Owner: ") + InventoryCopyLabel(Session, Selected->Item.OwnerEntityId), 16, InventoryMuted);
    AddMessage(Body,InventoryLabel(TEXT("item_rank"),Selected->Item.CurrentRankId,TEXT("Rank unavailable"))+TEXT("  ·  ")+
        InventoryLabel(TEXT("item_quality"),Selected->Item.QualityId,TEXT("Quality unavailable")),17,InventoryText);
    FOGItemDurabilityState Condition; FString ConditionError;
    if (FOGItemDurabilityState::Read(Selected->Item.DurabilityStateJson,Condition,ConditionError))
        AddMessage(Body,Condition.bBroken?FString(TEXT("Broken")):FString::Printf(TEXT("Condition %.2f%%"),Condition.ConditionBps/100.0),17,Condition.bBroken?InventoryWarning:InventoryText);
    else AddMessage(Body,InventoryProblem(ConditionError,TEXT("Condition unavailable.")),16,InventoryMuted);
    if (auto* Core=GI->GetSubsystem<UOGGameCoreSubsystem>())
        if (auto* Store=Core->GetWorldStore(); Store && Store->IsOpen() && !Store->IsWriteTransactionActive())
        {
            FOGContainerContentRecord Placement; FString Problem;
            if (FOGPhysicalItemStack::Read(*Store,Selected->Item,Placement,Problem))
                AddMessage(Body,TEXT("Quantity: ")+FText::AsNumber(Placement.Amount).ToString(),17,InventoryText);
            else AddMessage(Body,InventoryProblem(Problem,TEXT("Quantity unavailable.")),16,InventoryMuted);
            bool Available=false; FString Reason;
            if (FOGPhysicalItemStack::ReadCustodyAvailability(*Store,Selected->Item,Available,Reason,Problem) && !Available)
                AddMessage(Body,TEXT("This item is currently committed or unavailable for use."),17,InventoryWarning);
        }
    AddAction(Body,TEXT("USE, REPAIR OR DEVELOP"),TEXT("inventory/section/2"));
    TArray<FString> ItemChronicle;
    FString ChronicleError;
    if (Session->ReadOwnedItemChronicle(Selected->Item.ItemId,ItemChronicle,ChronicleError) && !ItemChronicle.IsEmpty())
    {
        AddMessage(Body,TEXT("RECENT ITEM HISTORY"),18,InventorySilver);
        for (const auto& Row:ItemChronicle) AddMessage(Body,Row,15,InventoryMuted);
    }
    for (const auto& Modifier:Selected->Modifiers)
        AddMessage(Body,InventoryLabel(TEXT("item_modifier"),Modifier.ModifierId,TEXT("Recorded item property")),16,InventoryMuted);
    for (const auto& Binding : Selected->Bindings)
    {
        const auto* LocatedSlot = Snapshot.Slots.FindByPredicate([&](const auto& S) { return S.SlotId == Binding.SlotId; });
        AddMessage(Body, TEXT("Equipped by ") + InventoryCopyLabel(Session, Binding.WearerEntityId) +
            TEXT(" / ") + (LocatedSlot ? LocatedSlot->DisplayName : FString(TEXT("Stored equipment slot"))), 15, InventoryMuted);
    }
    if (!ObjectActionCounterpartyId.IsValid())
        BuildStorage(Body,*Session,Selected->Item.ItemId);
    for (const auto& EquipmentSlot : Snapshot.Slots)
    {
        if (!EquipmentSlot.bAuthored) continue;
        FOGOwnedEquipmentPreview Option;
        if (Session->ReviewOwnedEquipment(EquipmentSlot.SlotId, Selected->Item.ItemId, false, Option, Error))
        {
            if (Option.bCanApply)
                AddAction(Body, TEXT("REVIEW EQUIP / ") + EquipmentSlot.DisplayName,
                    TEXT("inventory/equip/") + EquipmentSlot.SlotId.ToString() + TEXT("|") + Selected->Item.ItemId.ToString());
            else AddMessage(Body, EquipmentSlot.DisplayName + TEXT(": ") + FString::Join(Option.MissingRequirements, TEXT(" ")),
                15, InventoryMuted);
        }
        else if (!Error.IsEmpty()) AddMessage(Body,EquipmentSlot.DisplayName+TEXT(": ")+InventoryProblem(Error,TEXT("Equipment unavailable.")),15,InventoryMuted);
    }
}

void UOGGate12NativeRulerWidget::HandleInventoryAction(
    const FString& Action, UOGGate12RulerSessionSubsystem& Session)
{
    // Old UMG buttons may still have queued callbacks after the page rebuild.
    // Bind confirms to one review; ignore stale taps before clearing feedback.
    if (bInventoryCommandInFlight) return;
    const bool EquipmentConfirm = Action.StartsWith(TEXT("inventory/confirm/"));
    const bool ObjectConfirm = Action.StartsWith(TEXT("inventory/object/confirm/"));
    const bool StorageConfirm = Action.StartsWith(TEXT("inventory/storage/confirm/"));
    const bool WorkConfirm = Action.StartsWith(TEXT("inventory/work/confirm/"));
    if (Action == TEXT("inventory/confirm") || Action == TEXT("inventory/object/confirm") ||
        Action == TEXT("inventory/storage/confirm")) return;
    if (EquipmentConfirm || ObjectConfirm || StorageConfirm || WorkConfirm)
    {
        const auto& Request = WorkConfirm ? PendingWorkRequestId : StorageConfirm ? PendingStorageRequestId :
            EquipmentConfirm ? PendingEquipmentRequestId : PendingObjectRequestId;
        const FString Prefix = WorkConfirm ? TEXT("inventory/work/confirm/") : StorageConfirm ? TEXT("inventory/storage/confirm/") :
            EquipmentConfirm ? TEXT("inventory/confirm/") : TEXT("inventory/object/confirm/");
        if (!Request.IsValid() || Action != Prefix + Request.ToString()) return;
        if (SynchronizeInventoryContext(&Session)) { BuildCurrentPage(); return; }
    }
    TGuardValue<bool> InFlight(bInventoryCommandInFlight, true);
    LastUiError.Reset();
    InventoryFeedback.Reset();
    InventoryRefreshWarning.Reset();
    bInventoryFeedbackError = false;
    FString Error;
    if (Action == TEXT("inventory/open"))
    {
        ResetInventoryUi();
        if (Session.Navigate(EOGRulerPrimaryDestination::Home, Error)) bInventoryOpen = true;
        SynchronizeInventoryContext(&Session);
    }
    else if (Action==TEXT("inventory/close"))
    {
        const auto Identity=InventorySourceIdentity;
        const auto Copy=InventorySourceManifestation;
        const auto Owner=InventoryContextRulerId;
        ResetInventoryUi();
        if (Identity.IsValid() && Copy.IsValid() && Session.IsBoundToStoredRuler() && Owner==Session.BoundRulerId &&
            Session.Navigate(EOGRulerPrimaryDestination::Characters,Error))
        {
            // Return to the inspected subject, not whichever target the
            // equipment picker may now have put in control of the World.
            OpenIdentityIndex=Session.OwnedRoster.IndexOfByPredicate([&](const auto& Row)
            { return Row.IdentityId==Identity && Row.Manifestations.ContainsByPredicate([&](const auto& M){return M.ManifestationId==Copy;}); });
            if (OpenIdentityIndex==INDEX_NONE)
            {
                OpenIdentityStableId={}; InspectedManifestation={};
                PlayerActionContext=TEXT("selection-changed");
                LastUiError=TEXT("The inspected character is no longer available.");
            }
            else
            {
                OpenIdentityStableId=Identity; InspectedManifestation=Copy;
                CharacterSection=2; LoadSelectedPresentationPreference(&Session,Error);
            }
        }
    }
    else if (!bInventoryOpen || !Session.IsBoundToStoredRuler())
        Error = TEXT("Open this Ruler's inventory before reviewing equipment.");
    else if (Action==TEXT("inventory/items"))
    {
        ClearInventoryReview(); InventorySelectedItemId={}; InventorySection=0;
    }
    else if (Action.StartsWith(TEXT("inventory/section/")) || Action.StartsWith(TEXT("inventory/filter/")))
    {
        const bool bSection=Action.StartsWith(TEXT("inventory/section/"));
        int32 Index=INDEX_NONE;
        if (LexTryParseString(Index,*Action.Mid(bSection?18:17)) && Index>=0 && Index<4)
        {
            ClearInventoryReview();
            if (bSection) InventorySection=Index;
            else { InventoryFilter=Index; InventoryPage=0; }
        }
    }
    else if (Action==TEXT("inventory/previous") || Action==TEXT("inventory/next"))
    {
        InventoryPage=FMath::Max(0,InventoryPage+(Action==TEXT("inventory/next")?1:-1));
    }
    else if (Action.StartsWith(TEXT("inventory/action-filter/")))
    {
        int32 Index=INDEX_NONE;
        if (LexTryParseString(Index,*Action.Mid(24)) && Index>=0 && Index<=5)
        { ClearInventoryReview(); InventoryActionFilter=Index; }
    }
    else if (Action == TEXT("inventory/targets"))
    {
        ClearInventoryReview();
        bInventoryTargetPicker = !bInventoryTargetPicker;
    }
    else if (Action.StartsWith(TEXT("inventory/target/")))
    {
        ClearInventoryReview();
        FString IdentityText,CopyText;
        FGuid Guid;
        if (!bInventoryTargetPicker || InventoryContextRulerId!=Session.BoundRulerId ||
            !Action.Mid(FString(TEXT("inventory/target/")).Len()).Split(TEXT("|"),&IdentityText,&CopyText) ||
            !FGuid::Parse(CopyText,Guid) || !Guid.IsValid()) return;
        const FOGContentId Identity(IdentityText);
        const FOGEntityId Copy(Guid);
        if (!Identity.IsValid() || !Session.OwnedRoster.ContainsByPredicate([&](const auto& Row)
            { return Row.IdentityId==Identity && Row.Manifestations.ContainsByPredicate([&](const auto& M)
                { return M.ManifestationId==Copy && !M.bLocked; }); }))
            Error=TEXT("The owned character picker changed. Open it again.");
        else if (Session.SelectOwnedManifestation(Identity,Copy,Error))
        {
            if (Session.Navigate(EOGRulerPrimaryDestination::Home,Error))
            {
                bInventoryTargetPicker=false;
                SynchronizeInventoryContext(&Session);
            }
            else
            {
                // A failed Home refresh must not be reported as a failed
                // character selection or leave an invisible picker open.
                ResetInventoryUi();
                PlayerActionContext=TEXT("control-saved");
                LastUiError=Error.IsEmpty()?TEXT("Equipment projection unavailable after selection."):Error;
                BuildCurrentPage();
                return;
            }
        }
    }
    else if (Action.StartsWith(TEXT("inventory/item/")))
    {
        ClearInventoryReview();
        FGuid Id;
        FOGOwnedInventorySnapshot Snapshot;
        if (FGuid::Parse(Action.Mid(15), Id) && Session.ReadOwnedInventory(Snapshot, Error) &&
            Snapshot.Items.ContainsByPredicate([&](const auto& I) { return I.Item.ItemId == FOGEntityId(Id); }))
            InventorySelectedItemId = FOGEntityId(Id);
        else if (Error.IsEmpty()) Error = TEXT("This item instance is no longer in owned inventory.");
    }
    else if (Action == TEXT("inventory/cancel")) ClearInventoryReview();
    else if (Action == TEXT("inventory/object/leave"))
    { ClearInventoryReview(); ClearObjectActionCounterparty(); }
    else if (Action.StartsWith(TEXT("inventory/work/")))
    {
        if (InventorySection!=3 || Session.CurrentDestination!=EOGRulerPrimaryDestination::Home) return;
        auto* GI=GetGameInstance(); auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        auto* Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
        if (!Store) Error=TEXT("The World is unavailable.");
        else if (Action==TEXT("inventory/work/next") || Action==TEXT("inventory/work/previous"))
        {
            ClearInventoryReview();
            if (Action.EndsWith(TEXT("/next")) && WorkNext.EventId.IsValid()) { WorkBack.Add(WorkBefore); WorkBefore=WorkNext; }
            else if (Action.EndsWith(TEXT("/previous")) && !WorkBack.IsEmpty()) WorkBefore=WorkBack.Pop();
        }
        else if (WorkConfirm)
        {
            const auto Review=PendingWorkReview; const auto Request=PendingWorkRequestId; const bool Collect=bPendingWorkCollect;
            const auto Owner=Session.BoundRulerId; ClearInventoryReview();
            FOGOwnedObjectWorkView Current;
            if (!FOGObjectActionService(*Store).ReadOwnedWork(Review.ProjectId,Owner,Core->GetCanonicalWorldTick(),Current,Error) ||
                Current.Witness!=Review.Witness || !(Collect?Current.bMayCollect:Current.bMayCancel))
                Error=TEXT("This order or its property changed. Review it again.");
            else
            {
                FOGWorldStrategicCommand Command; Command.RequestId=Request; Command.SubjectId=Review.ProjectId;
                Command.Action=Collect?EOGWorldStrategicAction::CollectObjectWorkEscrow:EOGWorldStrategicAction::CancelObjectWork;
                FOGWorldStrategicCommandResult Result;
                const bool Applied=Core->ExecuteWorldStrategicCommand(Command,Result,Error);
                if (!IsValid(Core) || !Core->IsCoreReady() || Core->GetWorldStore()!=Store || !IsValid(&Session) ||
                    Session.BoundRulerId!=Owner || Session.CurrentDestination!=EOGRulerPrimaryDestination::Home || !bInventoryOpen) return;
                if (Applied) { Error.Reset(); InventoryFeedback=Collect?TEXT("Collection recorded. Review remaining property below."):TEXT("Cancellation recorded."); }
                else if (Error.IsEmpty()) Error=TEXT("The work action was not accepted.");
            }
        }
        else
        {
            const FString CancelPrefix=TEXT("inventory/work/cancel/"), CollectPrefix=TEXT("inventory/work/collect/");
            const bool Collect=Action.StartsWith(CollectPrefix); FGuid Project;
            ClearInventoryReview();
            if (!(Collect || Action.StartsWith(CancelPrefix)) || !FGuid::Parse(Action.Mid(Collect?CollectPrefix.Len():CancelPrefix.Len()),Project) ||
                !FOGObjectActionService(*Store).ReadOwnedWork(FOGEntityId(Project),Session.BoundRulerId,Core->GetCanonicalWorldTick(),PendingWorkReview,Error) ||
                !(Collect?PendingWorkReview.bMayCollect:PendingWorkReview.bMayCancel))
                Error=TEXT("This order no longer supports that action.");
            else { PendingWorkRequestId=FOGEntityId::NewId(); bPendingWorkCollect=Collect; }
        }
    }
    else if (StorageConfirm)
    {
        const auto Review=PendingStorageReview;
        const auto Request=PendingStorageRequestId;
        ClearInventoryReview();
        if (Review.ItemId!=InventorySelectedItemId)
            Error=TEXT("Select the same item before confirming its storage move.");
        else if (Session.ConfirmOwnedStorage(Review,Request,Error))
            InventoryFeedback=TEXT("Moved to ")+Review.DestinationName+TEXT(".");
    }
    else if (Action.StartsWith(TEXT("inventory/storage/review/")))
    {
        ClearInventoryReview();
        FString DestinationText,ItemText;
        FGuid Destination,Item;
        if (!Action.Mid(UE_ARRAY_COUNT(TEXT("inventory/storage/review/"))-1).Split(TEXT("|"),&DestinationText,&ItemText) ||
            !FGuid::Parse(DestinationText,Destination) || !FGuid::Parse(ItemText,Item) ||
            FOGEntityId(Item)!=InventorySelectedItemId)
            Error=TEXT("The selected item changed. Review storage again.");
        else
        {
            FOGInventoryStorageMove Review;
            if (Session.ReviewOwnedStorage(FOGEntityId(Item),FOGEntityId(Destination),Review,Error))
            {
                if (!Review.bCanMove) Error=Review.Reason;
                else { PendingStorageReview=MoveTemp(Review); PendingStorageRequestId=FOGEntityId::NewId(); }
            }
        }
    }
    else if (ObjectConfirm)
    {
        const auto Review=PendingObjectReview; const auto Request=PendingObjectRequestId; ClearInventoryReview();
        if (Review.ConfirmationToken.IsEmpty() || !Request.IsValid())
            Error=TEXT("Review an action before confirming.");
        else if (Review.Context.CounterpartyId!=ObjectActionCounterpartyId ||
            !HasCurrentWorldObjectOffer(Review.ActionId) || !HasCurrentWorldOfferQuote(Review))
            Error=TEXT("This World offer is no longer available. Return to the counterparty.");
        else if (Session.ConfirmOwnedObjectAction(Review,Request,Error))
        {
            InventoryRefreshWarning=Error.IsEmpty()?FString():InventoryProblem(Error,TEXT("Your action was saved. Some views need refreshing."));
            Error.Reset();
            // The canonical executor may start a lasting Project rather than produce output immediately.
            InventoryFeedback=Review.DisplayName.ToString()+TEXT(" — accepted. Check your belongings or Production for the result.");
        }
    }
    else if (Action.StartsWith(TEXT("inventory/object/review/")))
    {
        ClearInventoryReview(); FOGObjectActionPreview Review;
        const FOGContentId Id(Action.Mid(24));
        if (!Id.IsValid() || !HasCurrentWorldObjectOffer(Id))
            Error=TEXT("This World offer is no longer available. Return to the counterparty.");
        else if (Session.ReviewOwnedObjectAction(Id,InventorySelectedItemId,ObjectActionCounterpartyId,Review,Error))
        {
            if (!HasCurrentWorldObjectOffer(Review.ActionId) || !HasCurrentWorldOfferQuote(Review))
                Error=TEXT("This World offer was withdrawn during review.");
            else if (!Review.bCanApply) Error=FString::Join(Review.MissingRequirements,TEXT(" "));
            else { PendingObjectReview=MoveTemp(Review); PendingObjectRequestId=FOGEntityId::NewId(); }
        }
    }
    else if (Action.StartsWith(TEXT("inventory/equip/")) || Action.StartsWith(TEXT("inventory/unequip/")))
    {
        ClearInventoryReview();
        const bool bUnequip = Action.StartsWith(TEXT("inventory/unequip/"));
        const FString Payload = Action.Mid(bUnequip ? 18 : 16);
        FString SlotKey = Payload, Item;
        FOGEntityId ItemId;
        FGuid Guid;
        if (!bUnequip && (!Payload.Split(TEXT("|"), &SlotKey, &Item) || !FGuid::Parse(Item, Guid)))
            Error = TEXT("This equipment choice is invalid. Review an owned item again.");
        else
        {
            if (!bUnequip) ItemId = FOGEntityId(Guid);
            FOGOwnedEquipmentPreview Review;
            if (Session.ReviewOwnedEquipment(FOGContentId(SlotKey), ItemId, bUnequip, Review, Error))
            {
                if (!Review.bCanApply) Error = FString::Join(Review.MissingRequirements, TEXT(" "));
                else
                {
                    PendingEquipmentReview = MoveTemp(Review);
                    PendingEquipmentRequestId = FOGEntityId::NewId();
                }
            }
        }
    }
    else if (EquipmentConfirm)
    {
        const FOGOwnedEquipmentPreview Review = PendingEquipmentReview;
        const FOGEntityId Request = PendingEquipmentRequestId;
        ClearInventoryReview();
        if (Review.ConfirmationToken.IsEmpty() || !Request.IsValid())
            Error = TEXT("Review an equipment change before confirming.");
        else if (Session.ConfirmOwnedEquipment(Review, Request, Error))
        {
            InventoryRefreshWarning=Error.IsEmpty()?FString():InventoryProblem(Error,TEXT("Your equipment change was saved. Some views need refreshing."));
            Error.Reset();
            InventoryFeedback = Review.bUnequip ? TEXT("Unequip saved. The item remains owned.") :
                TEXT("Equipment change saved for the selected owned copy.");
        }
    }
    else Error = TEXT("Unrecognized inventory action.");
    if (!Error.IsEmpty())
    {
        ClearInventoryReview();
        InventoryFeedback=InventoryProblem(Error,TEXT("This action could not be completed. Review the current item, character and requirements before trying again."));
        bInventoryFeedbackError = true;
        if (!bInventoryOpen) LastUiError=InventoryFeedback;
    }
    BuildCurrentPage();
}

void UOGGate12NativeRulerWidget::ClearObjectActionCounterparty()
{
    ObjectActionCounterpartyId=FOGEntityId();
    WorldObjectOfferReceiver.Reset();
    WorldObjectOfferLease.Invalidate();
    WorldObjectOfferResidentSite=FOGEntityId();
}

bool UOGGate12NativeRulerWidget::HasCurrentWorldObjectOffer(const FOGContentId& ActionId) const
{
    if (!WorldObjectOfferLease.IsValid()) return !ObjectActionCounterpartyId.IsValid();
    const auto* Receiver=WorldObjectOfferReceiver.Get();
    FGuid CurrentLease;
    FOGEntityId CurrentResidentSite;
    return Receiver && Receiver->GetWorld() == GetWorld() &&
        Receiver->ReadActiveWorldOfferLease(ObjectActionCounterpartyId, CurrentLease, &CurrentResidentSite) &&
        CurrentLease == WorldObjectOfferLease && CurrentResidentSite == WorldObjectOfferResidentSite &&
        (!ActionId.IsValid() || Receiver->HasActiveWorldOfferAction(ObjectActionCounterpartyId,WorldObjectOfferLease,ActionId));
}

bool UOGGate12NativeRulerWidget::HasCurrentWorldOfferQuote(const FOGObjectActionPreview& Review) const
{
    if (!ObjectActionCounterpartyId.IsValid()) return !Review.Context.CounterpartyId.IsValid();
    const auto* Receiver=WorldObjectOfferReceiver.Get();
    return Receiver && HasCurrentWorldObjectOffer(Review.ActionId) && Review.Context.CounterpartyId==ObjectActionCounterpartyId &&
        Receiver->MatchesActiveWorldOfferQuote(ObjectActionCounterpartyId,WorldObjectOfferLease,Review.ActionId,Review.OfferStateJson);
}

bool UOGGate12NativeRulerWidget::OpenWorldObjectActions(const FOGEntityId& Counterparty,
    UOGObjectOfferDefinitionReceiver* Receiver,FString& Error)
{
    if (bInventoryCommandInFlight) { Error=TEXT("An inventory confirmation is already in progress."); return false; }
    auto* GI=GetGameInstance(); auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session || !Counterparty.IsValid()) { Error=TEXT("This counterparty is unavailable."); return false; }
    const TWeakObjectPtr<UOGObjectOfferDefinitionReceiver> PhysicalReceiver(Receiver);
    FGuid SourceLease;
    FOGEntityId AdmittedResidentSite;
    if (!Receiver || Receiver->GetWorld()!=GetWorld() ||
        !Receiver->ReadActiveWorldOfferLease(Counterparty, SourceLease, &AdmittedResidentSite))
    { Error=TEXT("This physical World offer is unavailable."); return false; }
    TArray<FOGObjectActionPreview> Actions;
    if (!Session->ReadOwnedObjectActions(FOGEntityId(),Counterparty,Actions,Error)) return false;
    if (!Actions.ContainsByPredicate([&](const auto& Action)
        { return PhysicalReceiver.IsValid() &&
            PhysicalReceiver->HasActiveWorldOfferAction(Counterparty,SourceLease,Action.ActionId) &&
            PhysicalReceiver->MatchesActiveWorldOfferQuote(Counterparty,SourceLease,Action.ActionId,Action.OfferStateJson); }))
    { Error=TEXT("No offers are available from this World source."); return false; }
    if (!Session->ReturnToRuler(Error) || !Session->Navigate(EOGRulerPrimaryDestination::Home,Error)) return false;
    ResetInventoryUi(); bInventoryOpen=true; SynchronizeInventoryContext(Session);
    ObjectActionCounterpartyId=Counterparty; InventorySection=2;
    WorldObjectOfferReceiver=PhysicalReceiver;
    WorldObjectOfferLease=SourceLease;
    // The local offer cannot silently migrate with a resident after the
    // player authorizes this site. Static stations keep an empty site token.
    WorldObjectOfferResidentSite=AdmittedResidentSite;
    if (!HasCurrentWorldObjectOffer())
    { ResetInventoryUi(); Error=TEXT("The World offer was withdrawn while opening its review."); return false; }
    BuildCurrentPage();
    return true;
}
void UOGGate12NativeRulerWidget::BuildProduction(UVerticalBox* Parent,UOGGate12RulerSessionSubsystem& Session)
{
    auto* GI=GetGameInstance(); auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    if (!Store || !Session.IsBoundToStoredRuler()) return;
    FOGObjectActionService Service(*Store); FString Error;
    const auto Tick=Core->GetCanonicalWorldTick();
    auto Render=[&](const FOGOwnedObjectWorkView& V)
    {
        auto* Card=WidgetTree->ConstructWidget<UVerticalBox>();
        Parent->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,Card,EOGNativeSurface::Panel))->SetPadding(FMargin(0,6));
        AddMessage(Card,V.DisplayName,21,InventorySilver);
        const TCHAR* Status=V.Status==EOGProjectStatus::Completed?TEXT("Completed"):
            V.Status==EOGProjectStatus::Failed?TEXT("Failed"):V.Status==EOGProjectStatus::Cancelled?TEXT("Cancelled"):
            V.Phase==TEXT("working")?TEXT("In progress"):V.Phase==TEXT("interrupted")?TEXT("Interrupted"):TEXT("Awaiting work");
        AddMessage(Card,FString(Status)+FString::Printf(TEXT(" · %.1f%%"),V.ProgressBps/100.0),17,InventoryText);
        if (!V.bDefinitionAvailable) AddMessage(Card,TEXT("Install the required content version before managing this order."),16,InventoryWarning);
        else if (V.bCommission) AddMessage(Card,TEXT("Commissioned service"),16,InventoryMuted);
        else AddMessage(Card,InventoryCopyLabel(&Session,V.AssigneeId),16,InventoryMuted);
        if (V.HeldItemStacks>0) AddMessage(Card,FString::Printf(TEXT("%d item stacks retained for you"),V.HeldItemStacks),16,InventoryMuted);
        if (V.FinishedItemStacks>0) AddMessage(Card,FString::Printf(TEXT("%d item stacks awaiting collection"),V.FinishedItemStacks),16,InventorySuccess);
        for (const auto& Resource:V.HeldResources)
            AddMessage(Card,InventoryLabel(TEXT("resource"),Resource.Key,TEXT("Resource"))+TEXT(" retained · ")+FText::AsNumber(Resource.Value).ToString(),16,InventoryMuted);
        if (!V.bPresent && (V.HeldItemStacks>0 || V.FinishedItemStacks>0))
            AddMessage(Card,TEXT("Physical collection requires an available representative at the worksite."),16,InventoryWarning);
        return Card;
    };
    AddMessage(Parent,TEXT("PRODUCTION & COMMISSIONS"),22,InventorySilver);
    if (PendingWorkRequestId.IsValid())
    {
        FOGOwnedObjectWorkView Fresh;
        if (Service.ReadOwnedWork(PendingWorkReview.ProjectId,Session.BoundRulerId,Tick,Fresh,Error) &&
            Fresh.Witness==PendingWorkReview.Witness && (bPendingWorkCollect?Fresh.bMayCollect:Fresh.bMayCancel))
        {
            auto* Card=Render(Fresh);
            if (bPendingWorkCollect)
                AddMessage(Card,TEXT("Collect only property still retained by this order. Already spent or transferred materials are not returned."),17,InventoryMuted);
            else
                AddMessage(Card,Fresh.Cancellation==EOGObjectEscrowDisposition::Forfeit?
                    TEXT("Cancelling forfeits the retained materials covered by this order."):
                    Fresh.Cancellation==EOGObjectEscrowDisposition::Return?TEXT("The cancellation terms return remaining property where collection is possible."):
                    TEXT("Remaining property stays with the order until collection is possible."),17,InventoryWarning);
            AddAction(Card,bPendingWorkCollect?TEXT("CONFIRM COLLECTION"):TEXT("CONFIRM CANCELLATION"),
                TEXT("inventory/work/confirm/")+PendingWorkRequestId.ToString());
            AddAction(Card,TEXT("BACK TO PRODUCTION"),TEXT("inventory/cancel")); return;
        }
        ClearInventoryReview(); AddMessage(Parent,TEXT("Order details changed. Review the current order again."),17,InventoryWarning);
    }
    TArray<FOGOwnedObjectWorkView> Rows; int32 Unavailable=0;
    if (!Service.ListOwnedWorkPage(Session.BoundRulerId,Tick,WorkBefore,Rows,WorkNext,Unavailable,Error))
    { AddMessage(Parent,InventoryProblem(Error,TEXT("Production history is unavailable. Try opening it again.")),17,InventoryWarning); return; }
    if (Rows.IsEmpty()) AddMessage(Parent,TEXT("No production orders on this page."),17,InventoryMuted);
    if (Unavailable>0) AddMessage(Parent,FString::Printf(TEXT("%d orders could not be opened."),Unavailable),16,InventoryWarning);
    for (const auto& V:Rows)
    {
        auto* Card=Render(V);
        if (V.bMayCancel) AddAction(Card,TEXT("REVIEW CANCELLATION"),TEXT("inventory/work/cancel/")+V.ProjectId.ToString());
        if (V.bMayCollect) AddAction(Card,TEXT("REVIEW COLLECTION"),TEXT("inventory/work/collect/")+V.ProjectId.ToString());
    }
    if (!WorkBack.IsEmpty()) AddAction(Parent,TEXT("NEWER ORDERS"),TEXT("inventory/work/previous"));
    if (WorkNext.EventId.IsValid()) AddAction(Parent,TEXT("OLDER ORDERS"),TEXT("inventory/work/next"));
}

void UOGGate12NativeRulerWidget::BuildStorage(UVerticalBox* Parent,
    UOGGate12RulerSessionSubsystem& Session,const FOGEntityId& SelectedItem)
{
    AddMessage(Parent,TEXT("STORAGE"),20,InventorySilver);
    FString Error;
    if (PendingStorageRequestId.IsValid())
    {
        FOGInventoryStorageMove Fresh;
        if (PendingStorageReview.ItemId==SelectedItem &&
            Session.ReviewOwnedStorage(SelectedItem,PendingStorageReview.Destination,Fresh,Error) &&
            Fresh.bCanMove && Fresh.ConfirmationToken==PendingStorageReview.ConfirmationToken)
        {
            AddMessage(Parent,(Fresh.FromName.IsEmpty()?FString(TEXT("Unstowed")):Fresh.FromName)+
                TEXT(" → ")+Fresh.DestinationName,18,InventorySilver);
            if (Fresh.Amount>1)
                AddMessage(Parent,TEXT("Whole stack / ")+FText::AsNumber(Fresh.Amount).ToString(),16,InventoryText);
            TArray<FName> Dimensions;
            Fresh.Capacity.GetKeys(Dimensions);
            Dimensions.Sort([](FName A,FName B){return A.LexicalLess(B);});
            for (FName Dimension:Dimensions)
            {
                const int64 Limit=Fresh.Capacity.FindChecked(Dimension);
                const FString Maximum=Limit<0?FString(TEXT("Unlimited")):FText::AsNumber(Limit).ToString();
                const FString Label=InventoryLabel(TEXT("storage_capacity"),FOGContentId(Dimension.ToString()),TEXT("Capacity"));
                AddMessage(Parent,Label+TEXT("  ")+FText::AsNumber(Fresh.Before.FindRef(Dimension)).ToString()+
                    TEXT(" → ")+FText::AsNumber(Fresh.After.FindRef(Dimension)).ToString()+TEXT(" / ")+Maximum,16,InventoryText);
            }
            AddAction(Parent,TEXT("CONFIRM MOVE"),TEXT("inventory/storage/confirm/")+PendingStorageRequestId.ToString());
            AddAction(Parent,TEXT("CANCEL"),TEXT("inventory/cancel"));
            return;
        }
        ClearInventoryReview();
        AddMessage(Parent,InventoryProblem(Error,TEXT("Storage changed. Review the move again.")),16,InventoryWarning);
    }
    TArray<FOGInventoryStorageMove> Options;
    if (!Session.ReadOwnedStorage(SelectedItem,Options,Error))
    { AddMessage(Parent,InventoryProblem(Error,TEXT("Storage could not be opened.")),16,InventoryWarning); return; }
    if (Options.IsEmpty()) AddMessage(Parent,TEXT("This owner has no stored compartments."),16,InventoryMuted);
    for (const auto& Option:Options)
    {
        if (Option.bCanMove)
            AddAction(Parent,TEXT("REVIEW MOVE / ")+Option.DestinationName,
                TEXT("inventory/storage/review/")+Option.Destination.ToString()+TEXT("|")+SelectedItem.ToString());
        else
            AddMessage(Parent,Option.DestinationName+TEXT(" / ")+Option.Reason,16,InventoryMuted);
    }
}

void UOGGate12NativeRulerWidget::BuildObjectActions(UVerticalBox* Parent,UOGGate12RulerSessionSubsystem& Session)
{
    AddMessage(Parent,ObjectActionCounterpartyId.IsValid()?TEXT("AVAILABLE OFFERS"):TEXT("CRAFT & SERVICES"),20,InventorySilver);
    if (ObjectActionCounterpartyId.IsValid()) AddAction(Parent,TEXT("LEAVE TRADE"),TEXT("inventory/object/leave"));
    if (!HasCurrentWorldObjectOffer())
    {
        ClearInventoryReview();
        AddMessage(Parent,TEXT("The World offer is no longer available."),17,InventoryWarning);
        return;
    }
    FString Error;
    if (!PendingObjectReview.ConfirmationToken.IsEmpty())
    {
        FOGObjectActionPreview Fresh;
        if (!HasCurrentWorldObjectOffer(PendingObjectReview.ActionId) ||
            !Session.ReviewOwnedObjectAction(PendingObjectReview.ActionId,InventorySelectedItemId,ObjectActionCounterpartyId,Fresh,Error) ||
            !HasCurrentWorldObjectOffer(Fresh.ActionId) || !HasCurrentWorldOfferQuote(Fresh) || !Fresh.bCanApply ||
            Fresh.ConfirmationToken!=PendingObjectReview.ConfirmationToken)
        { ClearInventoryReview(); AddMessage(Parent,TEXT("The action changed. Review it again."),17,InventoryWarning); }
        else
        {
            AddMessage(Parent,Fresh.DisplayName.ToString(),22,InventorySilver);
            if (!Fresh.Description.IsEmpty()) AddMessage(Parent,Fresh.Description.ToString(),17,InventoryText);
            for (const auto& Input:Fresh.Inputs)
            {
                const FString Verb=Input.Disposition==EOGObjectInputDisposition::Consume?TEXT("Use: "):
                    Input.Disposition==EOGObjectInputDisposition::Transfer?(Input.NewOwnerId==Fresh.Context.RulerId?TEXT("Receive: "):TEXT("Give: ")):TEXT("Required tool: ");
                FString Label=Verb+Input.DisplayName.ToString();
                if (Input.StackAmount>1 || Input.UnitCount>1)
                    Label+=FString::Printf(TEXT(" ×%d / %s available"),Input.UnitCount,*LexToString(Input.StackAmount));
                AddMessage(Parent,Label,16,InventoryText);
            }
            for (const auto& Wallet:Fresh.Wallets)
                AddMessage(Parent,(Wallet.OwnerId==Fresh.Context.RulerId?TEXT("You / "):TEXT("Counterparty / "))+Wallet.DisplayName.ToString()+TEXT(": ")+LexToString(Wallet.Before)+TEXT(" → ")+LexToString(Wallet.After),
                    16,Wallet.After<Wallet.Before?InventoryWarning:InventorySuccess);
            auto* Library=UOGDefinitionLibrary::Get();
            for (const auto& Output:Fresh.Outputs)
            {
                const auto* Definition=Library?Cast<UOGObjectDefinition>(Library->Resolve(TEXT("object"),Output.ObjectId)):nullptr;
                AddMessage(Parent,(Output.To==EOGObjectActionParty::Ruler?TEXT("Receive: "):TEXT("Give: "))+(Definition?Definition->DisplayName.ToString():TEXT("Item"))+
                    FString::Printf(TEXT(" x%d"),Output.InstanceCount),17,InventorySuccess);
            }
            if (Fresh.bGrantsPractice)
            {
                const auto Grade=[](const FOGContentId& Id){return Id.IsEmpty()?FString(TEXT("Unranked")):InventoryLabel(TEXT("proficiency_grade"),Id,TEXT("Recorded grade"));};
                AddMessage(Parent,InventoryCopyLabel(&Session,Fresh.Context.PracticingManifestationId)+TEXT(" / ")+
                    Fresh.PracticeToolName.ToString()+TEXT(" practice"),17,InventorySuccess);
                if (Fresh.PracticeBefore.GradeId!=Fresh.PracticeAfter.GradeId)
                    AddMessage(Parent,Grade(Fresh.PracticeBefore.GradeId)+TEXT(" → ")+Grade(Fresh.PracticeAfter.GradeId),
                        17,InventorySuccess);
                else AddMessage(Parent,Grade(Fresh.PracticeAfter.GradeId)+TEXT(" / practice advances"),16,InventoryText);
            }
            if (Fresh.bEnhancesSubject)
            {
                const auto Grade=[](FName Kind,const FOGContentId& Id){return Id.IsEmpty()?FString(TEXT("Ungraded")):InventoryLabel(Kind,Id,TEXT("Recorded grade"));};
                AddMessage(Parent,TEXT("Item Rank  ")+Grade(TEXT("item_rank"),Fresh.SubjectBefore.CurrentRankId)+TEXT(" → ")+
                    Grade(TEXT("item_rank"),Fresh.EnhancedRankId),17,InventorySuccess);
                AddMessage(Parent,TEXT("Item Quality  ")+Grade(TEXT("item_quality"),Fresh.SubjectBefore.QualityId)+TEXT(" → ")+
                    Grade(TEXT("item_quality"),Fresh.EnhancedQualityId),17,InventorySuccess);
                AddMessage(Parent,TEXT("This item keeps its identity, condition and history."),16,InventoryMuted);
            }
            if (Fresh.bRestoresHealth)
            {
                const FString Recipient=Fresh.Context.HealthRecipientId==Fresh.Context.RulerId
                    ? FString(TEXT("Protagonist")) : InventoryCopyLabel(&Session,Fresh.Context.HealthRecipientId);
                AddMessage(Parent,Recipient+TEXT(" / HP"),17,InventorySilver);
                AddMessage(Parent,FOGUiNumberFormatter::Format(Fresh.HealthBefore,true,false)+TEXT(" → ")+
                    FOGUiNumberFormatter::Format(Fresh.HealthAfter,true,false)+TEXT(" / ")+
                    FOGUiNumberFormatter::Format(Fresh.HealthMaximum,true,false),17,InventorySuccess);
            }
            if (Fresh.bRepairsSubject)
                AddMessage(Parent,FString::Printf(TEXT("Condition %s%.2f%% → %.2f%%"),
                    Fresh.bSubjectWasBroken?TEXT("Broken / "):TEXT(""),
                    Fresh.RepairBeforeConditionBps/100.0,Fresh.RepairAfterConditionBps/100.0),17,InventoryText);
            AddAction(Parent,TEXT("CONFIRM"),TEXT("inventory/object/confirm/")+PendingObjectRequestId.ToString());
            AddAction(Parent,TEXT("CANCEL"),TEXT("inventory/cancel")); return;
        }
    }
    TArray<FOGObjectActionPreview> Actions;
    if (!Session.ReadOwnedObjectActions(InventorySelectedItemId,ObjectActionCounterpartyId,Actions,Error))
    { AddMessage(Parent,InventoryProblem(Error,TEXT("Available actions could not be opened. Check your selected character and try again.")),16,InventoryWarning); return; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Filters=WidgetTree->ConstructWidget<UWrapBox>(); Parent->AddChildToVerticalBox(Filters);
    static const TCHAR* Captions[]={TEXT("All"),TEXT("Known recipes"),TEXT("Use"),TEXT("Repair"),TEXT("Enhance"),TEXT("Exchange")};
    for (int32 I=0;I<6;++I) AddCompactAction(Filters,Captions[I],FString::Printf(TEXT("inventory/action-filter/%d"),I),InventoryActionFilter==I);
    Actions.RemoveAll([&](const auto& Action)
    {
        if (!HasCurrentWorldObjectOffer(Action.ActionId) || !HasCurrentWorldOfferQuote(Action)) return true;
        const auto* Definition=Library?Cast<UOGObjectActionDefinition>(Library->Resolve(TEXT("object_action"),Action.ActionId)):nullptr;
        if (!Definition) return true;
        // A local undiscovered recipe must not reveal its name, ingredients or effects.
        if (!ObjectActionCounterpartyId.IsValid() && Definition->RequiredRecipeDiscoveryId.IsValid() && !Action.RecipeKnowledgeSourceEventId.IsValid()) return true;
        if (InventoryActionFilter==0) return false;
        const EOGObjectActionKind Kinds[]={EOGObjectActionKind::Craft,EOGObjectActionKind::Use,EOGObjectActionKind::Repair,EOGObjectActionKind::Enhance,EOGObjectActionKind::Exchange};
        return Definition->Kind!=Kinds[InventoryActionFilter-1];
    });
    if (Actions.IsEmpty()) AddMessage(Parent,TEXT("No actions match the selected category and current circumstances."),16,InventoryMuted);
    for (const auto& Action:Actions)
    {
        if (Action.bCanApply) AddAction(Parent,Action.DisplayName.ToString(),TEXT("inventory/object/review/")+Action.ActionId.ToString());
        else AddMessage(Parent,Action.DisplayName.ToString()+TEXT(" — ")+FString::Join(Action.MissingRequirements,TEXT(" ")),16,InventoryMuted);
    }
}
