#include "World/OGOwnedEquipmentService.h"
#include "Objects/OGObjectActionService.h"
#include "Combat/OGCombatVitalityService.h"
#include "World/OGItemDurabilityState.h"
#include "World/OGInventoryStorageService.h"
#include "World/OGPhysicalItemStack.h"
#include "World/OGEquipmentGameplayService.h"
#include "World/OGEquipmentDevelopmentService.h"

#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Runtime/OGFoundationCharacterRuntime.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "World/OGInventoryEquipmentService.h"
#include "Progression/OGCharacterDevelopmentService.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Progression/OGCharacterVersionMechanics.h"

namespace
{
const FName OwnedEquipmentEvent(TEXT("equipment_changed"));
void EquipmentQuotePart(FString& Text, const FString& Part)
{
    Text += LexToString(Part.Len()) + TEXT(":") + Part;
}
void EquipmentItemQuote(FString& Text, const FOGItemInstanceRecord& I)
{
    for (const auto& Part : {I.ItemId.ToString(), I.OwnerEntityId.ToString(), I.DefinitionId.Value,
        I.CurrentRankId.Value, I.QualityId.Value, I.DurabilityStateJson, I.EvolutionStateJson, I.HistoryStateJson})
        EquipmentQuotePart(Text, Part);
}
bool EquipmentObject(const FString& Json, TSharedPtr<FJsonObject>& Out)
{
    return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Out) && Out.IsValid();
}
bool EquipmentUsable(const FOGItemInstanceRecord& Item)
{
    FOGItemDurabilityState State; FString Error;
    return FOGItemDurabilityState::Read(Item.DurabilityStateJson,State,Error) && State.IsUsable();
}
FOGFoundationCharacterContext EquipmentContext(const FOGCharacterManifestationRecord& M)
{
    FOGFoundationCharacterContext C;
    C.EntityId = M.ManifestationId;
    C.ManifestationId = M.ManifestationId;
    C.OwnerEntityId = M.OwningRulerId;
    return C;
}
bool AddEquipmentBonuses(FOGCombatStats& Stats, const TMap<FName, FOGLargeNumber>& Bonuses,
    FString& Error)
{
    FOGCombatStats Result = Stats;
    for (const auto& Bonus : Bonuses)
    {
        FOGLargeNumber* Large=Bonus.Key==TEXT("max_hp")?&Result.MaxHp:
            Bonus.Key==TEXT("attack")?&Result.Attack:Bonus.Key==TEXT("defense")?&Result.Defense:nullptr;
        if (Large)
        {
            FOGLargeNumber Sum;
            if (!FOGLargeNumber::TryAccumulate(*Large,Bonus.Value,Sum))
            { Error=TEXT("Equipment stat projection cannot retain the exact contribution."); return false; }
            *Large=MoveTemp(Sum);
        }
        else if (Bonus.Key==TEXT("speed"))
        {
            int32 Amount=0;
            if (!Bonus.Value.TryToInt32Exact(Amount) || Amount<0 || static_cast<int64>(Result.Speed)+Amount>MAX_int32)
            { Error=TEXT("Equipment speed contribution is fractional or exceeds the resolved representation."); return false; }
            Result.Speed+=Amount;
        }
        else { Error = TEXT("Equipment stat needs an approved native resolver."); return false; }
    }
    Stats = Result;
    return true;
}
}

bool FOGOwnedEquipmentService::ValidateRuler(const FOGEntityId& Ruler, FString& Error) const
{
    bool bFound = false;
    FName Kind;
    FString State;
    int64 Revision = 0;
    if (!Store.IsOpen() || !Ruler.IsValid())
    { Error = TEXT("A stored Ruler is required for inventory."); return false; }
    if (!Store.TryReadEntity(Ruler, bFound, Kind, State, Revision, Error)) return false;
    if (!bFound || Kind != TEXT("ruler") || State.Contains(TEXT("\"diagnosticFixture\"")))
    { Error = TEXT("Inventory owner is not a canonical Ruler."); return false; }
    return true;
}

bool FOGOwnedEquipmentService::ReadTarget(const FOGEntityId& Ruler,
    const FOGContentId& Identity, const FOGEntityId& Manifestation,
    FOGCharacterManifestationRecord& Out, FString& Error) const
{
    bool bFound = false;
    if (!Identity.IsValid() || !Manifestation.IsValid() || Identity.Value.StartsWith(TEXT("diagnostic:")))
    { Error = TEXT("Select an actually owned character before changing equipment."); return false; }
    if (!Store.TryReadCharacterManifestation(Manifestation, bFound, Out, Error)) return false;
    if (!bFound || Out.ManifestationId != Manifestation || Out.IdentityId != Identity ||
        Out.OwningRulerId != Ruler || !Out.ActiveVersionId.IsValid() ||
        Out.ActiveVersionId.Value.StartsWith(TEXT("diagnostic:")) || !Out.IsLiveLifecycle())
    { Error = TEXT("Equipment target is not this Ruler's active exact Identity/Version."); return false; }
    FName Kind;
    FString EntityState;
    int64 Revision=0;
    if (!Store.TryReadEntity(Manifestation,bFound,Kind,EntityState,Revision,Error)) return false;
    if (!bFound || Kind!=TEXT("character_manifestation") || EntityState.Contains(TEXT("\"diagnosticFixture\"")))
    { Error=TEXT("Equipment requires an actual canonical Manifestation body."); return false; }
    return true;
}

