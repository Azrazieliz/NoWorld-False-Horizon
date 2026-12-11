#include "World/OGInventoryEquipmentService.h"
#include "World/OGItemDurabilityState.h"
#include "Combat/OGCombatVitalityService.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/ScopeExit.h"

bool FOGInventoryEquipmentService::CreateItem(
    const FOGEntityId& OwnerEntityId,
    const FOGContentId& DefinitionId,
    const FOGContentId& RankId,
    const FOGContentId& QualityId,
    int64 WorldTick,
    FOGEntityId& OutItemId,
    FString& OutError)
{
    OutItemId = FOGEntityId();
    OutError.Reset();

    if (!OwnerEntityId.IsValid() ||
        !DefinitionId.IsValid() ||
        (!RankId.IsEmpty() && !RankId.IsValid()) ||
        (!QualityId.IsEmpty() && !QualityId.IsValid()) ||
        WorldTick < 0)
    {
        OutError = TEXT("Item creation request is invalid.");
        return false;
    }

    FOGItemInstanceRecord Item;
    Item.ItemId = FOGEntityId::NewId();
    Item.DefinitionId = DefinitionId;
    Item.OwnerEntityId = OwnerEntityId;
    Item.CurrentRankId = RankId;
    Item.QualityId = QualityId;
    Item.HistoryStateJson = TEXT("{\"origin\":\"created\"}");

    if (!Store.UpsertItemInstance(
            Item,
            WorldTick,
            OutError))
    {
        return false;
    }

    OutItemId = Item.ItemId;
    return true;
}

bool FOGInventoryEquipmentService::TransferItem(
    const FOGEntityId& ItemId,
    const FOGEntityId& NewOwnerEntityId,
    int64 WorldTick,
    const FOGItemTransferAffinityResolver& AffinityResolver,
    FString& OutError)
{
    OutError.Reset();

    if (!ItemId.IsValid() ||
        !NewOwnerEntityId.IsValid() ||
        WorldTick < 0 ||
        !AffinityResolver)
    {
        OutError = TEXT("Item transfer request is invalid.");
        return false;
    }

    if (!Store.BeginTransaction(OutError)) return false;
    bool Committed=false;
    ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    bool bFound=false; FOGItemInstanceRecord Item;
    if (!Store.TryReadItemInstance(ItemId,bFound,Item,OutError)) return false;
    if (!bFound) { OutError=TEXT("Item transfer references an unknown item."); return false; }

    bool bAffinityFound=false; FOGItemOwnerAffinityRecord ExistingAffinity,NewAffinity;
    if (!Store.TryReadItemOwnerAffinity(ItemId,NewOwnerEntityId,bAffinityFound,ExistingAffinity,OutError) ||
        !AffinityResolver(Item,NewOwnerEntityId,bAffinityFound?&ExistingAffinity:nullptr,WorldTick,NewAffinity,OutError))
        return false;
    if (NewAffinity.ItemId!=ItemId || NewAffinity.OwnerEntityId!=NewOwnerEntityId ||
        NewAffinity.UpdatedWorldTick!=WorldTick)
    { OutError=TEXT("Item-authored transfer affinity resolver returned inconsistent identity/timing."); return false; }

    const FOGEntityId FormerOwner=Item.OwnerEntityId;
    const bool bOwnerChanged=FormerOwner!=NewOwnerEntityId;
    FOGCombatVitalityService Vitality(Store); FOGOwnedVitalityTransition Transition;
    if (bOwnerChanged && !Vitality.CaptureEquipmentStatTransition(ItemId,nullptr,Transition,OutError,WorldTick)) return false;
    Item.OwnerEntityId=NewOwnerEntityId;
    if ((bOwnerChanged && (!Store.DeleteEquipmentBindingsForItem(ItemId,OutError) ||
                           !Store.DeleteContainerContentsForItem(ItemId,OutError))) ||
        !Store.UpsertItemInstance(Item,WorldTick,OutError) || !Store.UpsertItemOwnerAffinity(NewAffinity,OutError))
        return false;

    if (bOwnerChanged)
    {
        auto Payload=MakeShared<FJsonObject>();
        Payload->SetStringField(TEXT("item_id"),ItemId.ToString());
        Payload->SetStringField(TEXT("owner_before"),FormerOwner.ToString());
        Payload->SetStringField(TEXT("owner_after"),NewOwnerEntityId.ToString());
        FOGWorldEvent Receipt;
        Receipt.EventId=FOGEntityId::NewId(); Receipt.EventType=TEXT("equipment.transferred");
        Receipt.WorldTick=WorldTick; Receipt.PrimaryEntity=Transition.Origin?Transition.Entity:ItemId;
        Receipt.RelatedEntities.AddUnique(ItemId); Receipt.RelatedEntities.AddUnique(NewOwnerEntityId);
        if (FormerOwner.IsValid()) Receipt.RelatedEntities.AddUnique(FormerOwner);
        if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Receipt.PayloadJson))) return false;
        if (!(Transition.Origin?Vitality.AppendOwnedStatTransitionReceipt(Transition,nullptr,Receipt,OutError):
            Store.AppendWorldEvent(Receipt,OutError))) return false;
    }
    Committed=Store.CommitTransaction(OutError);
    return Committed;
}

