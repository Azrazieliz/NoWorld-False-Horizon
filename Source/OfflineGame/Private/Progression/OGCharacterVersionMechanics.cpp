#include "Progression/OGCharacterVersionMechanics.h"
#include "OGPreparedVersionTransition.h"
#include "Progression/OGCharacterVersionTransitionDefinition.h"
#include "Combat/OGCombatVitalityService.h"
#include "Combat/OGTurnBattle.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "World/OGEquipmentGameplayService.h"
#include "World/OGInventoryEquipmentService.h"
#include "World/OGItemDurabilityState.h"
#include "World/OGOwnedEquipmentService.h"
#include "World/OGPhysicalItemStack.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace OGVersionEquipment
{
bool SameItem(const FOGItemInstanceRecord& A,const FOGItemInstanceRecord& B)
{
    return A.ItemId==B.ItemId && A.DefinitionId==B.DefinitionId && A.OwnerEntityId==B.OwnerEntityId &&
        A.CurrentRankId==B.CurrentRankId && A.QualityId==B.QualityId && A.CreatedWorldTick==B.CreatedWorldTick &&
        A.DurabilityStateJson.Equals(B.DurabilityStateJson,ESearchCase::CaseSensitive) &&
        A.EvolutionStateJson.Equals(B.EvolutionStateJson,ESearchCase::CaseSensitive);
}

bool StampMove(FOGItemInstanceRecord& Item,const FOGEntityId& Transition,int64 Tick,FString& Error)
{
    TSharedPtr<FJsonObject> History;
    if (!Transition.IsValid() || !UOGDefinitionLibrary::ValidateUnambiguousJson(Item.HistoryStateJson,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Item.HistoryStateJson),History) || !History)
    { Error=TEXT("The item's original custody history cannot be verified."); return false; }
    History->SetStringField(FOGPhysicalItemStack::MutationTickField,LexToString(Tick));
    History->SetStringField(TEXT("last_equipment_custody_event"),Transition.ToString());
    Item.HistoryStateJson.Reset();
    if (!FJsonSerializer::Serialize(History.ToSharedRef(),TJsonWriterFactory<>::Create(&Item.HistoryStateJson)))
    { Error=TEXT("The item's new custody history cannot be retained."); return false; }
    return true;
}

bool HasParticipant(const UOGGameCoreSubsystem& Core,const FOGEntityId& Copy)
{
    const auto* Battle=Core.GetOwnedNativeEncounter();
    return Battle && Battle->GetState().Status==EOGTurnBattleStatus::Running &&
        Battle->GetState().Units.ContainsByPredicate([&](const auto& Unit){return Unit.UnitEntityId==Copy;});
}
}

bool FOGVersionEquipmentProjection::operator==(const FOGVersionEquipmentProjection& Other) const
{
    return Item==Other.Item && FromSlot==Other.FromSlot && ToSlot==Other.ToSlot &&
        bCarryBindingState==Other.bCarryBindingState &&
        BindingState.Equals(Other.BindingState,ESearchCase::CaseSensitive) &&
        DisplayName.Equals(Other.DisplayName,ESearchCase::CaseSensitive) &&
        FromSlotDisplay.Equals(Other.FromSlotDisplay,ESearchCase::CaseSensitive) &&
        ToSlotDisplay.Equals(Other.ToSlotDisplay,ESearchCase::CaseSensitive) &&
        OGVersionEquipment::SameItem(Original,Other.Original) &&
        Original.HistoryStateJson.Equals(Other.Original.HistoryStateJson,ESearchCase::CaseSensitive);
}

bool FOGVersionMechanicsReview::operator==(const FOGVersionMechanicsReview& Other) const
{
    return ReasonKey==Other.ReasonKey && Battle==Other.Battle && PriorReceipt==Other.PriorReceipt &&
        Life==Other.Life && VitalityReceipt==Other.VitalityReceipt && Sequence==Other.Sequence &&
        AbilityRevision==Other.AbilityRevision && Equipment==Other.Equipment && Costs==Other.Costs &&
        CurrentHp==Other.CurrentHp && PreviousMaximum==Other.PreviousMaximum && NextMaximum==Other.NextMaximum;
}