bool FOGOwnedEquipmentService::ReadInventory(const FOGEntityId& Ruler,
    const FOGContentId& Identity, const FOGEntityId& Manifestation,
    const FOGEquipmentCatalog& Catalog, FOGOwnedInventorySnapshot& Out, FString& Error) const
{
    Out = FOGOwnedInventorySnapshot();
    Error.Reset();
    FOGCanonicalReadStamp Before;
    if (!Store.TryGetCanonicalReadStamp(Before))
    {
        Error = TEXT("Owned inventory requires a committed canonical read scope.");
        return false;
    }
    if (!ValidateRuler(Ruler, Error)) return false;
    FOGOwnedInventorySnapshot Snapshot;
    if (Identity.IsValid() || Manifestation.IsValid())
    {
        if (!ReadTarget(Ruler, Identity, Manifestation, Snapshot.Target, Error)) return false;
        Snapshot.bHasTarget = true;
    }
    TArray<FOGCharacterManifestationRecord> Copies;
    if (!Store.ListCharacterManifestationsByOwner(Ruler, Copies, Error)) return false;
    TArray<FOGEntityId> Owners = {Ruler};
    for (const auto& Copy : Copies)
        if (Copy.OwningRulerId == Ruler) Owners.AddUnique(Copy.ManifestationId);
    TSet<FOGEntityId> Seen;
    TArray<FOGEquipmentBindingRecord> AllBindings;
    for (const auto& Owner : Owners)
    {
        TArray<FOGItemInstanceRecord> Items;
        TArray<FOGEquipmentBindingRecord> Bindings;
        if (!Store.ListItemInstancesByOwner(Owner, Items, Error) ||
            !Store.ListEquipmentBindings(Owner, Bindings, Error)) return false;
        AllBindings.Append(Bindings);
        for (const auto& Item : Items)
        {
            if (Item.OwnerEntityId != Owner || !Item.ItemId.IsValid() || Seen.Contains(Item.ItemId))
            { Error = TEXT("Stored inventory ownership is inconsistent."); return false; }
            Seen.Add(Item.ItemId);
            FOGOwnedInventoryItem Row;
            Row.Item = Item;
            Row.DisplayName = Catalog.ItemName(Item.DefinitionId);
            FText HistoricalName;
            if (!FOGEquipmentDevelopmentService::ReadHistoricalName(Store,Item,HistoricalName,Error)) return false;
            if (!HistoricalName.IsEmpty()) Row.DisplayName=HistoricalName.ToString();
            if (!Store.ListItemModifiers(Item.ItemId, Row.Modifiers, Error)) return false;
            Snapshot.Items.Add(MoveTemp(Row));
        }
    }
    for (const FOGEquipmentBindingRecord& Binding : AllBindings)
        if (!Seen.Contains(Binding.ItemId))
        {
            Error = TEXT("Stored equipment refers to an item outside this canonical inventory.");
            return false;
        }
    for (auto& Item : Snapshot.Items)
        for (const auto& Binding : AllBindings)
            if (Binding.ItemId == Item.Item.ItemId) Item.Bindings.Add(Binding);
    if (Snapshot.bHasTarget)
    {
        for (const auto& Definition : Catalog.Slots)
            if (Definition.IdentityId == Identity && Definition.VersionId == Snapshot.Target.ActiveVersionId)
            {
                FOGOwnedEquipmentSlot Slot;
                Slot.SlotId = Definition.SlotId;
                Slot.DisplayName = Definition.DisplayName;
                Slot.bAuthored = true;
                Snapshot.Slots.Add(MoveTemp(Slot));
            }
        for (const auto& Binding : AllBindings)
            if (Binding.WearerEntityId == Manifestation)
            {
                auto* Slot = Snapshot.Slots.FindByPredicate([&](const auto& S) { return S.SlotId == Binding.SlotId; });
                if (!Slot)
                {
                    FOGOwnedEquipmentSlot Stored;
                    Stored.SlotId = Binding.SlotId;
                    Stored.DisplayName = TEXT("Stored equipment slot");
                    Snapshot.Slots.Add(MoveTemp(Stored));
                    Slot = &Snapshot.Slots.Last();
                }
                Slot->bOccupied = true;
                Slot->Binding = Binding;
            }
        if (Snapshot.Slots.IsEmpty())
            Snapshot.Availability = TEXT("No equipment slots are authored for this character's exact version.");
    }
    else Snapshot.Availability = TEXT("Choose an owned Manifestation to inspect equipment slots.");
    Snapshot.Items.Sort([](const auto& A, const auto& B)
    { return A.DisplayName == B.DisplayName ? A.Item.ItemId.ToString() < B.Item.ItemId.ToString() : A.DisplayName < B.DisplayName; });
    FOGCanonicalReadStamp After;
    if (!Store.TryGetCanonicalReadStamp(After) || After != Before)
    {
        Error = TEXT("Canonical inventory changed before its owned projection could be published.");
        return false;
    }
    Out = MoveTemp(Snapshot);
    return true;
}