bool FOGInventoryEquipmentService::EquipItem(
    const FOGEntityId& WearerEntityId,
    const FOGContentId& SlotId,
    const FOGEntityId& ItemId,
    const FOGEquipmentSlotValidator& SlotValidator,
    FString& OutError)
{
    OutError.Reset();

    if (!WearerEntityId.IsValid() ||
        !SlotId.IsValid() ||
        !ItemId.IsValid() ||
        !SlotValidator)
    {
        OutError = TEXT("Equipment request is invalid.");
        return false;
    }

    bool bFound = false;
    FOGItemInstanceRecord Item;
    if (!Store.TryReadItemInstance(
            ItemId,
            bFound,
            Item,
            OutError))
    {
        return false;
    }

    if (!bFound)
    {
        OutError = TEXT("Equipment request references an unknown item.");
        return false;
    }

    FOGItemDurabilityState Durability;
    if (!FOGItemDurabilityState::Read(Item.DurabilityStateJson,Durability,OutError)) return false;
    if (!Durability.IsUsable())
    { OutError=TEXT("Broken equipment requires restoration before binding."); return false; }

    // Equipment requires the wearer to be the actual item owner, or an
    // independently owned Manifestation whose Ruler owns the item. This
    // prevents equipping equipment from unrelated NPC/player inventories.
    bool bManifestationFound=false;
    FOGCharacterManifestationRecord Owned;
    if (!Store.TryReadCharacterManifestation(WearerEntityId,bManifestationFound,Owned,OutError)) return false;
    if (bManifestationFound && (!Owned.IsLiveLifecycle() || Owned.ManifestationId!=WearerEntityId))
    { OutError=TEXT("Retired Manifestations cannot equip physical items."); return false; }
    const bool bLawfulOwner=Item.OwnerEntityId==WearerEntityId ||
        (bManifestationFound && Owned.OwningRulerId==Item.OwnerEntityId);
    if (!bLawfulOwner)
    {
        OutError = TEXT("Equipment owner mismatch: item does not belong to wearer or owning Ruler.");
        return false;
    }
    if (!SlotValidator(
            WearerEntityId,
            SlotId,
            Item,
            OutError))
    {
        if (OutError.IsEmpty())
        {
            OutError = TEXT("Item is incompatible with the authored equipment slot.");
        }
        return false;
    }

    FOGEquipmentBindingRecord Binding;
    Binding.WearerEntityId = WearerEntityId;
    Binding.SlotId = SlotId;
    Binding.ItemId = ItemId;
    return Store.UpsertEquipmentBinding(
        Binding,
        OutError);
}

bool FOGInventoryEquipmentService::SetProficiency(
    const FOGEquipmentProficiencyRecord& Proficiency,
    FString& OutError)
{
    return Store.UpsertEquipmentProficiency(
        Proficiency,
        OutError);
}

bool FOGInventoryEquipmentService::SetPresentationState(
    const FOGManifestationPresentationStateRecord& Presentation,
    FString& OutError)
{
    return Store.UpsertManifestationPresentationState(
        Presentation,
        OutError);
}
