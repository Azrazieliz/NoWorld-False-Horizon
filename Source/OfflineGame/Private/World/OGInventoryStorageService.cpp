#include "World/OGInventoryStorageService.h"

#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Objects/OGObjectActionDefinition.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGPhysicalItemStack.h"
#include "World/OGSovereigntyService.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
const FName StorageMoveEvent(TEXT("inventory.storage_moved"));

const UOGInventoryStorageDefinition* ResolveStorage(const FOGInventoryContainerRecord& Row)
{
    const auto* Library=UOGDefinitionLibrary::Get();
    const auto* Definition=Library?Cast<UOGInventoryStorageDefinition>(
        Library->Resolve(TEXT("inventory_storage"),Row.ContainerTypeId)):nullptr;
    FString Error;
    return Definition && Definition->ValidateDefinition(Error)?Definition:nullptr;
}

bool ReadOwnedItem(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGEntityId& ItemId,
    FOGItemInstanceRecord& Item,FString& Error,TOptional<int64> AsOfWorldTick)
{
    bool Found=false; FName Kind; FString Json; int64 Revision=0;
    if (!Ruler.IsValid() || !ItemId.IsValid() || !Store.TryReadEntity(Ruler,Found,Kind,Json,Revision,Error) ||
        !Found || Kind!=TEXT("ruler") || Json.Contains(TEXT("\"diagnosticFixture\"")) ||
        !Store.TryReadItemInstance(ItemId,Found,Item,Error) || !Found || !Item.OwnerEntityId.IsValid())
    { if (Error.IsEmpty()) Error=TEXT("Storage requires a stored Ruler and owned item."); return false; }
    if (Item.OwnerEntityId==Ruler) return true;
    FOGCharacterManifestationRecord Owner;
    if (!Store.TryReadCharacterManifestation(Item.OwnerEntityId,Found,Owner,Error)) return false;
    bool Commandable=false;
    if (Found && !FOGSovereigntyService(Store).CanCommandManifestation(Ruler,Item.OwnerEntityId,
        AsOfWorldTick.IsSet()?AsOfWorldTick.GetValue():MAX_int64,NAME_None,Commandable,Error)) return false;
    if (Found && Owner.ManifestationId==Item.OwnerEntityId && Commandable &&
        Owner.IsLiveLifecycle() && Owner.AcquisitionWorldTick>=0 &&
        (!AsOfWorldTick.IsSet() || Owner.AcquisitionWorldTick<=AsOfWorldTick.GetValue())) return true;
    Error=TEXT("Only the Ruler's inventory and active owned characters may use this storage."); return false;
}

bool IsEquipped(IOGWorldStore& Store,const FOGItemInstanceRecord& Item,bool& Equipped,FString& Error)
{
    FOGEquipmentBindingRecord Binding;
    return Store.TryReadEquipmentBindingByItem(Item.ItemId,Equipped,Binding,Error);
}

bool AddBurden(const FOGStorageItemFootprint& Footprint,int64 Amount,TMap<FName,int64>& Used)
{
    for (const auto& Measure:Footprint.Burden)
    {
        auto& Total=Used.FindOrAdd(Measure.Key);
        if (Measure.Value>(MAX_int64-Total)/Amount) return false;
        Total+=Measure.Value*Amount;
    }
    return true;
}

FString StorageToken(const FOGInventoryStorageMove& View)
{
    FString Quote=View.RulerId.ToString()+TEXT("|")+View.ItemId.ToString()+TEXT("|")+
        View.OwnerId.ToString()+TEXT("|")+View.From.ToString()+TEXT("|")+View.Destination.ToString()+TEXT("|")+
        LexToString(View.Amount);
    TArray<FName> Dimensions; View.Capacity.GetKeys(Dimensions);
    Dimensions.Sort([](FName A,FName B){return A.LexicalLess(B);});
    for (FName Dimension:Dimensions)
    {
        const auto Name=Dimension.ToString();
        Quote+=TEXT("|")+LexToString(Name.Len())+TEXT(":")+Name+TEXT("|")+
            LexToString(View.Before.FindRef(Dimension))+TEXT("|")+LexToString(View.After.FindRef(Dimension))+
            TEXT("|")+LexToString(View.Capacity.FindChecked(Dimension));
    }
    return FMD5::HashAnsiString(*Quote);
}
}