bool FOGOwnedEquipmentService::Preview(const FOGEntityId& Ruler,
    const FOGContentId& Identity, const FOGEntityId& Manifestation,
    const FOGContentId& SlotId, const FOGEntityId& ItemId, bool bUnequip,
    const FOGEquipmentCatalog& Catalog, FOGOwnedEquipmentPreview& Out, FString& Error,
    TOptional<int64> AsOfWorldTick) const
{
    Out = FOGOwnedEquipmentPreview();
    Error.Reset();
    if (!Catalog.Validate(Error) || !ValidateRuler(Ruler, Error) ||
        !ReadTarget(Ruler, Identity, Manifestation, Out.Target, Error)) return false;
    if (!SlotId.IsValid()) { Error = TEXT("A real equipment slot is required."); return false; }
    const auto MarkMissingHistory=[&](const TCHAR* Reason)
    {
        Out.bLoadoutChronologyEstablished=false;
        Out.MissingRequirements.AddUnique(Reason);
    };
    if (AsOfWorldTick.IsSet() && (Out.Target.AcquisitionWorldTick<0 ||
        Out.Target.AcquisitionWorldTick>AsOfWorldTick.GetValue()))
        MarkMissingHistory(TEXT("The selected Manifestation does not exist at this World tick."));
    else if (AsOfWorldTick.IsSet() && !FOGCharacterProgressionService::ValidateCurrentVersionAt(
            Store,Out.Target,AsOfWorldTick.GetValue(),Error)) return false;
    const auto CanUseItemAt=[&](const FOGItemInstanceRecord& Item)
    {
        if (!AsOfWorldTick.IsSet()) return true;
        bool Available=false;
        if (!FOGPhysicalItemStack::ReadAvailableAt(Item,AsOfWorldTick.GetValue(),Available,Error)) return false;
        if (!Available) MarkMissingHistory(TEXT("The complete loadout cannot be established at this World tick."));
        return true;
    };
    Out.RulerId = Ruler;
    Out.SlotId = SlotId;
    Out.bUnequip = bUnequip;
    Out.SlotName = TEXT("Stored equipment slot");
    const auto* Slot = Catalog.Slots.FindByPredicate([&](const auto& S)
    { return S.IdentityId == Identity && S.VersionId == Out.Target.ActiveVersionId && S.SlotId == SlotId; });
    if (Slot) Out.SlotName = Slot->DisplayName;
    bool bFound = false;
    FOGEquipmentBindingRecord Previous;
    if (!Store.TryReadEquipmentBinding(Manifestation, SlotId, bFound, Previous, Error)) return false;
    if (bFound)
    {
        if (!Store.TryReadItemInstance(Previous.ItemId, Out.bHasPreviousItem, Out.PreviousItem, Error)) return false;
        if (!Out.bHasPreviousItem) { Error = TEXT("Equipment references a missing stored item."); return false; }
        if (Out.PreviousItem.OwnerEntityId != Ruler && Out.PreviousItem.OwnerEntityId != Manifestation)
        { Error = TEXT("Stored equipment refers to an item owned by another character."); return false; }
        Out.PreviousItemName = Catalog.ItemName(Out.PreviousItem.DefinitionId);
        FText HistoricalName;
        if (!FOGEquipmentDevelopmentService::ReadHistoricalName(Store,Out.PreviousItem,HistoricalName,Error)) return false;
        if (!HistoricalName.IsEmpty()) Out.PreviousItemName=HistoricalName.ToString();
    }
    if (bUnequip)
    {
        if (!Out.bHasPreviousItem)
        { Error = TEXT("This equipment slot is already empty."); return false; }
        if (ItemId.IsValid() && ItemId != Previous.ItemId)
        { Error = TEXT("The equipped item changed. Review the slot again."); return false; }
        bool Bound=false; FOGEquipmentBindingRecord Exact;
        if (!Store.TryReadEquipmentBindingByItem(Previous.ItemId,Bound,Exact,Error)) return false;
        if (!Bound || Exact.WearerEntityId!=Manifestation || Exact.SlotId!=SlotId)
        { Error=TEXT("The physical equipment binding is inconsistent."); return false; }
        Out.Item = Out.PreviousItem;
    }
    else
    {
        if (!Store.TryReadItemInstance(ItemId, bFound, Out.Item, Error)) return false;
        if (!bFound || Out.Item.ItemId != ItemId)
        { Error = TEXT("This item instance is no longer stored."); return false; }
    }
    if (Out.Item.OwnerEntityId != Ruler && Out.Item.OwnerEntityId != Manifestation)
    { Error = TEXT("This item belongs to another owner or Manifestation."); return false; }
    for (const FOGItemInstanceRecord* Candidate:{&Out.Item,Out.bHasPreviousItem?&Out.PreviousItem:nullptr})
    {
        if (!Candidate) continue;
        bool Available=false; FString Reason;
        if (!FOGPhysicalItemStack::ReadCustodyAvailability(Store,*Candidate,Available,Reason,Error)) return false;
        if (!Available) Out.MissingRequirements.AddUnique(Reason);
    }
    if (!CanUseItemAt(Out.Item) ||
        (Out.bHasPreviousItem && !CanUseItemAt(Out.PreviousItem))) return false;
    Out.ItemName = Catalog.ItemName(Out.Item.DefinitionId);
    FText HistoricalName;
    if (!FOGEquipmentDevelopmentService::ReadHistoricalName(Store,Out.Item,HistoricalName,Error)) return false;
    if (!HistoricalName.IsEmpty()) Out.ItemName=HistoricalName.ToString();
    TArray<FOGItemModifierRecord> Modifiers;
    if (!Store.ListItemModifiers(Out.Item.ItemId, Modifiers, Error)) return false;
    if (bUnequip && Modifiers.IsEmpty())
        if (const auto* Rule = Catalog.FindRule(Out.Target, SlotId, Out.Item))
        {
            Out.bEffectsKnown = true;
            if (EquipmentUsable(Out.Item)) Out.StatBonuses = Rule->StatBonuses;
        }
    if (!bUnequip)
    {
        bool BodyCompatible=false;
        if (!FOGEquipmentGameplayService(Store).CanAttach(Manifestation,Out.Item,SlotId,AsOfWorldTick,BodyCompatible,Error)) return false;
        if (!BodyCompatible) Out.MissingRequirements.Add(TEXT("The current body and circumstances do not support this attachment."));
        TArray<FOGContainerContentRecord> Locations;
        if (!Store.ListContainerPlacementsForItem(ItemId,Locations,Error)) return false;
        if (Locations.Num()>1 || (!Locations.IsEmpty() && Locations[0].Amount!=1))
            Out.MissingRequirements.Add(TEXT("Only one item from a single physical location can be equipped."));
        else if (!Locations.IsEmpty())
        {
            FOGInventoryContainerRecord Stored;
            if (!Store.TryReadInventoryContainer(Locations[0].ContainerId,bFound,Stored,Error)) return false;
            if (!bFound || Stored.OwnerEntityId!=Out.Item.OwnerEntityId)
                Out.MissingRequirements.Add(TEXT("The item's stored compartment does not belong to its owner."));
            else
            {
                Out.StorageContainerId=Stored.ContainerId;
                const auto* Library=UOGDefinitionLibrary::Get();
                const auto* Storage=Library?Cast<UOGInventoryStorageDefinition>(
                    Library->Resolve(TEXT("inventory_storage"),Stored.ContainerTypeId)):nullptr;
                Out.StorageContainerName=Storage?Storage->DisplayName.ToString():Stored.ContainerTypeId.ToString();
            }
        }
        const auto* Rule = Catalog.FindRule(Out.Target, SlotId, Out.Item);
        if (!Slot || !Rule)
            Out.MissingRequirements.Add(TEXT("No approved exact version/slot/item/rank/quality rule is installed."));
        else
        {
            Out.StatBonuses = Rule->StatBonuses;
            Out.bEffectsKnown = true;
        }
        if (!EquipmentUsable(Out.Item))
            Out.MissingRequirements.Add(TEXT("Restore this item's stored condition before equipping."));
        if (!Modifiers.IsEmpty())
            Out.MissingRequirements.Add(TEXT("This item's modifiers require an approved equipment resolver."));
        bool Equipped=false; FOGEquipmentBindingRecord Existing;
        if (!Store.TryReadEquipmentBindingByItem(ItemId,Equipped,Existing,Error)) return false;
        if (Equipped)
            Out.MissingRequirements.Add(TEXT("Unequip this physical item from its current slot before equipping it here."));
    }
    FString Quote = Catalog.Fingerprint();
    for (const auto& Part : {Ruler.ToString(), Manifestation.ToString(), Identity.Value,
        Out.Target.ActiveVersionId.Value, Out.Target.LifecycleState.ToString(),
        LexToString(Out.Target.Level), Out.Target.ProgressionStateJson, SlotId.Value,
        bUnequip ? FString(TEXT("unequip")) : FString(TEXT("equip")),
        Out.bHasPreviousItem ? FString(TEXT("occupied")) : FString(TEXT("empty")), Previous.StateJson})
        EquipmentQuotePart(Quote, Part);
    EquipmentItemQuote(Quote, Out.Item);
    if (Out.StorageContainerId.IsValid()) EquipmentQuotePart(Quote,Out.StorageContainerId.ToString());
    if (Out.bHasPreviousItem) EquipmentItemQuote(Quote, Out.PreviousItem);
    for (const auto& Modifier : Modifiers)
        for (const auto& Part : {Modifier.ModifierId.Value, LexToString(Modifier.Ordinal), Modifier.StateJson})
            EquipmentQuotePart(Quote, Part);
    // A review describes the whole equipment result, including other slots and
    // earned grants. Changes there must invalidate it as well as the edited slot.
    TArray<FOGEquipmentBindingRecord> Bindings;
    if (!Store.ListEquipmentBindings(Manifestation, Bindings, Error)) return false;
    Bindings.Sort([](const auto& A, const auto& B) { return A.SlotId.Value < B.SlotId.Value; });
    for (const auto& Binding : Bindings)
    {
        EquipmentQuotePart(Quote, Binding.SlotId.Value);
        EquipmentQuotePart(Quote, Binding.StateJson);
        FOGItemInstanceRecord BoundItem;
        if (!Store.TryReadItemInstance(Binding.ItemId, bFound, BoundItem, Error)) return false;
        if (!bFound) { Error = TEXT("A bound item is no longer stored."); return false; }
        if (!CanUseItemAt(BoundItem)) return false;
        EquipmentItemQuote(Quote, BoundItem);
        TArray<FOGItemModifierRecord> BoundModifiers;
        if (!Store.ListItemModifiers(Binding.ItemId, BoundModifiers, Error)) return false;
        for (const auto& Modifier : BoundModifiers)
            for (const auto& Part : {Modifier.ModifierId.Value, LexToString(Modifier.Ordinal), Modifier.StateJson})
                EquipmentQuotePart(Quote, Part);
    }
    FOGManifestationReinforcementRecord Earned;
    if (!Store.TryReadManifestationReinforcement(Manifestation, bFound, Earned, Error)) return false;
    if (bFound && AsOfWorldTick.IsSet() && (Earned.UpdatedWorldTick<0 ||
        Earned.UpdatedWorldTick>AsOfWorldTick.GetValue()))
        MarkMissingHistory(TEXT("The selected Manifestation has newer earned stat history."));
    EquipmentQuotePart(Quote, bFound ? Earned.StateJson : FString());
    Out.ConfirmationToken = FMD5::HashAnsiString(*Quote);
    Out.bCanApply = Out.MissingRequirements.IsEmpty();
    return true;
}

