#include "Objects/OGObjectActionService.h"

#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Objects/OGObjectOfferDefinition.h"
#include "OGStandingSupplyInternal.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGPhysicalItemStack.h"
#include "World/OGCivilizationLogisticsService.h"

namespace
{
const FName DeliveryStateKind(TEXT("merchant_delivery_state"));
const FName DeliveryEventKind(TEXT("economy.merchant_delivery"));

FOGEntityId DeliveryStateId(const FOGEntityId& Merchant,const FOGContentId& Rule)
{
    FGuid Guid;
    FGuid::ParseExact(FMD5::HashAnsiString(*(TEXT("merchant_delivery|")+Merchant.ToString()+TEXT("|")+Rule.ToString())),
        EGuidFormats::Digits,Guid);
    return FOGEntityId(Guid);
}

bool Parse(const FString& Json,TSharedPtr<FJsonObject>& Out)
{ return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Out) && Out.IsValid(); }

bool Matches(const FOGItemInstanceRecord& Item,const FOGMerchantRestockRule& Rule)
{ return Item.DefinitionId==Rule.ObjectId && Item.CurrentRankId==Rule.RankId && Item.QualityId==Rule.QualityId; }

bool ReadAnchoredAt(IOGWorldStore& Store,const FOGEntityId& Actor,const FOGEntityId& Location,
    int64 DeliveryTick,bool& At,FString& Error)
{
    At=false;
    if (!Location.IsValid()) return true; // A reality-only route is not a physical delivery endpoint.
    FOGLocationRecord Site;
    bool bSiteFound=false;
    if (!Store.TryReadLocation(Location,bSiteFound,Site,Error)) return false;
    if (!bSiteFound || Site.LatestGeometryWorldTick>DeliveryTick || !Site.bPhysicallyAccessible) return true;
    if (Actor==Location) { At=true; return true; }
    FOGWorldPresenceRecord Presence; bool Found=false;
    if (!Store.TryReadWorldPresence(Actor,Found,Presence,Error)) return false;
    // Current presence cannot prove an actor was at this endpoint before it was recorded.
    At=Found && Presence.EntityId==Actor && Presence.LocationId==Location &&
        Presence.UpdatedWorldTick>=0 && Presence.UpdatedWorldTick <= DeliveryTick;
    return true;
}

bool HasMatchingDeliveryReceipt(IOGWorldStore& Store,const FOGEntityId& Merchant,int64 Tick,
    const FString& Json,const TSharedPtr<FJsonObject>& State,bool& Matches,FString& Error)
{
    Matches=false;
    const auto IsMatching=[&](const FOGWorldEvent& Event)
    {
        return Event.EventId.IsValid() && Event.EventType==DeliveryEventKind &&
            Event.PrimaryEntity==Merchant && Event.WorldTick==Tick && Event.PayloadJson==Json;
    };
    if (State->HasField(TEXT("delivery_event_id")))
    {
        FString IdText; FGuid Guid;
        if (!State->TryGetStringField(TEXT("delivery_event_id"),IdText) ||
            !FGuid::ParseExact(IdText,EGuidFormats::DigitsWithHyphens,Guid) || !Guid.IsValid()) return true;
        bool Found=false;
        FOGWorldEvent Event;
        if (!Store.TryReadWorldEvent(FOGEntityId(Guid),Found,Event,Error)) return false;
        Matches=Found && Event.EventId==FOGEntityId(Guid) && IsMatching(Event);
        return true;
    }

    // Older deliveries atomically persisted byte-identical state and receipt
    // payloads, but did not keep the receipt ID in the state projection.
    FOGWorldEventCursor Cursor;
    while (true)
    {
        TArray<FOGWorldEvent> Events;
        FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(Merchant,DeliveryEventKind,false,64,Cursor,Events,Next,Error)) return false;
        for (const auto& Event : Events)
        {
            if (Event.WorldTick<Tick) return true;
            if (IsMatching(Event)) { Matches=true; return true; }
        }
        if (!Next.EventId.IsValid()) return true;
        if (Cursor.EventId.IsValid() && (Next.WorldTick>Cursor.WorldTick ||
            (Next.WorldTick==Cursor.WorldTick && Next.EventId.ToString()>=Cursor.EventId.ToString())))
        {
            Error=TEXT("Merchant delivery receipt history did not advance.");
            return false;
        }
        Cursor=Next;
    }
}