bool UOGInventoryStorageDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("inventory_storage") || DisplayName.IsEmpty() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        Capacity.IsEmpty() || ItemFootprints.IsEmpty())
    { Error=TEXT("Storage needs a source, named dimensions and admitted item footprints."); return false; }
    for (const auto& Limit:Capacity)
        if (Limit.Key.IsNone() || Limit.Value < -1)
        { Error=TEXT("Storage dimensions need exact nonnegative or unlimited capacities."); return false; }
    TSet<FOGContentId> Seen;
    for (const auto& Item:ItemFootprints)
    {
        if (!Item.ItemDefinitionId.IsValid() || Seen.Contains(Item.ItemDefinitionId) || Item.Burden.Num()!=Capacity.Num())
        { Error=TEXT("A storage footprint must cover every authored dimension exactly once."); return false; }
        for (const auto& Measure:Item.Burden)
            if (!Capacity.Contains(Measure.Key) || Measure.Value<0)
            { Error=TEXT("Storage burden is outside its authored dimensions."); return false; }
        Seen.Add(Item.ItemDefinitionId);
    }
    return true;
}

const FOGStorageItemFootprint* UOGInventoryStorageDefinition::FindFootprint(const FOGContentId& Item) const
{
    return ItemFootprints.FindByPredicate([&](const auto& Row){return Row.ItemDefinitionId==Item;});
}

bool FOGInventoryStorageService::ReadDestinations(const FOGEntityId& Ruler,const FOGEntityId& Item,
    TArray<FOGInventoryStorageMove>& Out,FString& Error,TOptional<int64> AsOfWorldTick) const
{
    Error.Reset(); Out.Reset();
    FOGItemInstanceRecord Owned;
    if (!ReadOwnedItem(Store,Ruler,Item,Owned,Error,AsOfWorldTick)) return false;
    TArray<FOGInventoryContainerRecord> Containers;
    if (!Store.ListInventoryContainersByOwner(Owned.OwnerEntityId,Containers,Error)) return false;
    TArray<FOGInventoryStorageMove> Options;
    for (const auto& Container:Containers)
    {
        FOGInventoryStorageMove Option;
        if (!Review(Ruler,Item,Container.ContainerId,Option,Error,AsOfWorldTick)) return false;
        Options.Add(MoveTemp(Option));
    }
    Out=MoveTemp(Options);
    return true;
}

bool FOGInventoryStorageService::Review(const FOGEntityId& Ruler,const FOGEntityId& ItemId,
    const FOGEntityId& Destination,FOGInventoryStorageMove& Out,FString& Error,TOptional<int64> AsOfWorldTick) const
{
    return ReviewPlacement(Ruler, ItemId, Destination, 1, Out, Error, AsOfWorldTick);
}

