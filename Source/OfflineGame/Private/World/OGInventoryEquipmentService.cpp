#include "World/OGInventoryEquipmentService.h"
#include "World/OGItemDurabilityState.h"
#include "World/OGPhysicalItemStack.h"
#include "World/OGEquipmentGameplayService.h"
#include "World/OGCharacterWorldStateService.h"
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
    bool CustodyAvailable=false; FString CustodyReason;
    if (!FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,CustodyAvailable,CustodyReason,OutError)) return false;
    if (!CustodyAvailable) { OutError=MoveTemp(CustodyReason); return false; }
    bool CurrentAtTick=false;
    if (!FOGPhysicalItemStack::ReadAvailableAt(Item,WorldTick,CurrentAtTick,OutError)) return false;
    if (!CurrentAtTick) { OutError=TEXT("Item transfer cannot precede its actual physical history."); return false; }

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
    FString& OutError,TOptional<int64> WorldTick)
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

    bool CustodyAvailable=false; FString CustodyReason;
    if (!FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,CustodyAvailable,CustodyReason,OutError)) return false;
    if (!CustodyAvailable) { OutError=MoveTemp(CustodyReason); return false; }
    bool HasPrevious=false; FOGEquipmentBindingRecord Previous;
    if (!Store.TryReadEquipmentBinding(WearerEntityId,SlotId,HasPrevious,Previous,OutError)) return false;
    if (HasPrevious && Previous.ItemId!=ItemId)
    {
        FOGItemInstanceRecord PreviousItem;
        if (!Store.TryReadItemInstance(Previous.ItemId,bFound,PreviousItem,OutError)) return false;
        if (!bFound) { OutError=TEXT("The occupied equipment slot has no actual physical item."); return false; }
        if (!FOGPhysicalItemStack::ReadCustodyAvailability(Store,PreviousItem,CustodyAvailable,CustodyReason,OutError)) return false;
        if (!CustodyAvailable) { OutError=MoveTemp(CustodyReason); return false; }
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
    bool bLawfulOwner=Item.OwnerEntityId==WearerEntityId ||
        (bManifestationFound && Owned.OwningRulerId==Item.OwnerEntityId);
    if (!bLawfulOwner && !FOGCharacterWorldStateService(Store).CanManageIndividual(
        Item.OwnerEntityId,WearerEntityId,MAX_int64,NAME_None,bLawfulOwner,OutError)) return false;
    if (!bLawfulOwner)
    {
        OutError = TEXT("Equipment owner mismatch: item does not belong to wearer or owning Ruler.");
        return false;
    }
    bool BodyCompatible=false;
    if (!FOGEquipmentGameplayService(Store).CanAttach(WearerEntityId,Item,SlotId,WorldTick,BodyCompatible,OutError)) return false;
    if (!BodyCompatible) { OutError=TEXT("The actual body and circumstances do not support this equipment attachment."); return false; }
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

namespace
{
constexpr TCHAR PracticeReceiptKey[] = TEXT("practice_source_event_id");

bool DecodePracticeObject(const FString& Text, TSharedPtr<FJsonObject>& Object)
{
    return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Object) && Object.IsValid();
}

bool ExactPracticeBalance(const TSharedPtr<FJsonObject>& Receipt, const TCHAR* Field, int64& Value)
{
    FString Exact;
    return Receipt->HasTypedField<EJson::String>(Field) && Receipt->TryGetStringField(Field,Exact) &&
        LexTryParseString(Value,*Exact) && Exact == LexToString(Value) && Value >= 0;
}

bool VerifyPracticeReceipt(const FOGEquipmentProficiencyRecord& Record, const FOGWorldEvent& Event, FString& Error)
{
    TSharedPtr<FJsonObject> Receipt;
    FString Ruler, Owner, Id, Tool, Grade;
    FGuid ToolGuid;
    int64 Before=0, After=0;
    if (!Event.EventId.IsValid() || Event.EventType != TEXT("object_action_applied") ||
        !Event.PrimaryEntity.IsValid() || Event.WorldTick < 0 || Event.WorldTick != Record.UpdatedWorldTick ||
        !Event.RelatedEntities.Contains(Record.OwnerEntityId) || !DecodePracticeObject(Event.PayloadJson,Receipt) ||
        !Receipt->TryGetStringField(TEXT("ruler_id"),Ruler) || Ruler != Event.PrimaryEntity.ToString() ||
        !Receipt->TryGetStringField(TEXT("practicing_manifestation_id"),Owner) || Owner != Record.OwnerEntityId.ToString() ||
        !Receipt->TryGetStringField(TEXT("proficiency_id"),Id) || Id != Record.ProficiencyId.ToString() ||
        !Receipt->TryGetStringField(TEXT("practice_tool_id"),Tool) || !FGuid::Parse(Tool,ToolGuid) || !ToolGuid.IsValid() ||
        !Receipt->TryGetStringField(TEXT("practice_grade_after"),Grade) || Grade != Record.GradeId.ToString() ||
        !ExactPracticeBalance(Receipt,TEXT("practice_value_before_exact"),Before) ||
        !ExactPracticeBalance(Receipt,TEXT("practice_value_after_exact"),After) ||
        After <= Before || After != Record.ProficiencyValue)
    { Error=TEXT("Retained equipment practice does not match its canonical action outcome."); return false; }
    const FOGEntityId ToolId(ToolGuid);
    if (!Event.RelatedEntities.Contains(ToolId))
    { Error=TEXT("Retained practice action does not identify its actual tool."); return false; }
    return true;
}
}