bool ReadDeliveryTick(IOGWorldStore& Store,const FOGEntityId& Id,const FOGEntityId& Merchant,
    const FOGContentId& Rule,int64& Last,FString& Error)
{
    bool Found=false; FName Kind; FString Json; int64 Revision=0;
    Last=-1;
    if (!Store.TryReadEntity(Id,Found,Kind,Json,Revision,Error)) return false;
    if (!Found) return true;
    TSharedPtr<FJsonObject> State; FString MerchantText,RuleText,TickText;
    if (Kind==DeliveryStateKind && Parse(Json,State) &&
        State->TryGetStringField(TEXT("merchant_id"),MerchantText) && MerchantText==Merchant.ToString() &&
        State->TryGetStringField(TEXT("restock_id"),RuleText) && RuleText==Rule.ToString() &&
        State->TryGetStringField(TEXT("last_delivery_tick_exact"),TickText) &&
        LexTryParseString(Last,*TickText) && Last>=0 && LexToString(Last)==TickText)
    {
        bool Matches=false;
        if (!HasMatchingDeliveryReceipt(Store,Merchant,Last,Json,State,Matches,Error)) return false;
        if (Matches) return true;
    }
    Error=TEXT("The saved merchant delivery record does not match this stock allocation.");
    return false;
}

bool EligibleSupplier(IOGWorldStore& Store,const FOGMerchantRestockRule& Rule,bool& Eligible,FString& Error)
{
    bool Found=false; FName Kind; FString Json; int64 Revision=0;
    if (!Store.TryReadEntity(Rule.SupplierId,Found,Kind,Json,Revision,Error)) return false;
    Eligible=false;
    if (!Found || Kind!=Rule.SupplierKind || Kind==TEXT("ruler") || Json.Contains(TEXT("\"diagnosticFixture\""))) return true;
    FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(Rule.SupplierId,Found,Copy,Error)) return false;
    Eligible=!Found;
    return true;
}

bool ProvePreviousConsignment(IOGWorldStore& Store,const FOGEntityId& Merchant,const FOGEntityId& ShipmentId,
    const FString& Supplier,int64 Last,const TSharedPtr<FJsonObject>& Shipment,const TSharedPtr<FJsonObject>& Record,FString& Error)
{
    FString Receipt,Amount; FGuid Guid; int32 Units=0;
    if (!Shipment->TryGetStringField(TEXT("departure_receipt_id"),Receipt) || !FGuid::Parse(Receipt,Guid) ||
        !Guid.IsValid() || !Record->TryGetStringField(TEXT("physical_units_exact"),Amount) ||
        !LexTryParseString(Units,*Amount) || Units<=0 || LexToString(Units)!=Amount)
    { Error=TEXT("The preceding consignment lost its exact outbound lot."); return false; }
    FOGWorldEvent Event; bool Found=false;
    if (!Store.TryReadWorldEvent(FOGEntityId(Guid),Found,Event,Error)) return false;
    TSharedPtr<FJsonObject> Departure; FString Source,Destination,Subject;
    const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
    if (!Found || Event.PrimaryEntity!=ShipmentId || Event.EventType!=TEXT("logistics.departed") ||
        Event.WorldTick!=Last || !Parse(Event.PayloadJson,Departure) ||
        !Departure->TryGetStringField(TEXT("shipment_id"),Subject) || Subject!=ShipmentId.ToString() ||
        !Departure->TryGetStringField(TEXT("source_owner_id"),Source) || Source!=Supplier ||
        !Departure->TryGetStringField(TEXT("destination_owner_id"),Destination) || Destination!=Merchant.ToString() ||
        !Departure->TryGetArrayField(TEXT("physical_item_ids"),Items) || !Items || Items->Num()!=Units)
    { Error=TEXT("The preceding consignment does not match its physical departure."); return false; }
    return true;
}
}

/** One synchronous reader per side in the same restock savepoint. Stop
 * fetching as soon as the authored shelf or dispatch allowance is satisfied. */
