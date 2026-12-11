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
    PendingEquipmentReview = FOGOwnedEquipmentPreview();
    PendingEquipmentRequestId = FOGEntityId();
}

void UOGGate12NativeRulerWidget::ResetInventoryUi()
{
    bInventoryOpen = false;
    ClearObjectActionCounterparty();
    bInventoryTargetPicker = false;
    InventorySelectedItemId = FOGEntityId();
    InventoryContextRulerId = FOGEntityId();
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
    if (InventoryContextRulerId!=Session->BoundRulerId) ClearObjectActionCounterparty();
    InventoryContextRulerId = Session->BoundRulerId;
    InventoryContextIdentityId = Session->SelectedIdentityId;
    InventoryContextManifestationId = Session->SelectedManifestationId;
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
    else AddMessage(Parent, TEXT("Equip this owned item in the empty authored slot."), 17, InventoryText);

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
    else AddMessage(Parent, Review.StatsAvailability.IsEmpty() ?
        TEXT("Total stats need this owned copy's existing resolved projection.") : Review.StatsAvailability, 16, InventoryMuted);
    AddMessage(Parent, TEXT("Confirm rechecks ownership, the current slot and installed rules. It does not heal the character."),
        16, InventoryMuted);
    AddAction(Parent, Review.bUnequip ? TEXT("CONFIRM UNEQUIP") : TEXT("CONFIRM EQUIP"),
        TEXT("inventory/confirm/") + PendingEquipmentRequestId.ToString());
    AddAction(Parent, TEXT("CANCEL"), TEXT("inventory/cancel"));
}

