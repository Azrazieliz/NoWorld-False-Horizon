#include "World/OGPhysicalItemStack.h"
#include "Objects/OGObjectActionService.h"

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

bool FOGPhysicalItemStack::ReadCustodyAvailability(const IOGWorldStore& Store,const FOGItemInstanceRecord& Item,
    bool& bAvailable,FString& Reason,FString& Error,const FOGEntityId& ExecutingProject,const FOGEntityId& ExecutingShipment)
{
    bAvailable=false; Reason.Reset();
    if (!Item.OwnerEntityId.IsValid()) { Reason=TEXT("The physical item has been consumed or has no current custodian."); return true; }
    bool Reserved=false;
    if (!FOGObjectActionService::ReadWorkReservation(Store,Item.ItemId,ExecutingProject,Reserved,Error)) return false;
    if (Reserved) { Reason=TEXT("The physical item is retained by an active production Project."); return true; }
    bool Found=false; FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Item.OwnerEntityId,Found,Kind,State,Revision,Error)) return false;
    if (!Found) { Reason=TEXT("The physical item's canonical custodian is unavailable."); return true; }
    if (Kind==TEXT("object_work_escrow"))
    {
        TSharedPtr<FJsonObject> Escrow; FString ProjectText;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(State),Escrow) || !Escrow ||
            !Escrow->TryGetStringField(TEXT("project_id"),ProjectText))
        { Error=TEXT("The physical production escrow has no exact Project provenance."); return false; }
        if (!ExecutingProject.IsValid() || ProjectText!=ExecutingProject.ToString())
        { Reason=TEXT("The physical item is held by its production Project."); return true; }
        FOGProjectRecord Project; TSharedPtr<FJsonObject> Root; const TSharedPtr<FJsonObject>* Work=nullptr;
        if (!Store.TryReadProject(ExecutingProject,Found,Project,Error)) return false;
        if (!Found || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Project.PayloadJson),Root) || !Root ||
            !Root->TryGetObjectField(TEXT("object_action_execution"),Work))
        { Error=TEXT("Physical escrow release requires its actual object-production Project."); return false; }
        const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
        if (!(*Work)->TryGetArrayField(TEXT("escrow_items"),Items))
        { Error=TEXT("The production Project has no retained physical escrow ledger."); return false; }
        for (const auto& Value:*Items)
        {
            const auto Row=Value->AsObject(); FString ItemId,EscrowId;
            if (Row && Row->TryGetStringField(TEXT("item_id"),ItemId) && ItemId==Item.ItemId.ToString() &&
                Row->TryGetStringField(TEXT("escrow_id"),EscrowId) && EscrowId==Item.OwnerEntityId.ToString())
            { bAvailable=true; return true; }
        }
        Reason=TEXT("The Project does not retain this physical escrow item."); return true;
    }
    if (Kind==TEXT("logistics_shipment"))
    {
        if (!ExecutingShipment.IsValid() || ExecutingShipment!=Item.OwnerEntityId)
        { Reason=TEXT("The physical item is in the custody of its transport shipment."); return true; }
        TSharedPtr<FJsonObject> Shipment; const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(State),Shipment) || !Shipment ||
            !Shipment->TryGetArrayField(TEXT("physical_item_ids"),Items))
        { Error=TEXT("Transport custody has no actual retained physical cargo ledger."); return false; }
        for (const auto& Value:*Items)
            if (Value->Type==EJson::String && Value->AsString()==Item.ItemId.ToString()) { bAvailable=true; return true; }
        Reason=TEXT("The shipment does not retain this physical cargo item."); return true;
    }
    bAvailable=true; return true;
}

bool FOGPhysicalItemStack::Take(IOGWorldStore& Store, const FOGItemInstanceRecord& Item,
    const FOGEntityId& Recipient, int32 Units, const FOGEntityId& EventId, int64 Tick,
    TArray<FOGEntityId>& Received, FString& Error, const TCHAR* TransferHistoryKey,const FOGEntityId& ExecutingProject,
    const FOGEntityId& ExecutingShipment)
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
    FString CustodyReason;
    if (!ReadCustodyAvailability(Store,Current,bAvailable,CustodyReason,Error,ExecutingProject,ExecutingShipment)) return false;
    if (!bAvailable) { Error=MoveTemp(CustodyReason); return false; }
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