bool FOGOwnedEquipmentService::Apply(const FOGOwnedEquipmentPreview& Reviewed,
    const FOGEquipmentCatalog& Catalog, const FOGEntityId& RequestId,
    int64 Tick, bool& bAlreadyApplied, FString& Error)
{
    Error.Reset();
    bAlreadyApplied = false;
    if (!RequestId.IsValid() || Reviewed.ConfirmationToken.IsEmpty() || Tick < 0 ||
        !Catalog.Validate(Error) || !ValidateRuler(Reviewed.RulerId, Error))
    { if (Error.IsEmpty()) Error = TEXT("Review a valid equipment request before confirming."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    auto Fail = [&]() { FString Rollback; Store.RollbackTransaction(Rollback); return false; };
    bool bFound = false;
    FOGWorldEvent Existing;
    if (!Store.TryReadWorldEvent(RequestId, bFound, Existing, Error)) return Fail();
    if (bFound)
    {
        TSharedPtr<FJsonObject> Receipt;
        FString Owner, Slot, Item, Token, Action;
        if (Existing.EventType != OwnedEquipmentEvent || Existing.PrimaryEntity != Reviewed.Target.ManifestationId ||
            !EquipmentObject(Existing.PayloadJson, Receipt) ||
            !Receipt->TryGetStringField(TEXT("ruler_id"), Owner) || Owner != Reviewed.RulerId.ToString() ||
            !Receipt->TryGetStringField(TEXT("slot_id"), Slot) || Slot != Reviewed.SlotId.Value ||
            !Receipt->TryGetStringField(TEXT("item_id"), Item) || Item != Reviewed.Item.ItemId.ToString() ||
            !Receipt->TryGetStringField(TEXT("confirmation_token"), Token) || Token != Reviewed.ConfirmationToken ||
            !Receipt->TryGetStringField(TEXT("action"), Action) || Action != (Reviewed.bUnequip ? TEXT("unequip") : TEXT("equip")))
        { Error = TEXT("This request ID belongs to a different canonical action."); return Fail(); }
        if (!Store.CommitTransaction(Error)) return Fail();
        bAlreadyApplied = true;
        return true;
    }
    FOGOwnedEquipmentPreview Fresh;
    if (!Preview(Reviewed.RulerId, Reviewed.Target.IdentityId, Reviewed.Target.ManifestationId,
            Reviewed.SlotId, Reviewed.Item.ItemId, Reviewed.bUnequip, Catalog, Fresh, Error, TOptional<int64>(Tick))) return Fail();
    if (!Fresh.bCanApply || Fresh.ConfirmationToken != Reviewed.ConfirmationToken)
    {
        Error = Fresh.bCanApply ? TEXT("Item, equipment or installed rules changed. Review again.") :
            FString::Join(Fresh.MissingRequirements, TEXT("\n"));
        return Fail();
    }
    if (Fresh.Target.AcquisitionWorldTick < 0 || Fresh.Target.AcquisitionWorldTick > Tick)
    {
        Error = TEXT("Equipment changes require the selected Manifestation to have been acquired at this tick.");
        return Fail();
    }
    // Equipping (including displacement) changes physical custody just
    // like stowing or trading. All touched stock must be causal.
    TArray<FOGItemInstanceRecord> PhysicalChanges{Fresh.Item};
    if (Fresh.bHasPreviousItem && Fresh.PreviousItem.ItemId!=Fresh.Item.ItemId)
        PhysicalChanges.Add(Fresh.PreviousItem);
    for (auto& Item : PhysicalChanges)
    {
        bool Available=false; FString Reason;
        if (!FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,Available,Reason,Error)) return Fail();
        if (!Available) { Error=MoveTemp(Reason); return Fail(); }
        if (!FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error)) return Fail();
        if (!Available) { Error=TEXT("Equipment change precedes the item's current physical history."); return Fail(); }
        TSharedPtr<FJsonObject> History;
        if (!EquipmentObject(Item.HistoryStateJson,History))
        { Error=TEXT("The item's saved provenance is invalid."); return Fail(); }
        History->SetStringField(FOGPhysicalItemStack::MutationTickField,LexToString(Tick));
        History->SetStringField(TEXT("last_equipment_custody_event"),RequestId.ToString());
        Item.HistoryStateJson.Reset();
        if (!FJsonSerializer::Serialize(History.ToSharedRef(),TJsonWriterFactory<>::Create(&Item.HistoryStateJson)))
        { Error=TEXT("Cannot write the physical equipment provenance."); return Fail(); }
    }
    FOGOwnedVitalityTransition Vitality;
    if (!FOGCombatVitalityService(Store).CaptureOwnedStatTransition(Fresh.Target.ManifestationId,&Catalog,Vitality,Error,Tick))
        return Fail();
    if (Fresh.bUnequip)
    {
        if (!FOGFoundationCharacterRuntime(Store).Unequip(
                EquipmentContext(Fresh.Target), Fresh.SlotId, Error)) return Fail();
    }
    else
    {
        FOGEquipmentSlotValidator Strict = [&](const FOGEntityId& Wearer,
            const FOGContentId& Slot, const FOGItemInstanceRecord& Item, FString& E)
        {
            if (Wearer != Fresh.Target.ManifestationId || Slot != Fresh.SlotId ||
                !Catalog.FindRule(Fresh.Target, Slot, Item) || !EquipmentUsable(Item))
            { E = TEXT("Installed exact equipment rule no longer admits this item."); return false; }
            return true;
        };
        // Preview verified one exact unit in this owned compartment. Move it
        // out before binding; a failed binding rolls this removal back too.
        if ((Fresh.StorageContainerId.IsValid() && !Store.DeleteContainerContentsForItem(Fresh.Item.ItemId,Error)) ||
            !FOGInventoryEquipmentService(Store).EquipItem(Fresh.Target.ManifestationId,
                Fresh.SlotId, Fresh.Item.ItemId, Strict, Error,Tick))
            return Fail();
    }
    for (const auto& Item : PhysicalChanges)
        if (!Store.UpsertItemInstance(Item,Tick,Error)) return Fail();
    auto Receipt = MakeShared<FJsonObject>();
    Receipt->SetStringField(TEXT("ruler_id"), Fresh.RulerId.ToString());
    Receipt->SetStringField(TEXT("slot_id"), Fresh.SlotId.Value);
    Receipt->SetStringField(TEXT("item_id"), Fresh.Item.ItemId.ToString());
    Receipt->SetStringField(TEXT("confirmation_token"), Reviewed.ConfirmationToken);
    Receipt->SetStringField(TEXT("action"), Fresh.bUnequip ? TEXT("unequip") : TEXT("equip"));
    Receipt->SetStringField(TEXT("previous_item_id"), Fresh.bHasPreviousItem ? Fresh.PreviousItem.ItemId.ToString() : TEXT(""));
    FOGWorldEvent Event;
    Event.EventId = RequestId;
    Event.EventType = OwnedEquipmentEvent;
    Event.WorldTick = Tick;
    Event.PrimaryEntity = Fresh.Target.ManifestationId;
    Event.RelatedEntities = {Fresh.RulerId, Fresh.Item.ItemId};
    if (Fresh.bHasPreviousItem && Fresh.PreviousItem.ItemId.IsValid())
        Event.RelatedEntities.AddUnique(Fresh.PreviousItem.ItemId);
    if (Fresh.StorageContainerId.IsValid()) Event.RelatedEntities.AddUnique(Fresh.StorageContainerId);
    Event.bChronicleEligible = true;
    FJsonSerializer::Serialize(Receipt, TJsonWriterFactory<>::Create(&Event.PayloadJson));
    if (!FOGCombatVitalityService(Store).AppendOwnedStatTransitionReceipt(Vitality,&Catalog,Event,Error) ||
        !Store.CommitTransaction(Error)) return Fail();
    return true;
}

