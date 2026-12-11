#include "World/OGPhysicalItemStack.h"

#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Persistence/OGWorldStore.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

bool FOGPhysicalItemStack::Read(IOGWorldStore& Store, const FOGItemInstanceRecord& Item,
    FOGContainerContentRecord& Placement, FString& Error)
{
    Placement = FOGContainerContentRecord();
    Placement.ItemId = Item.ItemId;
    TArray<FOGContainerContentRecord> Locations;
    if (!Store.ListContainerPlacementsForItem(Item.ItemId, Locations, Error)) return false;
    if (Locations.IsEmpty()) return true;
    if (Locations.Num() != 1 || Locations[0].Amount <= 0)
    {
        Error = TEXT("The item has conflicting physical storage records.");
        return false;
    }
    bool Found = false;
    FOGInventoryContainerRecord Container;
    if (!Store.TryReadInventoryContainer(Locations[0].ContainerId, Found, Container, Error)) return false;
    if (!Found || Container.OwnerEntityId != Item.OwnerEntityId)
    {
        Error = TEXT("The stored item and its compartment have different owners.");
        return false;
    }
    Placement = Locations[0];
    return true;
}

bool FOGPhysicalItemStack::RequireExclusiveEquipmentClaim(const IOGWorldStore& Store,
    const FOGEquipmentBindingRecord& Binding,FString& Error)
{
    // A caller's per-slot observation does not detect a retained claim on
    // another body or in storage. Validate both without rewriting evidence.
    bool Found=false;
    FOGEquipmentBindingRecord ExactBinding;
    if (!Store.TryReadEquipmentBindingByItem(Binding.ItemId,Found,ExactBinding,Error)) return false;
    if (!Found || ExactBinding.ItemId!=Binding.ItemId || ExactBinding.WearerEntityId!=Binding.WearerEntityId ||
        ExactBinding.SlotId!=Binding.SlotId || ExactBinding.StateJson!=Binding.StateJson)
    { Error=TEXT("Canonical equipment has no single matching physical claim."); return false; }
    TArray<FOGContainerContentRecord> Stowed;
    if (!Store.ListContainerPlacementsForItem(Binding.ItemId,Stowed,Error)) return false;
    if (!Stowed.IsEmpty())
    { Error=TEXT("Canonical equipment also claims a stored physical location."); return false; }
    return true;
}

bool FOGPhysicalItemStack::ReadAvailableAt(
    const FOGItemInstanceRecord& Item, int64 Tick, bool& bAvailable, FString& Error)
{
    bAvailable = false;
    if (Item.CreatedWorldTick < 0 || Tick < 0)
    {
        Error = TEXT("Physical stock requires a valid creation and operation tick.");
        return false;
    }
    if (Item.CreatedWorldTick > Tick) return true;
    TSharedPtr<FJsonObject> History;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Item.HistoryStateJson), History) || !History.IsValid())
    {
        Error = TEXT("The item's saved provenance is invalid.");
        return false;
    }
    if (History->HasField(MutationTickField))
    {
        FString Exact;
        int64 Written = 0;
        if (!History->TryGetStringField(MutationTickField, Exact) ||
            !LexTryParseString(Written, *Exact) || Exact != LexToString(Written) || Written < Item.CreatedWorldTick)
        {
            Error = TEXT("The item's physical-stack mutation tick is not causal and exact.");
            return false;
        }
        if (Written > Tick) return true;
    }
    bAvailable = true;
    return true;
}