struct FOGMerchantLotReader final
{
    FOGEntityId After;
    int32 Index=0;
    bool bDone=false;
    bool Read(const IOGWorldStore& Store,const FOGEntityId& Owner,const FOGMerchantRestockRule& Rule,
        TArray<FOGItemInstanceRecord>& Page,const FOGItemInstanceRecord*& Out,FString& Error)
    {
        Out=nullptr;
        if (Index==Page.Num() && !bDone)
        {
            Page.Reset(); Index=0;
            FOGEntityId Next; bool Indexed=false;
            if (!Store.ListMerchantStockPage(Owner,Rule.ObjectId,Rule.RankId,Rule.QualityId,After,
                64,Page,Next,Indexed,Error)) return false;
            if (!Indexed)
            {
                if (After.IsValid()) { Error=TEXT("Merchant stock changed its ordering during custody review."); return false; }
                if (!Store.ListItemInstancesByOwner(Owner,Page,Error)) return false;
                if (Owner==Rule.SupplierId)
                    Page.Sort([](const auto& A,const auto& B){return A.ItemId.ToString()<B.ItemId.ToString();});
            }
            if (Next.IsValid() && (Page.IsEmpty() || Page.Last().ItemId!=Next ||
                (After.IsValid() && Next.ToString()<=After.ToString())))
            { Error=TEXT("Physical merchant stock paging did not advance."); return false; }
            After=Next; bDone=!Next.IsValid();
        }
        if (Page.IsValidIndex(Index)) Out=&Page[Index++];
        return true;
    }
};

bool FOGObjectActionService::RestockOffers(const UOGObjectOfferDefinition& Profile,const FOGEntityId& Merchant,
    int64 Tick,FString& Error)
{
    return RestockInScope(Profile,Merchant,Tick,Error,nullptr);
}