bool FOGCharacterVersionMechanics::ReadEquipment(IOGWorldStore& Store,const FOGCharacterManifestationRecord& Copy,
    const UOGCharacterVersionTransitionDefinition& Rule,int64 Tick,FOGEquipmentCatalog& Catalog,
    TArray<FOGVersionEquipmentProjection>& Out,FString& Error)
{
    Out.Reset();
    TArray<FOGEquipmentBindingRecord> Bindings;
    if (!Store.ListEquipmentBindings(Copy.ManifestationId,Bindings,Error)) return false;
    if (Bindings.IsEmpty()) return true;
    if (!FOGEquipmentCatalog::LoadInstalled(Catalog,Error,false)) return false;
    Bindings.Sort([](const auto& A,const auto& B){return A.SlotId.Value<B.SlotId.Value;});
    auto Next=Copy; Next.ActiveVersionId=Rule.ToVersionId;
    TSet<FOGEntityId> Items;
    TSet<FOGContentId> Before,After;
    const auto Slot=[&](const FOGContentId& Version,const FOGContentId& Id)
    {
        return Catalog.Slots.FindByPredicate([&](const auto& S)
        {return S.IdentityId==Copy.IdentityId && S.VersionId==Version && S.SlotId==Id;});
    };
    for (const auto& Binding:Bindings)
    {
        if (!FOGPhysicalItemStack::RequireExclusiveEquipmentClaim(Store,Binding,Error)) return false;
        FOGVersionEquipmentProjection Row;
        Row.Item=Binding.ItemId; Row.FromSlot=Row.ToSlot=Binding.SlotId;
        Row.BindingState=Binding.StateJson;
        auto& Item=Row.Original;
        bool Found=false,Available=false;
        TArray<FOGItemModifierRecord> Modifiers;
        if (!Store.TryReadItemInstance(Row.Item,Found,Item,Error) ||
            !Store.ListItemModifiers(Row.Item,Modifiers,Error)) return false;
        if (!Found || !Row.Item.IsValid() || Item.ItemId!=Row.Item || Items.Contains(Row.Item) ||
            Binding.WearerEntityId!=Copy.ManifestationId || Before.Contains(Row.FromSlot) ||
            (Item.OwnerEntityId!=Copy.ManifestationId && Item.OwnerEntityId!=Copy.OwningRulerId) ||
            !Modifiers.IsEmpty() || !Catalog.FindRule(Copy,Row.FromSlot,Item))
        { Error=TEXT("A worn item needs its original owner, unique slot and supported equipment rule."); return false; }
        if (!FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error)) return false;
        if (!Available) { Error=TEXT("A worn item belongs to a later state of this character."); return false; }
        const auto* Move=Rule.EquipmentRelocations.FindByPredicate([&](const auto& R)
        {return R.FromSlot==Row.FromSlot && R.ItemDefinition==Item.DefinitionId;});
        if (Move)
        {
            Row.ToSlot=Move->ToSlot; Row.bCarryBindingState=Move->bCarryBindingState;
            TSharedPtr<FJsonObject> State;
            if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Row.BindingState,Error) ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Row.BindingState),State) ||
                !State || (!State->Values.IsEmpty() && !Row.bCarryBindingState))
            { Error=TEXT("The original per-slot state has no approved transfer to this form."); return false; }
            FOGItemDurabilityState Condition;
            FString Reason;
            if (!FOGItemDurabilityState::Read(Item.DurabilityStateJson,Condition,Error) ||
                !FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,Available,Reason,Error)) return false;
            if (!Available || !Condition.IsUsable())
            { Error=Available?TEXT("Restore the worn item before moving it."):Reason; return false; }
        }
        const auto* Original=Slot(Copy.ActiveVersionId,Row.FromSlot);
        const auto* Target=Slot(Next.ActiveVersionId,Row.ToSlot);
        if (!Original || !Target || After.Contains(Row.ToSlot) || !Catalog.FindRule(Next,Row.ToSlot,Item))
        { Error=TEXT("The resulting form needs a distinct compatible slot for each worn item."); return false; }
        // Player confirmation may not display the diagnostic definition-key
        // fallback used by the inventory inspector. Keep absent labels blank
        // so the Forms review can withhold an ambiguous move.
        const auto* AuthoredItem=Catalog.Items.FindByPredicate([&](const auto& Definition)
        { return Definition.DefinitionId==Item.DefinitionId; });
        Row.DisplayName=AuthoredItem?AuthoredItem->DisplayName:FString();
        Row.FromSlotDisplay=Original->DisplayName; Row.ToSlotDisplay=Target->DisplayName;
        Items.Add(Row.Item); Before.Add(Row.FromSlot); After.Add(Row.ToSlot);
        Out.Add(MoveTemp(Row));
    }
    return true;
}