bool FOGPhysicalItemStack::Take(IOGWorldStore& Store, const FOGItemInstanceRecord& Item,
    const FOGEntityId& Recipient, int32 Units, const FOGEntityId& EventId, int64 Tick,
    TArray<FOGEntityId>& Received, FString& Error, const TCHAR* TransferHistoryKey)
{
    Received.Reset();
    if (!Store.IsWriteTransactionActive() || Units <= 0 || !EventId.IsValid() ||
        !Item.OwnerEntityId.IsValid() || Recipient == Item.OwnerEntityId || !TransferHistoryKey || !*TransferHistoryKey)
    {
        Error = TEXT("A physical item change needs a current transaction and distinct owners.");
        return false;
    }
    // Multiple requirements in one action may consume or transfer portions of
    // the same stack. Read the current transactional record, not the preview copy.
    bool Found = false;
    FOGItemInstanceRecord Current;
    if (!Store.TryReadItemInstance(Item.ItemId, Found, Current, Error)) return false;
    if (!Found || Current.OwnerEntityId != Item.OwnerEntityId || Current.DefinitionId != Item.DefinitionId)
    {
        Error = TEXT("The reserved item changed identity or owner during this action.");
        return false;
    }
    bool bAvailable = false;
    if (!ReadAvailableAt(Current, Tick, bAvailable, Error)) return false;
    if (!bAvailable)
    {
        Error = TEXT("The saved physical stock is from after this action.");
        return false;
    }
    bool Equipped=false; FOGEquipmentBindingRecord Binding;
    if (!Store.TryReadEquipmentBindingByItem(Current.ItemId,Equipped,Binding,Error)) return false;
    if (Equipped) { Error=TEXT("Unequip the physical item before consuming or exchanging it."); return false; }
    FOGContainerContentRecord Placement;
    if (!Read(Store, Current, Placement, Error)) return false;
    if (Placement.Amount < Units)
    {
        Error = TEXT("The physical stack has fewer units than the action requires.");
        return false;
    }
    TSharedPtr<FJsonObject> History;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Current.HistoryStateJson), History) || !History.IsValid())
    {
        Error = TEXT("The item's saved provenance is invalid.");
        return false;
    }
    const int64 Remaining = Placement.Amount - Units;
    const bool bTransfer = Recipient.IsValid();
    History->SetStringField(TransferHistoryKey, EventId.ToString());
    History->SetStringField(MutationTickField, LexToString(Tick));
    FOGItemInstanceRecord Source = Current;
    if (Remaining > 0)
    {
        Placement.Amount = Remaining;
        if (!Store.UpsertContainerContent(Placement, Error)) return false;
    }
    else
    {
        Source.OwnerEntityId = Recipient;
        if (!bTransfer) History->SetStringField(TEXT("consumed_by_object_action_event"), EventId.ToString());
        if (!Store.DeleteContainerContentsForItem(Item.ItemId, Error)) return false;
        if (bTransfer) Received.Add(Item.ItemId);
    }
    if (!FJsonSerializer::Serialize(History.ToSharedRef(), TJsonWriterFactory<>::Create(&Source.HistoryStateJson)) ||
        !Store.UpsertItemInstance(Source, Tick, Error)) return false;

    // Unstowed stock has one identity per unit. Preserve the aggregate's identity on its last unit.
    if (!bTransfer || Received.Num() == Units) return true;
    TArray<FOGItemModifierRecord> Modifiers;
    if (!Store.ListItemModifiers(Item.ItemId, Modifiers, Error)) return false;
    History->SetStringField(TEXT("split_from_item_id"), Item.ItemId.ToString());
    History->SetStringField(TEXT("split_event_id"), EventId.ToString());
    FOGItemInstanceRecord Split = Current;
    Split.OwnerEntityId = Recipient;
    if (!FJsonSerializer::Serialize(History.ToSharedRef(), TJsonWriterFactory<>::Create(&Split.HistoryStateJson))) return false;
    while (Received.Num() < Units)
    {
        Split.ItemId = FOGEntityId::NewId();
        if (!Store.UpsertItemInstance(Split, Tick, Error)) return false;
        for (auto Modifier : Modifiers)
        {
            Modifier.ItemId = Split.ItemId;
            if (!Store.UpsertItemModifier(Modifier, Error)) return false;
        }
        Received.Add(Split.ItemId);
    }
    return true;
}