bool FOGInventoryStorageService::ReviewPlacement(const FOGEntityId& Ruler, const FOGEntityId& ItemId,
    const FOGEntityId& Destination, int32 UnstowedAmount, FOGInventoryStorageMove& Out, FString& Error,
    TOptional<int64> AsOfWorldTick, bool* bAwaitingHistory) const
{
    Error.Reset(); Out=FOGInventoryStorageMove();
    if (bAwaitingHistory) *bAwaitingHistory=false;
    Out.Amount = UnstowedAmount;
    FOGItemInstanceRecord Item;
    if (!ReadOwnedItem(Store,Ruler,ItemId,Item,Error,AsOfWorldTick)) return false;
    FOGInventoryContainerRecord Container; bool Found=false;
    if (!Store.TryReadInventoryContainer(Destination,Found,Container,Error)) return false;
    if (!Found || Container.OwnerEntityId!=Item.OwnerEntityId)
    { Error=TEXT("The item and destination must belong to the same stored owner."); return false; }
    Out.RulerId=Ruler; Out.ItemId=ItemId; Out.OwnerId=Item.OwnerEntityId; Out.Destination=Destination;
    const auto* Definition=ResolveStorage(Container);
    Out.DestinationName=Definition?Definition->DisplayName.ToString():Container.ContainerTypeId.ToString();
    if (AsOfWorldTick.IsSet())
    {
        bool bAvailable=false;
        if (!FOGPhysicalItemStack::ReadAvailableAt(Item,AsOfWorldTick.GetValue(),bAvailable,Error)) return false;
        if (!bAvailable)
        {
            if (bAwaitingHistory) *bAwaitingHistory=true;
            Out.Reason=TEXT("This item cannot prove its stock and custody at this World tick.");
            return true;
        }
    }

    TArray<FOGContainerContentRecord> Locations;
    if (!Store.ListContainerPlacementsForItem(ItemId,Locations,Error)) return false;
    if (Locations.Num()>1)
    { Error=TEXT("This item has conflicting stored locations."); return false; }
    if (!Locations.IsEmpty())
    {
        FOGInventoryContainerRecord Current;
        if (!Store.TryReadInventoryContainer(Locations[0].ContainerId,Found,Current,Error)) return false;
        if (!Found || Current.OwnerEntityId!=Item.OwnerEntityId)
        { Error=TEXT("This item's stored location has a different owner."); return false; }
        Out.From=Current.ContainerId; Out.Amount=Locations[0].Amount;
        const auto* CurrentDefinition=ResolveStorage(Current);
        Out.FromName=CurrentDefinition?CurrentDefinition->DisplayName.ToString():Current.ContainerTypeId.ToString();
    }
    if (Out.From==Destination) { Out.Reason=TEXT("Current location"); return true; }
    if (!Definition)
    { Out.Reason=TEXT("This storage type's capacity rules are unavailable."); return true; }
    const auto* ItemFootprint=Definition->FindFootprint(Item.DefinitionId);
    if (!ItemFootprint)
    { Out.Reason=TEXT("This storage type does not admit the selected item."); return true; }
    bool Equipped=false;
    if (!IsEquipped(Store,Item,Equipped,Error)) return false;
    if (Equipped) { Out.Reason=TEXT("Unequip this item before moving it."); return true; }

    Out.Capacity=Definition->Capacity;
    TSharedPtr<FJsonObject> CapacityState;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Container.CapacityStateJson),CapacityState) || !CapacityState)
    { Out.Reason=TEXT("This compartment's saved capacity is invalid."); return true; }
    if (CapacityState->HasField(TEXT("limits_exact")))
    {
        const TSharedPtr<FJsonObject>* Limits=nullptr;
        if (!CapacityState->TryGetObjectField(TEXT("limits_exact"),Limits) || !Limits || !Limits->IsValid())
        { Out.Reason=TEXT("This compartment's saved capacity limits are invalid."); return true; }
        for (const auto& Limit:(*Limits)->Values)
        {
            auto* Value=Out.Capacity.Find(FName(*Limit.Key));
            FString Encoded; int64 Parsed=0;
            if (!Value || !Limit.Value || !Limit.Value->TryGetString(Encoded) ||
                !LexTryParseString(Parsed,*Encoded) || Encoded!=LexToString(Parsed) || Parsed < -1)
            { Out.Reason=TEXT("A saved capacity limit does not match the installed storage type."); return true; }
            *Value=Parsed;
        }
    }
    TArray<FOGContainerContentRecord> Contents;
    if (!Store.ListContainerContents(Destination,Contents,Error)) return false;
    for (const auto& Row:Contents)
    {
        FOGItemInstanceRecord Stored;
        if (!Store.TryReadItemInstance(Row.ItemId,Found,Stored,Error)) return false;
        if (Found && AsOfWorldTick.IsSet())
        {
            bool bAvailable=false;
            if (!FOGPhysicalItemStack::ReadAvailableAt(Stored,AsOfWorldTick.GetValue(),bAvailable,Error)) return false;
            if (!bAvailable)
            {
                if (bAwaitingHistory) *bAwaitingHistory=true;
                Out.Reason=TEXT("This compartment's current contents cannot prove capacity at this World tick.");
                return true;
            }
        }
        const auto* Footprint=Found && Stored.OwnerEntityId==Item.OwnerEntityId
            ? Definition->FindFootprint(Stored.DefinitionId) : nullptr;
        if (!Footprint || !AddBurden(*Footprint,Row.Amount,Out.Before))
        { Out.Reason=TEXT("Stored contents cannot be measured with the installed capacity rules."); return true; }
    }
    Out.After=Out.Before;
    if (!AddBurden(*ItemFootprint,Out.Amount,Out.After))
    { Out.Reason=TEXT("This stack exceeds measurable storage capacity."); return true; }
    for (const auto& Limit:Out.Capacity)
        if (Limit.Value>=0 && Out.After.FindRef(Limit.Key)>Limit.Value)
        { Out.Reason=TEXT("Insufficient capacity for ")+Limit.Key.ToString()+TEXT("."); return true; }
    Out.bCanMove=true; Out.ConfirmationToken=StorageToken(Out);
    return true;
}