bool FOGCharacterVersionMechanics::Review(UOGGameCoreSubsystem& Core,const FOGCharacterManifestationRecord& Copy,
    const UOGCharacterVersionTransitionDefinition& Rule,int64 Tick,FOGVersionMechanicsReview& Out,FString& Error)
{
    Out={}; Out.ReasonKey=TEXT("Source");
    auto* Store=Core.GetWorldStore();
    if (!Store || !Store->IsOpen() || !Core.IsCoreReady() || Tick!=Core.GetCanonicalWorldTick() ||
        !Copy.IsLiveLifecycle() || Copy.IdentityId!=Rule.IdentityId || Copy.ActiveVersionId!=Rule.FromVersionId ||
        !Rule.ValidateDefinition(Error)) return false;
    FOGCombatVitalityService Vitality(*Store);
    bool Outside=false,Found=false; FOGStoredCombatVitality Prior;
    if (!Vitality.IsOutsideCommittedEncounter(Copy.ManifestationId,Outside,Error) ||
        !Vitality.Read(Copy.ManifestationId,Found,Prior,Error)) return false;
    if (Found)
    {
        if (Prior.WorldTick>Tick || Prior.IdentityId!=Copy.IdentityId || Prior.VersionId!=Copy.ActiveVersionId)
        { Out.ReasonKey=TEXT("Changed"); return false; }
        Out.Life=Prior.LifeId; Out.VitalityReceipt=Prior.ReceiptId;
    }
    FOGEquipmentCatalog Catalog;
    if (!ReadEquipment(*Store,Copy,Rule,Tick,Catalog,Out.Equipment,Error))
    { Out.ReasonKey=TEXT("Equipment"); return false; }
    if (!Outside || OGVersionEquipment::HasParticipant(Core,Copy.ManifestationId))
    {
        Out.ReasonKey=TEXT("InEncounter");
        return !Outside && Found && FOGPreparedVersionTransition::Review(Core,Copy,Rule,Prior,Catalog,Tick,Out,Error);
    }
    Out.ReasonKey=NAME_None;
    return true;
}

bool FOGCharacterVersionMechanics::MatchesBoundary(const UOGGameCoreSubsystem& Core,const FOGEntityId& Copy,
    const FOGVersionMechanicsReview& Review)
{
    return Review.ReasonKey.IsNone() && (Review.Battle.IsValid()?
        FOGPreparedVersionTransition::Matches(Core,Copy,Review):!OGVersionEquipment::HasParticipant(Core,Copy));
}

bool FOGCharacterVersionMechanics::VerifyEquipment(IOGWorldStore& Store,const FOGEntityId& Copy,
    const FOGVersionMechanicsReview& Review,int64 Tick,FString& Error,const FOGEntityId* ExpectedTransition)
{
    TArray<FOGEquipmentBindingRecord> Worn;
    if (!Store.ListEquipmentBindings(Copy,Worn,Error)) return false;
    if (Worn.Num()!=Review.Equipment.Num())
    { Error=TEXT("The reviewed equipment count changed before publication."); return false; }
    TSet<FOGEntityId> Seen;
    for (const auto& Row:Review.Equipment)
    {
        const auto* Actual=Worn.FindByPredicate([&](const auto& B){return B.ItemId==Row.Item;});
        bool Found=false,Available=false;
        FOGItemInstanceRecord Item;
        TArray<FOGItemModifierRecord> Modifiers;
        if (!Actual || Actual->WearerEntityId!=Copy || Actual->SlotId!=Row.ToSlot || Seen.Contains(Row.Item) ||
            !Actual->StateJson.Equals(Row.BindingState,ESearchCase::CaseSensitive) ||
            !FOGPhysicalItemStack::RequireExclusiveEquipmentClaim(Store,*Actual,Error) ||
            !Store.TryReadItemInstance(Row.Item,Found,Item,Error) || !Found ||
            !Store.ListItemModifiers(Row.Item,Modifiers,Error) || !Modifiers.IsEmpty() ||
            !OGVersionEquipment::SameItem(Row.Original,Item) ||
            !FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error) || !Available)
        { if (Error.IsEmpty()) Error=TEXT("A reviewed item or its binding changed during the form change."); return false; }
        if (ExpectedTransition || Row.FromSlot==Row.ToSlot)
        {
            auto Expected=Row.Original;
            if (Row.FromSlot!=Row.ToSlot &&
                !OGVersionEquipment::StampMove(Expected,*ExpectedTransition,Tick,Error)) return false;
            if (!Item.HistoryStateJson.Equals(Expected.HistoryStateJson,ESearchCase::CaseSensitive))
            { Error=TEXT("An equipment custody receipt changed during the form change."); return false; }
        }
        Seen.Add(Row.Item);
    }
    return true;
}