bool FOGInventoryEquipmentService::ReadVerifiedProficiency(const FOGEntityId& Owner, const FOGContentId& Id,
    bool& bFound, FOGEquipmentProficiencyRecord& Out, FString& Error) const
{
    if (!Store.TryReadEquipmentProficiency(Owner,Id,bFound,Out,Error)) return false;
    if (!bFound) return true;
    if (Out.OwnerEntityId != Owner || Out.ProficiencyId != Id)
    { Error=TEXT("Retained equipment proficiency has mismatched ownership."); return false; }
    TSharedPtr<FJsonObject> State;
    if (!DecodePracticeObject(Out.StateJson,State))
    { Error=TEXT("Retained equipment proficiency state is invalid."); return false; }
    if (State->HasField(TEXT("equipment_practice_receipt_id")))
    {
        FString Source; FGuid Guid;
        if (!State->TryGetStringField(TEXT("equipment_practice_receipt_id"),Source) || !FGuid::Parse(Source,Guid) || !Guid.IsValid())
        { Error=TEXT("Combat equipment practice has invalid causal identity."); return false; }
        FOGWorldEvent Event; bool HasEvent=false; TSharedPtr<FJsonObject> Payload;
        FString Proficiency,Value,Stage; int64 ExactValue=-1;
        if (!Store.TryReadWorldEvent(FOGEntityId(Guid),HasEvent,Event,Error)) return false;
        if (!HasEvent || Event.EventType!=TEXT("equipment.practice_applied") || Event.PrimaryEntity!=Owner ||
            Event.WorldTick!=Out.UpdatedWorldTick || !DecodePracticeObject(Event.PayloadJson,Payload) ||
            !Payload->TryGetStringField(TEXT("proficiency_id"),Proficiency) || FOGContentId(Proficiency)!=Id ||
            !Payload->TryGetStringField(TEXT("proficiency_after_exact"),Value) || !LexTryParseString(ExactValue,*Value) ||
            LexToString(ExactValue)!=Value || ExactValue!=Out.ProficiencyValue ||
            !Payload->TryGetStringField(TEXT("proficiency_grade_id"),Stage) || FOGContentId(Stage)!=Out.GradeId)
        { Error=TEXT("Combat equipment proficiency differs from its actual committed use."); return false; }
        if (!FOGEquipmentGameplayService(Store).VerifyProjectilePracticeReceipt(Event,Error)) return false;
        return true;
    }
    // Old proficiency and independent authorized grants lack a PracticeReceiptKey.
    if (!State->HasField(PracticeReceiptKey)) return true;
    FString Source; FGuid Guid;
    if (!State->HasTypedField<EJson::String>(PracticeReceiptKey) || !State->TryGetStringField(PracticeReceiptKey,Source) ||
        !FGuid::Parse(Source,Guid) || !Guid.IsValid())
    { Error=TEXT("Retained equipment practice has invalid source identity."); return false; }
    const FOGEntityId ReceiptId(Guid);
    FOGWorldEvent Event; bool bHasEvent=false;
    if (!Store.TryReadWorldEvent(ReceiptId,bHasEvent,Event,Error)) return false;
    if (!bHasEvent || Event.EventId != ReceiptId)
    { Error=TEXT("Retained equipment practice has no canonical action outcome."); return false; }
    return VerifyPracticeReceipt(Out,Event,Error);
}

bool FOGInventoryEquipmentService::SetPracticeProficiency(FOGEquipmentProficiencyRecord Record,
    const FOGEntityId& ReceiptId, FString& Error)
{
    if (!Store.IsWriteTransactionActive())
    { Error=TEXT("Equipment practice must commit with its action."); return false; }
    FOGWorldEvent Event; bool bFound=false;
    if (!Store.TryReadWorldEvent(ReceiptId,bFound,Event,Error)) return false;
    if (!bFound || Event.EventId != ReceiptId)
    { Error=TEXT("Equipment practice requires the stored action outcome."); return false; }
    if (!VerifyPracticeReceipt(Record,Event,Error)) return false;
    TSharedPtr<FJsonObject> State;
    if (!DecodePracticeObject(Record.StateJson,State))
    { Error=TEXT("Equipment proficiency state is invalid."); return false; }
    State->SetStringField(PracticeReceiptKey,Event.EventId.ToString());
    FString PreviousCombatPractice;
    if (State->TryGetStringField(TEXT("equipment_practice_receipt_id"),PreviousCombatPractice))
        State->SetStringField(TEXT("prior_equipment_practice_receipt_id"),PreviousCombatPractice);
    State->RemoveField(TEXT("equipment_practice_receipt_id"));
    if (!FJsonSerializer::Serialize(State.ToSharedRef(),TJsonWriterFactory<>::Create(&Record.StateJson))) return false;
    return SetProficiency(Record,Error);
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
