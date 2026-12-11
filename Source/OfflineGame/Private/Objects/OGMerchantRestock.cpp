#include "Objects/OGObjectActionService.h"

#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Objects/OGObjectOfferDefinition.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGPhysicalItemStack.h"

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
    At=Found && Presence.LocationId==Location && Presence.UpdatedWorldTick <= DeliveryTick;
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
}

bool FOGObjectActionService::RestockOffers(const UOGObjectOfferDefinition& Profile,const FOGEntityId& Merchant,
    int64 Tick,FString& Error)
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

    TMap<FOGEntityId,FOGLargeNumber> UsedRouteLoad;
    for (const auto& Rule:Profile.RestockRules)
    {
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
        if (Last>=0 && (Tick<Last || Tick-Last<Rule.DeliveryIntervalTicks)) continue;
        bool Eligible=false;
        if (!EligibleSupplier(Store,Rule,Eligible,Error)) return Rollback();
        if (!Eligible) continue;
        FOGLogisticsRouteRecord Route;
        if (!Store.TryReadLogisticsRoute(Rule.RouteId,Found,Route,Error)) return Rollback();
        if (!Found || Route.LatestKnownWorldTick > Tick || Route.Status!=TEXT("open") || Route.Capacity.GetSign()<=0) continue;
        bool AtOrigin=false,AtDestination=false;
        if (!ReadAnchoredAt(Store,Rule.SupplierId,Route.OriginLocationId,Tick,AtOrigin,Error) ||
            !ReadAnchoredAt(Store,Merchant,Route.DestinationLocationId,Tick,AtDestination,Error)) return Rollback();
        if (!AtOrigin || !AtDestination) continue;

        TArray<FOGItemInstanceRecord> Stock;
        if (!Store.ListItemInstancesByOwner(Merchant,Stock,Error)) return Rollback();
        int32 OnHand=0;
        bool bCurrentStockProven=true;
        for (const auto& Item:Stock)
        {
            if (Item.OwnerEntityId!=Merchant || !Matches(Item,Rule)) continue;
            bool bAvailable=false;
            if (!FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,bAvailable,Error)) return Rollback();
            // This later saved custody is not proof the merchant had no
            // stock earlier; don't convert ambiguity into a real delivery.
            if (!bAvailable) { bCurrentStockProven=false; break; }
            // Equipped property is not saleable stock, as in the actual exchange.
            bool Equipped=false; FOGEquipmentBindingRecord Binding;
            if (!Store.TryReadEquipmentBindingByItem(Item.ItemId,Equipped,Binding,Error)) return Rollback();
            if (Equipped) continue;
            FOGContainerContentRecord Placement;
            if (!FOGPhysicalItemStack::Read(Store,Item,Placement,Error)) return Rollback();
            // The authored stock target is an int32 unit count, while a saved stack can be much larger.
            OnHand+=static_cast<int32>(FMath::Min<int64>(Placement.Amount,Rule.MaximumOnHand-OnHand));
            if (OnHand==Rule.MaximumOnHand) break;
        }
        if (!bCurrentStockProven) continue;
        const int32 Limit=FMath::Min(Rule.MaximumPerDelivery,Rule.MaximumOnHand-OnHand);
        if (Limit<=0) continue;

        TArray<FOGItemInstanceRecord> Supply;
        if (!Store.ListItemInstancesByOwner(Rule.SupplierId,Supply,Error)) return Rollback();
        Supply.Sort([](const auto& A,const auto& B){return A.ItemId.ToString()<B.ItemId.ToString();});
        const FOGEntityId DeliveryId=FOGEntityId::NewId();
        TArray<TSharedPtr<FJsonValue>> Moved;
        TArray<FOGEntityId> Related={Rule.SupplierId,Rule.RouteId};
        auto& RouteLoad=UsedRouteLoad.FindOrAdd(Rule.RouteId);
        for (const auto& Item:Supply)
        {
            if (Moved.Num()>=Limit) break;
            if (Item.OwnerEntityId!=Rule.SupplierId || !Matches(Item,Rule)) continue;
            bool bAvailable=false;
            if (!FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,bAvailable,Error)) return Rollback();
            if (!bAvailable) continue;
            bool Equipped=false; FOGEquipmentBindingRecord Binding;
            if (!Store.TryReadEquipmentBindingByItem(Item.ItemId,Equipped,Binding,Error)) return Rollback();
            if (Equipped) continue;
            FOGContainerContentRecord Placement;
            if (!FOGPhysicalItemStack::Read(Store,Item,Placement,Error)) return Rollback();
            const auto Available=FMath::Min<int64>(Placement.Amount,Limit-Moved.Num());
            auto Load=RouteLoad;
            int32 Units=0;
            while (Units<Available)
            {
                // A rounded projection can silently lose a smaller shipment
                // after a larger one has filled the same exact route.
                FOGLargeNumber NextLoad;
                if (!FOGLargeNumber::TryAccumulate(Load,Rule.RouteLoadPerItem,NextLoad))
                { Error=TEXT("Cannot accumulate exact merchant delivery load."); return Rollback(); }
                if (FOGLargeNumber::Compare(NextLoad,Route.Capacity)>0) break;
                Load=NextLoad;
                ++Units;
            }
            if (Units==0) break;
            TArray<FOGEntityId> Received;
            if (!FOGPhysicalItemStack::Take(Store,Item,Merchant,Units,DeliveryId,Tick,Received,Error,
                TEXT("last_merchant_delivery"))) return Rollback();
            RouteLoad=Load;
            for (const auto& Id:Received)
            {
                Related.Add(Id);
                Moved.Add(MakeShared<FJsonValueString>(Id.ToString()));
            }
        }
        if (Moved.IsEmpty()) continue;

        auto Receipt=MakeShared<FJsonObject>();
        Receipt->SetStringField(TEXT("delivery_event_id"),DeliveryId.ToString());
        Receipt->SetStringField(TEXT("merchant_id"),Merchant.ToString());
        Receipt->SetStringField(TEXT("supplier_id"),Rule.SupplierId.ToString());
        Receipt->SetStringField(TEXT("restock_id"),Rule.RestockId.ToString());
        Receipt->SetStringField(TEXT("offer_id"),Rule.OfferActionId.ToString());
        Receipt->SetStringField(TEXT("route_id"),Rule.RouteId.ToString());
        Receipt->SetStringField(TEXT("last_delivery_tick_exact"),LexToString(Tick));
        Receipt->SetArrayField(TEXT("item_ids"),MoveTemp(Moved));
        FOGWorldEvent Event; Event.EventId=DeliveryId; Event.EventType=DeliveryEventKind;
        Event.WorldTick=Tick; Event.PrimaryEntity=Merchant; Event.RelatedEntities=MoveTemp(Related); Event.bChronicleEligible=true;
        if (!FJsonSerializer::Serialize(Receipt,TJsonWriterFactory<>::Create(&Event.PayloadJson)) ||
            !Store.UpsertEntity(StateId,DeliveryStateKind,Tick,Event.PayloadJson,Error) ||
            !Store.AppendWorldEvent(Event,Error)) return Rollback();
    }
    if (!Store.CommitTransaction(Error)) return Rollback();
    return true;
}