bool FOGCharacterVersionMechanics::ApplyEquipment(IOGWorldStore& Store,const FOGCharacterManifestationRecord& Next,
    const FOGVersionMechanicsReview& Reviewed,const FOGEquipmentCatalog& Catalog,FOGWorldEvent& Event,
    FJsonObject& Payload,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || Event.PrimaryEntity!=Next.ManifestationId || !Event.EventId.IsValid())
    { Error=TEXT("Equipment relocation lost the reviewed character transaction."); return false; }
    // Clear only the exact moved claims inside this savepoint. This supports
    // slot cycles without silently displacing another item, even transiently.
    for (const auto& Row:Reviewed.Equipment)
        if (Row.FromSlot!=Row.ToSlot)
        {
            bool Found=false; FOGEquipmentBindingRecord Binding;
            if (!Store.TryReadEquipmentBindingByItem(Row.Item,Found,Binding,Error) || !Found ||
                Binding.ItemId!=Row.Item || Binding.WearerEntityId!=Next.ManifestationId ||
                Binding.SlotId!=Row.FromSlot || !Binding.StateJson.Equals(Row.BindingState,ESearchCase::CaseSensitive) ||
                !FOGPhysicalItemStack::RequireExclusiveEquipmentClaim(Store,Binding,Error) ||
                !Store.DeleteEquipmentBindingsForItem(Row.Item,Error)) return false;
        }
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Row:Reviewed.Equipment)
    {
        if (Row.FromSlot!=Row.ToSlot)
        {
            const auto Approved=[&](const FOGEntityId& Wearer,const FOGContentId& Slot,
                const FOGItemInstanceRecord& Actual,FString& Why)
            {
                if (Wearer!=Next.ManifestationId || Slot!=Row.ToSlot || !Catalog.FindRule(Next,Slot,Actual) ||
                    !OGVersionEquipment::SameItem(Row.Original,Actual) ||
                    !Row.Original.HistoryStateJson.Equals(Actual.HistoryStateJson,ESearchCase::CaseSensitive))
                { Why=TEXT("The original item or the authored target slot changed."); return false; }
                return true;
            };
            bool Occupied=false; FOGEquipmentBindingRecord Existing;
            if (!Store.TryReadEquipmentBinding(Next.ManifestationId,Row.ToSlot,Occupied,Existing,Error) || Occupied ||
                !FOGInventoryEquipmentService(Store).EquipItem(Next.ManifestationId,Row.ToSlot,Row.Item,Approved,Error,Event.WorldTick))
            { if (Error.IsEmpty()) Error=TEXT("The target form cannot receive a reviewed item."); return false; }
            FOGEquipmentBindingRecord Moved;
            Moved.WearerEntityId=Next.ManifestationId; Moved.SlotId=Row.ToSlot;
            Moved.ItemId=Row.Item; Moved.StateJson=Row.BindingState;
            auto Item=Row.Original;
            if (!OGVersionEquipment::StampMove(Item,Event.EventId,Event.WorldTick,Error) ||
                !Store.UpsertEquipmentBinding(Moved,Error) || !Store.UpsertItemInstance(Item,Event.WorldTick,Error)) return false;
        }
        auto Evidence=MakeShared<FJsonObject>();
        Evidence->SetStringField(TEXT("item_id"),Row.Item.ToString());
        Evidence->SetStringField(TEXT("definition_id"),Row.Original.DefinitionId.ToString());
        Evidence->SetStringField(TEXT("owner_id"),Row.Original.OwnerEntityId.ToString());
        Evidence->SetStringField(TEXT("slot_before"),Row.FromSlot.ToString());
        Evidence->SetStringField(TEXT("slot_after"),Row.ToSlot.ToString());
        Evidence->SetBoolField(TEXT("carry_binding_state"),Row.bCarryBindingState);
        Rows.Add(MakeShared<FJsonValueObject>(Evidence));
        Event.RelatedEntities.AddUnique(Row.Item);
    }
    Payload.SetArrayField(TEXT("equipment_bindings"),Rows);
    return VerifyEquipment(Store,Next.ManifestationId,Reviewed,Event.WorldTick,Error,&Event.EventId);
}