bool FOGInventoryStorageService::CheckHarvestItemOrigin(IOGWorldStore& Store, const FOGWorldEvent& Event,
    const FJsonObject& Receipt, const FOGContentId& Definition, FString& Error)
{
    const bool bTyped=Receipt.HasField(TEXT("harvest_stock_origin"));
    FString Schema, ItemText;
    FGuid Guid;
    if ((bTyped && (!Receipt.TryGetStringField(TEXT("harvest_stock_origin"),Schema) || Schema!=TEXT("v1"))) ||
        !Receipt.TryGetStringField(TEXT("item_id"),ItemText) || !FGuid::Parse(ItemText,Guid) || !Guid.IsValid())
        return false;
    bool Found=false;
    FOGItemInstanceRecord Item;
    const FOGEntityId ItemId(Guid);
    if (!Store.TryReadItemInstance(ItemId,Found,Item,Error)) return false;
    if (!Found) return !bTyped; // Retain already-issued historical receipt shapes.
    TSharedPtr<FJsonObject> History;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Item.HistoryStateJson),History) || !History)
        return false;
    if (!History->HasField(TEXT("origin_harvest_event_id"))) return !bTyped;
    FString Origin;
    return Item.ItemId==ItemId && Item.DefinitionId==Definition && Item.CreatedWorldTick==Event.WorldTick &&
        History->TryGetStringField(TEXT("origin_harvest_event_id"),Origin) && Origin==Event.EventId.ToString();
}