bool FOGObjectActionService::RestockInScope(const UOGObjectOfferDefinition& Profile,const FOGEntityId& Merchant,
    int64 Tick,FString& Error,FOGStandingSupplyTurn* Turn)
{
    Error.Reset();
    if (Profile.RestockRules.IsEmpty()) return true;
    if (!IsInGameThread() || !Merchant.IsValid() || Tick<0 || !Profile.ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("Merchant restock needs a valid canonical market and source profile."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    if (!Library || !Profile.ValidateResolvedReferences([&](FName System,const FOGContentId& Id)
        { return Library->Resolve(System,Id); },Error)) return false;
    if (!Store.BeginTransaction(Error)) return false;
    auto Rollback=[&](){FString Ignored; Store.RollbackTransaction(Ignored); return false;};

    bool Found=false; FName MerchantKind; FString MerchantState; int64 Revision=0;
    if (!Store.TryReadEntity(Merchant,Found,MerchantKind,MerchantState,Revision,Error) || !Found ||
        MerchantState.Contains(TEXT("\"diagnosticFixture\"")))
    { if (Error.IsEmpty()) Error=TEXT("The actual production merchant is unavailable."); return Rollback(); }

    const auto* Network=Cast<UOGStandingSupplyProfile>(&Profile);
    for (const auto& Rule:Profile.RestockRules)
    {
        const bool Managed=Network && Network->ProviderManagedRestocks.Contains(Rule.RestockId);
        // A browse action cannot run a supplier's independent contract; a
        // provider turn cannot apply any other allocation at this outlet.
        if (Turn ? (!Managed || Rule.RestockId!=Turn->Agreement.RestockId ||
                Merchant!=Turn->Agreement.MerchantId || Profile.DefinitionId!=Turn->Agreement.MerchantProfileId) : Managed) continue;
        const auto& Offer=*Profile.Offers.FindByPredicate([&](const auto& Row){return Row.ActionId==Rule.OfferActionId;});
        const auto* Action=CastChecked<UOGObjectActionDefinition>(Library->Resolve(TEXT("object_action"),Offer.ActionId));
        if (Action->CounterpartyEntityKind!=MerchantKind || Merchant==Rule.SupplierId ||
            Tick<Offer.OpensTick || (Offer.ClosesTick>=0 && Tick>=Offer.ClosesTick)) continue;
        bool ActiveAllocation=false;
        if (!ReadActiveAuthoredAllocation(Merchant,Offer,Tick,ActiveAllocation,Error)) return Rollback();
        if (!ActiveAllocation) continue;
        const auto StateId=DeliveryStateId(Merchant,Rule.RestockId);
        int64 Last=-1;
        if (!ReadDeliveryTick(Store,StateId,Merchant,Rule.RestockId,Last,Error)) return Rollback();
        if (Turn && Last<=Tick) Turn->LastDispatch=Last;
        if (Last>=0 && (Tick<Last || Tick-Last<Rule.DeliveryIntervalTicks)) continue;
        FString Saved; FName SavedKind; int64 SavedRevision=0;
        if (!Store.TryReadEntity(StateId,Found,SavedKind,Saved,SavedRevision,Error)) return Rollback();
        if (Found)
        {
            TSharedPtr<FJsonObject> Previous; FString ShipmentText; FGuid ShipmentGuid;
            if (!Parse(Saved,Previous)) return Rollback();
            FString DispatchStatus;
            Previous->TryGetStringField(TEXT("state"),DispatchStatus);
            if (Previous->HasField(TEXT("shipment_id")) || DispatchStatus==TEXT("dispatched"))
            {
                if (!Previous->TryGetStringField(TEXT("shipment_id"),ShipmentText) ||
                    !FGuid::Parse(ShipmentText,ShipmentGuid) || !ShipmentGuid.IsValid())
                { Error=TEXT("A recorded dispatch lost its shipment identity."); return Rollback(); }
                FName ShipmentKind; FString ShipmentJson; int64 ShipmentRevision=0;
                if (!Store.TryReadEntity(FOGEntityId(ShipmentGuid),Found,ShipmentKind,ShipmentJson,ShipmentRevision,Error)) return Rollback();
                TSharedPtr<FJsonObject> Shipment;
                if (!Found || ShipmentKind!=TEXT("logistics_shipment") || !Parse(ShipmentJson,Shipment))
                { Error=TEXT("The merchant's actual replenishment shipment is missing."); return Rollback(); }
                FString Status,Supplier,Owner,CreatedText,UpdatedText; int64 Created=-1,Updated=-1;
                if (!Previous->TryGetStringField(TEXT("supplier_id"),Supplier) ||
                    !Shipment->TryGetStringField(TEXT("owner_id"),Owner) || Supplier!=Owner ||
                    !Shipment->TryGetStringField(TEXT("created_tick"),CreatedText) || !LexTryParseString(Created,*CreatedText) ||
                    LexToString(Created)!=CreatedText || Created!=Last ||
                    !Shipment->TryGetStringField(TEXT("updated_tick"),UpdatedText) || !LexTryParseString(Updated,*UpdatedText) ||
                    LexToString(Updated)!=UpdatedText || Updated<Created ||
                    !Shipment->TryGetStringField(TEXT("status"),Status))
                { Error=TEXT("The retained shipment no longer matches its dispatch authority."); return Rollback(); }
                if (Updated>Tick) continue; // A later arrival cannot release this earlier allocation.
                if (Status!=TEXT("delivered") && Status!=TEXT("returned") && Status!=TEXT("lost") && Status!=TEXT("captured")) continue;
                if (Previous->HasField(TEXT("provider_supply_id")) &&
                    !ProvePreviousConsignment(Store,Merchant,FOGEntityId(ShipmentGuid),Supplier,Last,Shipment,Previous,Error)) return Rollback();
            }
        }
        bool Eligible=false;
        if (!EligibleSupplier(Store,Rule,Eligible,Error)) return Rollback();
        if (!Eligible) continue;
        FOGLogisticsRouteRecord Route;
        if (!Store.TryReadLogisticsRoute(Rule.RouteId,Found,Route,Error)) return Rollback();
        if (!Found || Route.LatestKnownWorldTick>Tick || Route.Status!=TEXT("open") || Route.Capacity.GetSign()<=0) continue;
        if (Turn && (Route.OwnerEntityId!=Rule.SupplierId ||
            Route.TransportCapabilityId!=Turn->Agreement.TransportDefinitionId)) continue;
        const auto* Mechanism=Cast<UOGTransportDefinition>(Library->Resolve(TEXT("world.transport"),Route.TransportCapabilityId));
        if (!Mechanism || !Mechanism->ValidateDefinition(Error)) return Rollback();
        const auto* Load=Mechanism->Plan.ObjectLoads.FindByPredicate([&](const auto& Row){return Row.ObjectId==Rule.ObjectId;});
        if (!Load || FOGLargeNumber::Compare(Load->LoadPerUnit,Rule.RouteLoadPerItem)!=0)
        { Error=TEXT("Merchant replenishment requires the installed route's exact physical object load rule."); return Rollback(); }
        bool AtOrigin=false,AtDestination=false;
        if (!ReadAnchoredAt(Store,Rule.SupplierId,Route.OriginLocationId,Tick,AtOrigin,Error) ||
            !ReadAnchoredAt(Store,Merchant,Route.DestinationLocationId,Tick,AtDestination,Error)) return Rollback();
        if (!AtOrigin || !AtDestination) continue;
        TArray<FOGItemInstanceRecord> Stock;
        FOGMerchantLotReader Receiving;
        int32 OnHand=0; bool CurrentStockProven=true;
        while (OnHand<Rule.MaximumOnHand)
        {
            const FOGItemInstanceRecord* Current=nullptr;
            if (!Receiving.Read(Store,Merchant,Rule,Stock,Current,Error)) return Rollback();
            if (!Current) break;
            const auto& Item=*Current;
            if (Item.OwnerEntityId!=Merchant || !Matches(Item,Rule)) continue;
            bool Available=false,Equipped=false; FOGEquipmentBindingRecord Binding;
            if (!FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error) ||
                !Store.TryReadEquipmentBindingByItem(Item.ItemId,Equipped,Binding,Error)) return Rollback();
            if (!Available) { CurrentStockProven=false; break; }
            if (Equipped) continue;
            FString Reason;
            if (!FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,Available,Reason,Error)) return Rollback();
            if (!Available) continue;
            FOGContainerContentRecord Placement;
            if (!FOGPhysicalItemStack::Read(Store,Item,Placement,Error)) return Rollback();
            OnHand+=static_cast<int32>(FMath::Min<int64>(Placement.Amount,Rule.MaximumOnHand-OnHand));
        }
        Stock.Reset();
        if (!CurrentStockProven) continue;
        const int32 Limit=FMath::Min(Rule.MaximumPerDelivery,Rule.MaximumOnHand-OnHand);
        if (Limit<=0) continue;
        const FOGEntityId Provider=Rule.TransportProviderId.IsValid()?Rule.TransportProviderId:Rule.SupplierId;
        int32 CanCarry=0;
        if (!FOGCivilizationLogisticsService(Store).MerchantShipmentLimit(Route,Mechanism->Plan,Provider,
            Load->LoadPerUnit,Limit,Tick,CanCarry,Error)) return Rollback();
        if (!CanCarry) continue;
        TArray<FOGItemInstanceRecord> Supply;
        FOGMerchantLotReader Sending;
        FOGShipmentRequest Request; Request.OwnerId=Rule.SupplierId; Request.DestinationOwnerId=Merchant;
        Request.ProviderId=Provider;
        Request.RouteIds={Rule.RouteId}; int32 Selected=0; FOGLargeNumber ReservedLoad;
        int64 ToRetain=Turn?Turn->Agreement.RetainedSupplierUnits:0;
        while (Selected<CanCarry)
        {
            const FOGItemInstanceRecord* Current=nullptr;
            if (!Sending.Read(Store,Rule.SupplierId,Rule,Supply,Current,Error)) return Rollback();
            if (!Current) break;
            const auto& Item=*Current;
            if (Item.OwnerEntityId!=Rule.SupplierId || !Matches(Item,Rule)) continue;
            bool Available=false,Equipped=false; FOGEquipmentBindingRecord Binding;
            if (!FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error) ||
                !Store.TryReadEquipmentBindingByItem(Item.ItemId,Equipped,Binding,Error)) return Rollback();
            if (!Available || Equipped) continue;
            FString Reason;
            if (!FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,Available,Reason,Error)) return Rollback();
            if (!Available) continue;
            FOGContainerContentRecord Placement;
            if (!FOGPhysicalItemStack::Read(Store,Item,Placement,Error)) return Rollback();
            const int64 Retained=FMath::Min(ToRetain,Placement.Amount);
            ToRetain-=Retained;
            const int32 Units=static_cast<int32>(FMath::Min<int64>(Placement.Amount-Retained,CanCarry-Selected));
            if (Units<=0) continue;
            FOGLargeNumber Next;
            if (Units==1)
            {
                if (!FOGLargeNumber::TryAccumulate(ReservedLoad,Load->LoadPerUnit,Next)) return Rollback();
            }
            else
            {
                FOGLargeNumber Batch;
                if (!FOGLargeNumber::TryMultiplyByInt64Exact(Load->LoadPerUnit,Units,Batch) ||
                    !FOGLargeNumber::TryAccumulate(ReservedLoad,Batch,Next)) return Rollback();
            }
            if (FOGLargeNumber::Compare(Next,Route.Capacity)>0)
            { Error=TEXT("A merchant stock batch exceeded its actual carrying allowance."); return Rollback(); }
            ReservedLoad=MoveTemp(Next);
            FOGShipmentPhysicalCargo Cargo; Cargo.ItemId=Item.ItemId; Cargo.Units=Units;
            Request.PhysicalCargo.Add(Cargo); Selected+=Units;
        }
        Supply.Reset();
        if (Request.PhysicalCargo.IsEmpty()) continue;
        if (Turn)
        {
            Turn->bProposed=true;
            if (Turn->bAssess) continue;
        }
        FOGEntityId Shipment; int64 Due=0; FString Unavailable;
        // Capacity, fuel and capability are rechecked by the actual shipment service in its savepoint.
        FOGCanonicalTransactionFrame Before;
        const bool HaveFrame=Store.TryGetActiveTransactionFrame(Before);
        if (!FOGCivilizationLogisticsService(Store).StartShipment(Request,Tick,Shipment,Due,Unavailable))
        {
            FOGCanonicalTransactionFrame After;
            if (!Store.IsWriteTransactionActive() || (HaveFrame && (!Store.TryGetActiveTransactionFrame(After) || Before!=After)))
            { Error=TEXT("The failed departure did not restore its provider's transaction."); return Rollback(); }
            continue;
        }
        const auto DeliveryId=FOGEntityId::NewId(); auto Receipt=MakeShared<FJsonObject>();
        Receipt->SetStringField(TEXT("delivery_event_id"),DeliveryId.ToString());
        Receipt->SetStringField(TEXT("merchant_id"),Merchant.ToString());
        Receipt->SetStringField(TEXT("supplier_id"),Rule.SupplierId.ToString());
        Receipt->SetStringField(TEXT("restock_id"),Rule.RestockId.ToString());
        Receipt->SetStringField(TEXT("offer_id"),Rule.OfferActionId.ToString());
        Receipt->SetStringField(TEXT("route_id"),Rule.RouteId.ToString());
        Receipt->SetStringField(TEXT("shipment_id"),Shipment.ToString());
        Receipt->SetStringField(TEXT("state"),TEXT("dispatched"));
        Receipt->SetStringField(TEXT("last_delivery_tick_exact"),LexToString(Tick));
        Receipt->SetStringField(TEXT("expected_arrival_tick_exact"),LexToString(Due));
        Receipt->SetStringField(TEXT("physical_units_exact"),LexToString(Selected));
        if (Turn)
        {
            Receipt->SetStringField(TEXT("provider_supply_id"),Turn->Program.ToString());
            Receipt->SetStringField(TEXT("supplier_publication_id"),Turn->SupplierPublication.ToString());
            Receipt->SetStringField(TEXT("merchant_publication_id"),Turn->MerchantPublication.ToString());
            Turn->Delivery=DeliveryId; Turn->Shipment=Shipment; Turn->Released=Selected; Turn->LastDispatch=Tick;
        }
        FOGWorldEvent Event; Event.EventId=DeliveryId; Event.EventType=DeliveryEventKind;
        Event.WorldTick=Tick; Event.PrimaryEntity=Merchant; Event.RelatedEntities={Rule.SupplierId,Rule.RouteId,Shipment}; Event.bChronicleEligible=true;
        if (!FJsonSerializer::Serialize(Receipt,TJsonWriterFactory<>::Create(&Event.PayloadJson)) ||
            !Store.UpsertEntity(StateId,DeliveryStateKind,Tick,Event.PayloadJson,Error) || !Store.AppendWorldEvent(Event,Error)) return Rollback();
    }
    if (!Store.CommitTransaction(Error)) return Rollback();
    return true;
}