bool FOGOwnedEquipmentService::ProjectCombatUnit(FOGCombatUnitState& Unit,
    const FOGEquipmentCatalog& Catalog, FString& Error) const
{
    return ProjectCombatUnitImpl(Unit, Catalog, nullptr, Error);
}

bool FOGOwnedEquipmentService::ProjectCombatUnitImpl(FOGCombatUnitState& Unit,
    const FOGEquipmentCatalog& Catalog, const FOGOwnedEquipmentPreview* Change,
    FString& Error,const FOGVersionMechanicsReview* VersionPreview) const
{
    Error.Reset();
    bool bFound = false;
    FOGCharacterManifestationRecord M;
    if (!Store.TryReadCharacterManifestation(Unit.UnitEntityId, bFound, M, Error)) return false;
    if (!bFound && VersionPreview)
    { Error=TEXT("A Version preview requires the current owned character."); return false; }
    if (!bFound) return true; // Ruler/NPC mechanics have their own content resolvers.
    if (!Catalog.Validate(Error)) return false;
    if (M.IdentityId != Unit.IdentityId || (!VersionPreview && M.ActiveVersionId != Unit.SkillSet.CurrentForm) ||
        (VersionPreview && (Change || Unit.SkillSet.CurrentForm==M.ActiveVersionId || !Unit.SkillSet.CurrentForm.IsValid())) ||
        !M.IsLiveLifecycle())
    { Error = TEXT("Equipment projection does not match this active character/version."); return false; }
    FOGFoundationEquipmentFunctions Contributions;
    FOGFoundationEquipmentResolver Resolver = [&](const FOGFoundationCharacterProjection&,
        const FOGFoundationEquippedItemProjection& Item, FOGFoundationEquipmentFunctions& Out, FString& E)
    {
        const auto* Rule = Catalog.FindRule(M, Item.Binding.SlotId, Item.Item);
        if (Item.Item.OwnerEntityId != M.OwningRulerId && Item.Item.OwnerEntityId != M.ManifestationId)
        { E = TEXT("Stored equipment is not owned by this character or Ruler."); return false; }
        const bool bManagedDefinition = Catalog.Items.ContainsByPredicate([&](const auto& I)
        { return I.DefinitionId == Item.Item.DefinitionId; });
        // Existing equipment resolvers retain authority over definitions absent
        // from this catalog. Absence never permits a new native equip command.
        if (!bManagedDefinition) return true;
        if (!Rule || !Item.Modifiers.IsEmpty())
        { E = TEXT("Stored equipment mechanics need an approved exact native rule; preserving the live snapshot."); return false; }
        FOGItemDurabilityState Condition;
        if (!FOGItemDurabilityState::Read(Item.Item.DurabilityStateJson,Condition,E)) return false;
        // A retained unusable binding supplies no functional contribution.
        // Repair restores authored bonuses on refresh, never HP.
        Out.StatContributions.Reset();
        if (Condition.IsUsable()) Out.StatContributions=Rule->StatBonuses;
        return true;
    };
    FOGFoundationCharacterProjection Projection;
    if (!FOGFoundationCharacterRuntime(Store).Project(EquipmentContext(M), Projection, Error)) return false;
    if (VersionPreview)
    {
        // This is a private read-only projection of all existing bindings.
        // Keep the installed calculation and destination slot order identical
        // to the subsequent authorized write. Never install this preview.
        if (Projection.Equipment.Num()!=VersionPreview->Equipment.Num())
        { Error=TEXT("The form preview no longer covers every worn item."); return false; }
        M.ActiveVersionId=Unit.SkillSet.CurrentForm;
        TSet<FOGContentId> Slots;
        for (auto& Worn:Projection.Equipment)
        {
            const auto* Move=VersionPreview->Equipment.FindByPredicate([&](const auto& Row)
            {return Row.Item==Worn.Item.ItemId && Row.FromSlot==Worn.Binding.SlotId;});
            if (!Move || Slots.Contains(Move->ToSlot) || !Catalog.FindRule(M,Move->ToSlot,Worn.Item))
            { Error=TEXT("The target form lost an approved equipment slot."); return false; }
            Slots.Add(Move->ToSlot); Worn.Binding.SlotId=Move->ToSlot;
        }
    }
    if (Change)
    {
        // Read-only effective bindings; runtime and preview resolve and sum in
        // the same slot order, including large-number rounding at each addition.
        Projection.Equipment.RemoveAll([&](const auto& Item) { return Item.Binding.SlotId == Change->SlotId; });
        if (!Change->bUnequip)
        {
            FOGFoundationEquippedItemProjection Incoming;
            Incoming.Binding.WearerEntityId = M.ManifestationId;
            Incoming.Binding.SlotId = Change->SlotId;
            Incoming.Binding.ItemId = Change->Item.ItemId;
            Incoming.Item = Change->Item;
            Projection.Equipment.Add(MoveTemp(Incoming));
        }
    }
    Projection.Equipment.Sort([](const auto& A, const auto& B) { return A.Binding.SlotId.Value < B.Binding.SlotId.Value; });
    for (const auto& Item : Projection.Equipment)
    {
        if (Item.bBroken) continue;
        FOGFoundationEquipmentFunctions Contribution;
        if (!Resolver(Projection, Item, Contribution, Error)) return false;
        for (const auto& Bonus : Contribution.StatContributions)
        {
            auto& Total = Contributions.StatContributions.FindOrAdd(Bonus.Key);
            FOGLargeNumber Sum;
            if (!FOGLargeNumber::TryAccumulate(Total,Bonus.Value,Sum))
            { Error=TEXT("Equipment contributions cannot be retained exactly."); return false; }
            Total=MoveTemp(Sum);
        }
    }
    const FOGCombatStats Base = Unit.bHasEquipmentStatProjection ? Unit.EquipmentBaseStats :
        (Unit.bHasDevelopmentStatProjection ? Unit.DevelopmentBaseStats : Unit.Stats);
    FOGCombatStats Equipped = Base;
    if (!AddEquipmentBonuses(Equipped, Contributions.StatContributions, Error)) return false;
    Unit.EquipmentBaseStats = Base;
    Unit.bHasEquipmentStatProjection = true;
    Unit.Stats = Equipped;
    Unit.bHasDevelopmentStatProjection = false; // reapply earned grants after equipment, exactly once.
    return true;
}