bool FOGInventoryStorageService::AcquireStowedItem(const FOGEntityId& Ruler, const FOGEntityId& Owner,
    const FOGContentId& ItemDefinition, const FOGContentId& ContainerType, int32 Units,
    int64 WorldTick, const FOGEntityId& OriginReceiptId, FOGEntityId& OutItem, FOGEntityId& OutCompartment, FString& Error, bool* bCompartmentBlocked)
{
    if (bCompartmentBlocked) *bCompartmentBlocked = false;
    OutItem = FOGEntityId();
    OutCompartment = FOGEntityId();
    if (!Store.IsWriteTransactionActive() || !Ruler.IsValid() || !Owner.IsValid() || !ItemDefinition.IsValid() ||
        !ContainerType.IsValid() || !OriginReceiptId.IsValid() || Units <= 0 || WorldTick < 0)
    {
        Error = TEXT("Physical acquisition requires its current transaction, exact compartment, item and quantity.");
        return false;
    }

    // Current capacity alone is not collection authority: the exact
    // receiving body must already belong to this Ruler at the acquisition.
    if (Owner!=Ruler)
    {
        bool Found=false;
        FOGCharacterManifestationRecord Recipient;
        if (!Store.TryReadCharacterManifestation(Owner,Found,Recipient,Error)) return false;
        bool Commandable=false;
        if (!FOGSovereigntyService(Store).CanCommandManifestation(Ruler,Owner,WorldTick,NAME_None,Commandable,Error)) return false;
        if (!Found || Recipient.ManifestationId!=Owner || !Commandable ||
            !Recipient.IsLiveLifecycle() || Recipient.AcquisitionWorldTick<0 ||
            Recipient.AcquisitionWorldTick>WorldTick)
        {
            Error=TEXT("Physical acquisition requires the exact active recipient already acquired at this tick.");
            return false;
        }
    }

    TArray<FOGInventoryContainerRecord> Containers;
    if (!Store.ListInventoryContainersByOwner(Owner, Containers, Error)) return false;
    Containers.RemoveAll([&](const auto& Container) { return Container.ContainerTypeId != ContainerType; });
    if (Containers.IsEmpty())
    {
        if (bCompartmentBlocked) *bCompartmentBlocked = true;
        Error = TEXT("The character needs the required compartment.");
        return false;
    }
    Containers.Sort([](const auto& A, const auto& B) { return A.ContainerId.ToString() < B.ContainerId.ToString(); });

    if (!Store.BeginTransaction(Error)) return false;
    auto Rollback = [&]()
    {
        FString Ignored;
        Store.RollbackTransaction(Ignored);
        return false;
    };

    FOGItemInstanceRecord Item;
    Item.ItemId=FOGEntityId::NewId();
    Item.DefinitionId=ItemDefinition; Item.OwnerEntityId=Owner;
    const FOGEntityId ItemId=Item.ItemId;
    const auto* Library=UOGDefinitionLibrary::Get();
    const auto* ObjectAsset=Library?Library->Resolve(TEXT("object"),ItemDefinition):nullptr;
    if (ObjectAsset)
    {
        const auto* Archetype=Cast<UOGObjectDefinition>(ObjectAsset);
        if (!Archetype || Archetype->DefinitionId!=ItemDefinition || !Archetype->ValidateDefinition(Error))
        {
            if (Error.IsEmpty()) Error=TEXT("The acquired item's installed object definition is invalid.");
            return Rollback();
        }
        Item.CurrentRankId=Archetype->InitialRankId; Item.QualityId=Archetype->InitialQualityId;
        Item.DurabilityStateJson=Archetype->InitialDurabilityJson;
        Item.EvolutionStateJson=Archetype->InitialEvolutionJson;
    }
    // Footprint-only materials retain the record's ungraded defaults.
    // The true direct harvest or Dispatch settlement is written by the
    // caller in the outer transaction together with these acquired units.
    Item.HistoryStateJson.Reset();
    auto History=MakeShared<FJsonObject>();
    History->SetStringField(TEXT("origin"),TEXT("created"));
    History->SetStringField(TEXT("origin_harvest_event_id"),OriginReceiptId.ToString());
    if (!FJsonSerializer::Serialize(History,TJsonWriterFactory<>::Create(&Item.HistoryStateJson)) ||
        !Store.UpsertItemInstance(Item,WorldTick,Error)) return Rollback();
    bool bAnyAwaitingHistory=false;
    for (const auto& Container : Containers)
    {
        FOGInventoryStorageMove Review;
        bool bAwaitingHistory=false;
        if (!ReviewPlacement(Ruler, ItemId, Container.ContainerId, Units, Review, Error, WorldTick, &bAwaitingHistory))
            return Rollback();
        bAnyAwaitingHistory |= bAwaitingHistory;
        if (!Review.bCanMove) continue;
        FOGContainerContentRecord Placement;
        Placement.ContainerId = Container.ContainerId;
        Placement.ItemId = ItemId;
        Placement.Amount = Units;
        if (!Store.UpsertContainerContent(Placement, Error) || !Store.CommitTransaction(Error)) return Rollback();
        OutItem = ItemId;
        OutCompartment = Container.ContainerId;
        return true;
    }

    if (!Store.RollbackTransaction(Error)) return false;
    if (bAnyAwaitingHistory)
    {
        // Unproved historical capacity is not proof of a genuine full
        // compartment and must not permanently settle an unsuccessful payout.
        Error = TEXT("The required compartments cannot prove capacity at the acquisition tick.");
        return false;
    }
    if (bCompartmentBlocked) *bCompartmentBlocked = true;
    Error = TEXT("The required compartments cannot hold the harvested items.");
    return false;
}