void UOGGate12NativeRulerWidget::BuildInventory()
{
    if (!Content || !WidgetTree) return;
    UGameInstance* GI = GetGameInstance();
    UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    AddAction(Content, TEXT("BACK TO HOME"), TEXT("inventory/close"));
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
        AddMessage(Body, TEXT("Inventory unavailable: ") + Error, 17, InventoryWarning);
        return;
    }
    if (!Snapshot.Availability.IsEmpty()) AddMessage(Body, Snapshot.Availability, 17, InventoryMuted);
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
        for (int32 I = 0; I < Session->OwnedRoster.Num(); ++I)
        {
            const auto& Identity = Session->OwnedRoster[I];
            for (int32 J = 0; J < Identity.Manifestations.Num(); ++J)
            {
                const auto& Copy = Identity.Manifestations[J];
                if (Copy.bLocked) continue;
                AddAction(Body, InventoryCopyLabel(Session, Copy.ManifestationId) +
                    FString::Printf(TEXT(" / level %d"), Copy.Level),
                    FString::Printf(TEXT("inventory/target/%d/%d"), I, J));
            }
        }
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

    BuildObjectActions(Body,*Session);
    if (!PendingObjectReview.ConfirmationToken.IsEmpty()) return;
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
            else if (!Error.IsEmpty()) AddMessage(Body, Error, 15, InventoryMuted);
        }
    }
    AddMessage(Body, FString::Printf(TEXT("OWNED ITEMS / %d"), Snapshot.Items.Num()), 20, InventorySilver);
    if (Snapshot.Items.IsEmpty())
        AddMessage(Body, TEXT("No owned item instances are recorded for this Ruler or its Manifestations."), 17, InventoryMuted);
    const auto* Selected = Snapshot.Items.FindByPredicate([&](const auto& I) { return I.Item.ItemId == InventorySelectedItemId; });
    if (InventorySelectedItemId.IsValid() && !Selected) InventorySelectedItemId = FOGEntityId();
    for (const auto& Item : Snapshot.Items)
        AddAction(Body, InventoryItemLabel(Snapshot, Item) + (Item.Bindings.IsEmpty() ? TEXT("") : TEXT(" [EQUIPPED]")),
            TEXT("inventory/item/") + Item.Item.ItemId.ToString());
    if (!Selected) return;
    AddMessage(Body, TEXT("OWNED ITEM"), 21, InventorySilver);
    AddMessage(Body, InventoryItemLabel(Snapshot, *Selected), 20, InventoryText);
    AddMessage(Body, TEXT("Owner: ") + InventoryCopyLabel(Session, Selected->Item.OwnerEntityId), 16, InventoryMuted);
    TArray<FString> ItemChronicle;
    FString ChronicleError;
    if (Session->ReadOwnedItemChronicle(Selected->Item.ItemId,ItemChronicle,ChronicleError) && !ItemChronicle.IsEmpty())
    {
        AddMessage(Body,TEXT("RECENT ITEM HISTORY"),18,InventorySilver);
        for (const auto& Row:ItemChronicle) AddMessage(Body,Row,15,InventoryMuted);
    }
    if (!Selected->Modifiers.IsEmpty())
        AddMessage(Body, FString::Printf(TEXT("Stored modifiers: %d"), Selected->Modifiers.Num()), 15, InventoryMuted);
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
        else if (!Error.IsEmpty()) AddMessage(Body, EquipmentSlot.DisplayName + TEXT(": ") + Error, 15, InventoryMuted);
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
    if (Action == TEXT("inventory/confirm") || Action == TEXT("inventory/object/confirm") ||
        Action == TEXT("inventory/storage/confirm")) return;
    if (EquipmentConfirm || ObjectConfirm || StorageConfirm)
    {
        const auto& Request = StorageConfirm ? PendingStorageRequestId :
            EquipmentConfirm ? PendingEquipmentRequestId : PendingObjectRequestId;
        const FString Prefix = StorageConfirm ? TEXT("inventory/storage/confirm/") :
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
    else if (Action == TEXT("inventory/close")) ResetInventoryUi();
    else if (!bInventoryOpen || !Session.IsBoundToStoredRuler())
        Error = TEXT("Open this Ruler's inventory before reviewing equipment.");
    else if (Action == TEXT("inventory/targets"))
    {
        ClearInventoryReview();
        bInventoryTargetPicker = !bInventoryTargetPicker;
    }
    else if (Action.StartsWith(TEXT("inventory/target/")))
    {
        ClearInventoryReview();
        FString IdentityIndex, CopyIndex;
        int32 I = INDEX_NONE, J = INDEX_NONE;
        if (Action.Mid(17).Split(TEXT("/"), &IdentityIndex, &CopyIndex) &&
            LexTryParseString(I, *IdentityIndex) && LexTryParseString(J, *CopyIndex) &&
            Session.OwnedRoster.IsValidIndex(I) && Session.OwnedRoster[I].Manifestations.IsValidIndex(J))
        {
            const FOGContentId Identity = Session.OwnedRoster[I].IdentityId;
            const FOGEntityId Copy = Session.OwnedRoster[I].Manifestations[J].ManifestationId;
            if (Session.SelectOwnedManifestation(Identity, Copy, Error))
            {
                Session.Navigate(EOGRulerPrimaryDestination::Home, Error);
                bInventoryTargetPicker = false;
                SynchronizeInventoryContext(&Session);
            }
        }
        else Error = TEXT("The owned character picker changed. Open it again.");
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
            InventoryRefreshWarning=Error; Error.Reset();
            InventoryFeedback=Review.DisplayName.ToString()+TEXT(" completed.");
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
            InventoryRefreshWarning = Error;
            Error.Reset();
            InventoryFeedback = Review.bUnequip ? TEXT("Unequip saved. The item remains owned.") :
                TEXT("Equipment change saved for the selected owned copy.");
        }
    }
    else Error = TEXT("Unrecognized inventory action.");
    if (!Error.IsEmpty())
    {
        ClearInventoryReview();
        InventoryFeedback = Error;
        bInventoryFeedbackError = true;
        if (!bInventoryOpen) LastUiError = Error;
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
    ObjectActionCounterpartyId=Counterparty;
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
                AddMessage(Parent,Dimension.ToString()+TEXT("  ")+FText::AsNumber(Fresh.Before.FindRef(Dimension)).ToString()+
                    TEXT(" → ")+FText::AsNumber(Fresh.After.FindRef(Dimension)).ToString()+TEXT(" / ")+Maximum,16,InventoryText);
            }
            AddAction(Parent,TEXT("CONFIRM MOVE"),TEXT("inventory/storage/confirm/")+PendingStorageRequestId.ToString());
            AddAction(Parent,TEXT("CANCEL"),TEXT("inventory/cancel"));
            return;
        }
        ClearInventoryReview();
        AddMessage(Parent,Error.IsEmpty()?FString(TEXT("Storage changed. Review the move again.")):Error,16,InventoryWarning);
    }
    TArray<FOGInventoryStorageMove> Options;
    if (!Session.ReadOwnedStorage(SelectedItem,Options,Error))
    { if (!Error.IsEmpty()) AddMessage(Parent,Error,16,InventoryWarning); return; }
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
    AddMessage(Parent,ObjectActionCounterpartyId.IsValid()?TEXT("AVAILABLE OFFERS"):TEXT("CRAFT / USE / REPAIR / ENHANCE"),20,InventorySilver);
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
                const auto Grade=[](const FOGContentId& Id){return Id.IsEmpty()?FString(TEXT("Unranked")):Id.ToString();};
                AddMessage(Parent,InventoryCopyLabel(&Session,Fresh.Context.PracticingManifestationId)+TEXT(" / ")+
                    Fresh.PracticeToolName.ToString()+TEXT(" practice"),17,InventorySuccess);
                if (Fresh.PracticeBefore.GradeId!=Fresh.PracticeAfter.GradeId)
                    AddMessage(Parent,Grade(Fresh.PracticeBefore.GradeId)+TEXT(" → ")+Grade(Fresh.PracticeAfter.GradeId),
                        17,InventorySuccess);
                else AddMessage(Parent,Grade(Fresh.PracticeAfter.GradeId)+TEXT(" / practice advances"),16,InventoryText);
            }
            if (Fresh.bEnhancesSubject)
            {
                const auto Grade=[](const FOGContentId& Id){return Id.IsEmpty()?FString(TEXT("Ungraded")):Id.ToString();};
                AddMessage(Parent,TEXT("Item Rank  ")+Grade(Fresh.SubjectBefore.CurrentRankId)+TEXT(" → ")+
                    Grade(Fresh.EnhancedRankId),17,InventorySuccess);
                AddMessage(Parent,TEXT("Item Quality  ")+Grade(Fresh.SubjectBefore.QualityId)+TEXT(" → ")+
                    Grade(Fresh.EnhancedQualityId),17,InventorySuccess);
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
    { AddMessage(Parent,Error,16,InventoryWarning); return; }
    Actions.RemoveAll([&](const auto& Action)
        { return !HasCurrentWorldObjectOffer(Action.ActionId) || !HasCurrentWorldOfferQuote(Action); });
    if (Actions.IsEmpty()) AddMessage(Parent,TEXT("No actions are available for the current selection."),16,InventoryMuted);
    for (const auto& Action:Actions)
    {
        if (Action.bCanApply) AddAction(Parent,Action.DisplayName.ToString(),TEXT("inventory/object/review/")+Action.ActionId.ToString());
        else AddMessage(Parent,Action.DisplayName.ToString()+TEXT(" — ")+FString::Join(Action.MissingRequirements,TEXT(" ")),16,InventoryMuted);
    }
}