bool FOGOwnedEquipmentService::ProjectCombatUnit(FOGCombatUnitState& Unit, FString& Error) const
{
    bool bFound = false;
    FOGCharacterManifestationRecord M;
    if (!Store.TryReadCharacterManifestation(Unit.UnitEntityId, bFound, M, Error)) return false;
    if (!bFound) return true;
    FOGEquipmentCatalog Catalog;
    return FOGEquipmentCatalog::LoadInstalled(Catalog, Error) && ProjectCombatUnit(Unit, Catalog, Error);
}

bool FOGOwnedEquipmentService::PreviewStats(const FOGOwnedEquipmentPreview& Reviewed,
    const FOGCombatUnitState& ResolvedUnit, const FOGEquipmentCatalog& Catalog,
    FOGOwnedEquipmentPreview& Out, FString& Error,TOptional<int64> AsOfWorldTick) const
{
    Out = Reviewed;
    Out.bStatsKnown = false;
    Out.StatPreviewToken.Reset();
    Error.Reset();
    FOGOwnedEquipmentPreview Fresh;
    if (!Preview(Reviewed.RulerId, Reviewed.Target.IdentityId, Reviewed.Target.ManifestationId,
            Reviewed.SlotId, Reviewed.Item.ItemId, Reviewed.bUnequip, Catalog, Fresh, Error,AsOfWorldTick)) return false;
    if (!Fresh.bCanApply || Fresh.ConfirmationToken != Reviewed.ConfirmationToken ||
        ResolvedUnit.UnitEntityId != Fresh.Target.ManifestationId ||
        ResolvedUnit.IdentityId != Fresh.Target.IdentityId ||
        ResolvedUnit.SkillSet.CurrentForm != Fresh.Target.ActiveVersionId)
    { Error = TEXT("Equipment totals require a current review and the exact resolved owned copy."); return false; }
    // External equipment resolvers retain authority. A catalog-only simulation
    // cannot truthfully remove their contributions from a cached base.
    TArray<FOGEquipmentBindingRecord> Bindings;
    if (!Store.ListEquipmentBindings(Fresh.Target.ManifestationId, Bindings, Error)) return false;
    for (const auto& Binding : Bindings)
    {
        bool Found = false; FOGItemInstanceRecord Item;
        if (!Store.TryReadItemInstance(Binding.ItemId, Found, Item, Error)) return false;
        if (!Found || !Catalog.Items.ContainsByPredicate([&](const auto& I) { return I.DefinitionId == Item.DefinitionId; }))
        { Error = TEXT("Total stats require the installed resolver for all currently equipped items."); return false; }
    }
    auto Before = ResolvedUnit;
    auto After = ResolvedUnit;
    FOGCharacterDevelopmentService Development(Store);
    if (!ProjectCombatUnitImpl(Before, Catalog, nullptr, Error) ||
        !Development.ProjectCombatUnit(Before, Error,AsOfWorldTick) ||
        !ProjectCombatUnitImpl(After, Catalog, &Fresh, Error) ||
        !Development.ProjectCombatUnit(After, Error,AsOfWorldTick)) return false;
    Out.BeforeStats = Before.Stats;
    Out.AfterStats = After.Stats;
    Out.bStatsKnown = true;
    Out.StatsAvailability.Reset();
    FString Quote = Fresh.ConfirmationToken;
    for (const auto* Stats : {&Before.Stats, &After.Stats})
    {
        for (const auto& Value:{Stats->MaxHp,Stats->Attack,Stats->Defense})
            EquipmentQuotePart(Quote,Value.ToExactString());
        EquipmentQuotePart(Quote,LexToString(Stats->Speed));
    }
    Out.StatPreviewToken = FMD5::HashAnsiString(*Quote);
    return true;
}