bool FOGInventoryStorageService::Move(const FOGInventoryStorageMove& Reviewed,
    const FOGEntityId& Request,int64 Tick,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || !Request.IsValid() || Tick<0 || Reviewed.ConfirmationToken.IsEmpty())
    { Error=TEXT("Storage move requires a current review and request."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    auto Rollback=[&](){FString Ignored; Store.RollbackTransaction(Ignored); return false;};
    FOGWorldEvent Previous; bool Found=false;
    if (!Store.TryReadWorldEvent(Request,Found,Previous,Error)) return Rollback();
    if (Found)
    {
        TSharedPtr<FJsonObject> Receipt; FString Token,Item,Destination,Owner,From,Amount;
        const FString ExpectedFrom=Reviewed.From.IsValid()?Reviewed.From.ToString():FString();
        if (Previous.EventId!=Request || Previous.EventType!=StorageMoveEvent ||
            Previous.PrimaryEntity!=Reviewed.RulerId || Previous.WorldTick<0 || Previous.WorldTick>Tick ||
            !Previous.RelatedEntities.Contains(Reviewed.ItemId) ||
            !Previous.RelatedEntities.Contains(Reviewed.Destination) ||
            (Reviewed.From.IsValid() && !Previous.RelatedEntities.Contains(Reviewed.From)) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Previous.PayloadJson),Receipt) || !Receipt ||
            !Receipt->TryGetStringField(TEXT("confirmation_token"),Token) || Token!=Reviewed.ConfirmationToken ||
            !Receipt->TryGetStringField(TEXT("item_id"),Item) || Item!=Reviewed.ItemId.ToString() ||
            !Receipt->TryGetStringField(TEXT("destination_id"),Destination) || Destination!=Reviewed.Destination.ToString() ||
            !Receipt->TryGetStringField(TEXT("owner_id"),Owner) || Owner!=Reviewed.OwnerId.ToString() ||
            !Receipt->TryGetStringField(TEXT("from_id"),From) || From!=ExpectedFrom ||
            !Receipt->TryGetStringField(TEXT("amount_exact"),Amount) || Amount!=LexToString(Reviewed.Amount))
        { Error=TEXT("Request ID belongs to a different storage move."); return Rollback(); }
        if (!Store.CommitTransaction(Error)) return Rollback();
        return true;
    }
    FOGInventoryStorageMove Fresh;
    if (!Review(Reviewed.RulerId,Reviewed.ItemId,Reviewed.Destination,Fresh,Error,Tick)) return Rollback();
    if (!Fresh.bCanMove || Fresh.ConfirmationToken!=Reviewed.ConfirmationToken)
    { Error=Fresh.Reason.IsEmpty()?TEXT("Storage or the item changed. Review it again."):Fresh.Reason; return Rollback(); }
    FOGItemInstanceRecord Item;
    bool Available=false;
    if (!ReadOwnedItem(Store,Fresh.RulerId,Fresh.ItemId,Item,Error,TOptional<int64>(Tick)) ||
        !FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error)) return Rollback();
    if (!Available)
    { Error=TEXT("This storage move precedes the item's current physical history."); return Rollback(); }
    TSharedPtr<FJsonObject> History;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Item.HistoryStateJson),History) || !History)
    { Error=TEXT("The item's saved provenance is invalid."); return Rollback(); }
    History->SetStringField(FOGPhysicalItemStack::MutationTickField,LexToString(Tick));
    History->SetStringField(TEXT("last_storage_move_event"),Request.ToString());
    Item.HistoryStateJson.Reset();
    if (!FJsonSerializer::Serialize(History.ToSharedRef(),TJsonWriterFactory<>::Create(&Item.HistoryStateJson)))
    { Error=TEXT("Cannot write the physical storage provenance."); return Rollback(); }
    FOGContainerContentRecord Placement;
    Placement.ContainerId=Fresh.Destination; Placement.ItemId=Fresh.ItemId; Placement.Amount=Fresh.Amount;
    if (!Store.DeleteContainerContentsForItem(Fresh.ItemId,Error) || !Store.UpsertContainerContent(Placement,Error) ||
        !Store.UpsertItemInstance(Item,Tick,Error)) return Rollback();

    auto Receipt=MakeShared<FJsonObject>();
    Receipt->SetStringField(TEXT("item_id"),Fresh.ItemId.ToString());
    Receipt->SetStringField(TEXT("owner_id"),Fresh.OwnerId.ToString());
    Receipt->SetStringField(TEXT("from_id"),Fresh.From.IsValid()?Fresh.From.ToString():FString());
    Receipt->SetStringField(TEXT("destination_id"),Fresh.Destination.ToString());
    Receipt->SetStringField(TEXT("amount_exact"),LexToString(Fresh.Amount));
    Receipt->SetStringField(TEXT("confirmation_token"),Fresh.ConfirmationToken);
    FOGWorldEvent Event; Event.EventId=Request; Event.EventType=StorageMoveEvent; Event.WorldTick=Tick;
    Event.PrimaryEntity=Fresh.RulerId; Event.RelatedEntities={Fresh.ItemId,Fresh.Destination};
    if (Fresh.From.IsValid()) Event.RelatedEntities.AddUnique(Fresh.From);
    if (!FJsonSerializer::Serialize(Receipt,TJsonWriterFactory<>::Create(&Event.PayloadJson)) ||
        !Store.AppendWorldEvent(Event,Error) || !Store.CommitTransaction(Error)) return Rollback();
    return true;
}
