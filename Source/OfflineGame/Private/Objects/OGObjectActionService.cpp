#include "Objects/OGObjectActionService.h"
#include "Narrative/OGNarrativeKnowledge.h"
#include "Progression/OGCharacterProgressionService.h"
#include "World/OGItemDurabilityState.h"
#include "World/OGInventoryEquipmentService.h"
#include "Objects/OGObjectOfferDefinition.h"
#include "Combat/OGCombatVitalityService.h"
#include "World/OGOwnedEquipmentService.h"
#include "World/OGPhysicalItemStack.h"
#include "World/OGEquipmentDevelopmentService.h"
#include "World/OGEquipmentGameplayService.h"
#include "Characters/OGCharacterEffectiveKit.h"
#include "World/OGProjectService.h"
#include "World/OGSovereigntyService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGStrategicOutcomeScope.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "OGObjectWorkInternal.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
const FName ActionEvent(TEXT("object_action_applied")),OfferEvent(TEXT("object_action_offer_published"));
void AppendObjectServicePart(FString& S,const FString& V) { S+=LexToString(V.Len())+TEXT(":")+V; }
FString ObjectActionStableDigest(const FString& Text)
{
    FTCHARToUTF8 Bytes(*Text); FMD5 Hash; Hash.Update(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length());
    uint8 Result[16]; Hash.Final(Result); return BytesToHex(Result,16);
}
FOGEntityId StableId(const FString& Text)
{ FGuid Guid; FGuid::ParseExact(ObjectActionStableDigest(Text),EGuidFormats::Digits,Guid); return FOGEntityId(Guid); }
FOGEntityId OfferId(const FOGEntityId& Counterparty,const FOGContentId& Action)
{ return StableId(TEXT("object_offer|")+Counterparty.ToString()+TEXT("|")+Action.ToString()); }
FOGEntityId ObjectOutputId(const FOGEntityId& Request,int32 Ordinal)
{ return StableId(Request.ToString()+TEXT("|output|")+FString::FromInt(Ordinal)); }
bool Object(const FString& S,TSharedPtr<FJsonObject>& J)
{ return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(S),J) && J.IsValid(); }
FString Write(const TSharedRef<FJsonObject>& J)
{ FString S; FJsonSerializer::Serialize(J,TJsonWriterFactory<>::Create(&S)); return S; }
bool Integer(const TSharedPtr<FJsonObject>& J,const TCHAR* Name,int64& Out)
{ FString S; return J && J->TryGetStringField(Name,S) && LexTryParseString(Out,*S) && LexToString(Out)==S; }
bool CheckWalletChangeReceipt(const TSharedPtr<FJsonObject>& Receipt,
    const TArray<FOGObjectActionWalletPreview>& Reviewed, FString& Error)
{
    const auto Fail=[&]() { Error=TEXT("Stored object receipt does not prove its reviewed wallet changes."); return false; };
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    // The original writer already emitted this ordered array, including for no-cost actions.
    // Later legitimate spending or payment must not affect the historical proof.
    if (!Receipt->TryGetArrayField(TEXT("wallet_changes"),Rows) || !Rows || Rows->Num()!=Reviewed.Num()) return Fail();
    for (int32 I=0; I<Reviewed.Num(); ++I)
    {
        const FOGObjectActionWalletPreview& Wallet=Reviewed[I];
        const TSharedPtr<FJsonObject>* Row=nullptr;
        FString Owner,Resource;
        int64 Before=0,After=0;
        if (!(*Rows)[I] || !(*Rows)[I]->TryGetObject(Row) || !Row || !Row->IsValid() ||
            !(*Row)->HasTypedField<EJson::String>(TEXT("owner_id")) ||
            !(*Row)->TryGetStringField(TEXT("owner_id"),Owner) || Owner!=Wallet.OwnerId.ToString() ||
            !(*Row)->HasTypedField<EJson::String>(TEXT("resource_id")) ||
            !(*Row)->TryGetStringField(TEXT("resource_id"),Resource) || Resource!=Wallet.ResourceId.ToString() ||
            !(*Row)->HasTypedField<EJson::String>(TEXT("before_exact")) ||
            !Integer(*Row,TEXT("before_exact"),Before) || Before<0 || Before!=Wallet.Before ||
            !(*Row)->HasTypedField<EJson::String>(TEXT("after_exact")) ||
            !Integer(*Row,TEXT("after_exact"),After) || After<0 || After!=Wallet.After) return Fail();
    }
    return true;
}
bool CheckPhysicalChangeReceipt(IOGWorldStore& Store, const FOGWorldEvent& Event,
    const TSharedPtr<FJsonObject>& Receipt, FString& Error)
{
    // Previously shipped receipts may name split units only in the payload.
    if (!Receipt->HasField(TEXT("physical_change_receipt"))) return true;
    const auto Fail=[&]() { Error=TEXT("Stored object receipt has inconsistent physical delivery."); return false; };
    FString Schema;
    const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
    if (!Receipt->TryGetStringField(TEXT("physical_change_receipt"),Schema) || Schema!=TEXT("v1") ||
        !Receipt->TryGetArrayField(TEXT("item_changes"),Items) || !Items) return Fail();
    const auto Link=[&](const FString& Text, FOGEntityId& Id)
    {
        FGuid Parsed;
        if (!FGuid::Parse(Text,Parsed) || !Parsed.IsValid()) return false;
        Id=FOGEntityId(Parsed);
        if (!Event.RelatedEntities.Contains(Id)) return false;
        return true;
    };
    TSet<FOGEntityId> Delivered;
    for (const auto& Change : *Items)
    {
        const TSharedPtr<FJsonObject>* Row=nullptr;
        FString Source, Disposition;
        FOGEntityId SourceId;
        int64 Units=0;
        const TArray<TSharedPtr<FJsonValue>>* Received=nullptr;
        if (!Change || !Change->TryGetObject(Row) || !Row || !Row->IsValid() ||
            !(*Row)->TryGetStringField(TEXT("item_id"),Source) || !Link(Source,SourceId) ||
            !(*Row)->TryGetStringField(TEXT("disposition"),Disposition) ||
            (Disposition!=TEXT("transferred") && Disposition!=TEXT("consumed")) ||
            !Integer(*Row,TEXT("units_exact"),Units) || Units<=0 || Units>MAX_int32 ||
            !(*Row)->TryGetArrayField(TEXT("received_item_ids"),Received) || !Received ||
            Received->Num() != (Disposition==TEXT("transferred") ? Units : 0))
            return Fail();
        for (const auto& Unit : *Received)
        {
            FString Text; FOGEntityId Id;
            if (!Unit || !Unit->TryGetString(Text) || !Link(Text,Id) || Delivered.Contains(Id)) return Fail();
            bool Exists=false;
            FOGItemInstanceRecord Physical;
            if (!Store.TryReadItemInstance(Id,Exists,Physical,Error)) return false;
            if (!Exists || Physical.ItemId!=Id || Physical.CreatedWorldTick<0 ||
                Physical.CreatedWorldTick>Event.WorldTick) return Fail();
            if (Id!=SourceId)
            {
                // In a split the new unit retains its original source and
                // action. Later movement/evolution is not evidence against it.
                TSharedPtr<FJsonObject> History;
                FString Origin,SplitEvent;
                if (Physical.CreatedWorldTick!=Event.WorldTick || !Object(Physical.HistoryStateJson,History) ||
                    !History->TryGetStringField(TEXT("split_from_item_id"),Origin) || Origin!=SourceId.ToString() ||
                    !History->TryGetStringField(TEXT("split_event_id"),SplitEvent) || SplitEvent!=Event.EventId.ToString())
                    return Fail();
            }
            Delivered.Add(Id);
        }
    }
    return true;
}
bool CheckOfferAvailabilityReceipt(IOGWorldStore& Store, const FOGEntityId& OfferId,
    const TSharedPtr<FJsonObject>& Offer, const FString& Action, const FString& Counterparty,
    const FString& Allowed, int64 Remaining, int64 AvailabilityTick, FString& Error)
{
    if (!Offer->HasField(TEXT("availability_event_id"))) return true;
    const auto Fail=[&]() { Error=TEXT("Offer availability is missing its exact committed transaction."); return false; };
    FString EventText; FGuid Guid;
    if (!Offer->HasField(TEXT("availability_tick_exact")) ||
        !Offer->TryGetStringField(TEXT("availability_event_id"),EventText) ||
        !FGuid::Parse(EventText,Guid) || !Guid.IsValid()) return Fail();
    const FOGEntityId EventId(Guid);
    FOGWorldEvent Event; bool Found=false;
    if (!Store.TryReadWorldEvent(EventId,Found,Event,Error)) return false;
    TSharedPtr<FJsonObject> Source;
    if (!Found || Event.EventId!=EventId || (Event.EventType!=ActionEvent && Event.EventType!=TEXT("object_work.started")) || !Event.PrimaryEntity.IsValid() ||
        (!Allowed.IsEmpty() && Event.PrimaryEntity.ToString()!=Allowed) || Event.WorldTick!=AvailabilityTick ||
        !Event.RelatedEntities.Contains(OfferId) || !Object(Event.PayloadJson,Source)) return Fail();
    const auto Matches=[&](const TCHAR* Key,const FString& Expected)
    { FString Text; return Source->TryGetStringField(Key,Text) && Text==Expected; };
    FString Publication;
    if (Offer->HasField(TEXT("publication_event_id")) &&
        !Offer->TryGetStringField(TEXT("publication_event_id"),Publication)) return Fail();
    int64 Before=0,After=0;
    if (Matches(TEXT("offer_id"),OfferId.ToString()) &&
        Matches(TEXT("offer_publication_event_id"),Publication) &&
        Matches(TEXT("action_id"),Action) && Matches(TEXT("counterparty_id"),Counterparty) &&
        Matches(TEXT("ruler_id"),Event.PrimaryEntity.ToString()) &&
        Integer(Source,TEXT("offer_uses_before_exact"),Before) && (Before== -1 || Before>0) &&
        Integer(Source,TEXT("offer_uses_after_exact"),After) &&
        After==Remaining && After==(Before== -1 ? -1 : Before-1)) return true;
    return Fail();
}
bool FindOfferPublication(IOGWorldStore& Store,const FOGEntityId& OfferId,const TSharedPtr<FJsonObject>& Offer,
    const FString& Action,const FString& Counterparty,const FString& Allowed,int64 Opens,int64 Closes,
    int64 Remaining,int64 Tick,bool& Proven,FString& Error,
    const FOGEntityId* ExpectedLegacyPublication=nullptr,const int64* ExpectedLegacyInitialUses=nullptr)
{
    Proven=false;
    FString AvailabilityProof;
    if (Offer->HasField(TEXT("availability_receipt_version")) &&
        (!Offer->TryGetStringField(TEXT("availability_receipt_version"),AvailabilityProof) || AvailabilityProof!=TEXT("v1")))
    { Error=TEXT("Merchant offer availability proof is invalid."); return false; }
    const bool bMustBeInitial=AvailabilityProof == TEXT("v1") && !Offer->HasField(TEXT("availability_event_id"));
    const auto Matches=[&](const FOGWorldEvent& Event)
    {
        if (!Event.EventId.IsValid() || Event.EventType!=OfferEvent || Event.PrimaryEntity!=OfferId ||
            Event.WorldTick<0 || Event.WorldTick>Tick) return false;
        TSharedPtr<FJsonObject> Source;
        FString SourceAction,SourceCounterparty,SourceAllowed;
        int64 SourceOpens=0,SourceCloses=0,Initial=0;
        return Object(Event.PayloadJson,Source) &&
            Source->TryGetStringField(TEXT("action_id"),SourceAction) && SourceAction==Action &&
            Source->TryGetStringField(TEXT("counterparty_id"),SourceCounterparty) && SourceCounterparty==Counterparty &&
            Source->TryGetStringField(TEXT("allowed_ruler_id"),SourceAllowed) && SourceAllowed==Allowed &&
            Integer(Source,TEXT("opens_tick_exact"),SourceOpens) && SourceOpens==Opens &&
            Integer(Source,TEXT("closes_tick_exact"),SourceCloses) && SourceCloses==Closes &&
            Integer(Source,TEXT("remaining_uses_exact"),Initial) &&
            (Initial==-1 ? Remaining==-1 : Remaining>=0 && Remaining<=Initial) &&
            (!bMustBeInitial || Remaining==Initial) &&
            (!ExpectedLegacyInitialUses || !ExpectedLegacyPublication ||
             Event.EventId!=*ExpectedLegacyPublication || Initial==*ExpectedLegacyInitialUses);
    };
    if (Offer->HasField(TEXT("publication_event_id")))
    {
        FString IdText; FGuid Guid;
        if (!Offer->TryGetStringField(TEXT("publication_event_id"),IdText) ||
            !FGuid::ParseExact(IdText,EGuidFormats::DigitsWithHyphens,Guid) || !Guid.IsValid()) return true;
        FOGWorldEvent Event; bool Found=false;
        if (!Store.TryReadWorldEvent(FOGEntityId(Guid),Found,Event,Error)) return false;
        Proven=Found && Event.EventId==FOGEntityId(Guid) && Matches(Event);
        return true;
    }
    // Historical allocations did not retain the publication ID in their
    // mutable stock row. Reopen exact typed history for that offer entity.
    bool MatchedLegacy=false;
    FOGWorldEventCursor Cursor;
    while (true)
    {
        TArray<FOGWorldEvent> Events;
        FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(OfferId,OfferEvent,false,64,Cursor,Events,Next,Error)) return false;
        for (const auto& Event:Events)
            if (Matches(Event))
            {
                if (!ExpectedLegacyPublication) { Proven=true; return true; }
                if (MatchedLegacy || Event.EventId!=*ExpectedLegacyPublication) return true;
                MatchedLegacy=true;
            }
        if (!Next.EventId.IsValid()) { Proven=MatchedLegacy; return true; }
        if (Cursor.EventId.IsValid() && (Next.WorldTick>Cursor.WorldTick ||
            (Next.WorldTick==Cursor.WorldTick && Next.EventId.ToString()>=Cursor.EventId.ToString())))
        { Error=TEXT("Canonical offer publication history did not advance."); return false; }
        Cursor=Next;
    }
}
FOGEntityId Party(const FOGObjectActionContext& C,EOGObjectActionParty Which)
{ return Which==EOGObjectActionParty::Ruler?C.RulerId:C.CounterpartyId; }
void ItemQuote(FString& S,const FOGItemInstanceRecord& I)
{
    for (const auto& V:{I.ItemId.ToString(),I.OwnerEntityId.ToString(),I.DefinitionId.ToString(),I.CurrentRankId.ToString(),
        I.QualityId.ToString(),I.DurabilityStateJson,I.EvolutionStateJson,I.HistoryStateJson}) AppendObjectServicePart(S,V);
}
bool QuoteSinglePhysicalSubject(IOGWorldStore& Store,const FOGItemInstanceRecord& Item,
    FString& Quote,TArray<FString>& Missing,FString& Error)
{
    FOGContainerContentRecord Placement;
    if (!FOGPhysicalItemStack::Read(Store,Item,Placement,Error)) return false;
    AppendObjectServicePart(Quote,Placement.ContainerId.ToString());
    AppendObjectServicePart(Quote,LexToString(Placement.Amount));
    if (Placement.Amount!=1)
        Missing.Add(TEXT("This operation requires one individual item, not an aggregate stack."));
    return true;
}
bool ReadParty(IOGWorldStore& Store,const FOGEntityId& Owner,FName Expected,FString& State,int64& Revision,FString& Error)
{
    bool Found=false; FName Kind;
    if (!Owner.IsValid() || !Store.TryReadEntity(Owner,Found,Kind,State,Revision,Error)) return false;
    if (!Found || Kind!=Expected || State.Contains(TEXT("\"diagnosticFixture\"")))
    { Error=TEXT("Object action party is not the required real stored entity."); return false; }
    return true;
}
bool IsOwnedBodyAt(const FOGCharacterManifestationRecord& Copy,const FOGEntityId& Body,
    const FOGEntityId& Ruler,int64 Tick)
{
    return Copy.ManifestationId==Body && Copy.OwningRulerId==Ruler && Copy.IsLiveLifecycle() &&
        Copy.AcquisitionWorldTick>=0 && Copy.AcquisitionWorldTick<=Tick;
}
bool CommissionedWorker(IOGWorldStore& Store,const UOGObjectActionDefinition& D,const FOGObjectActionContext& C,
    const TSharedPtr<FJsonObject>& Work,int64 Tick,bool& Allowed,FString& Error)
{
    bool Commission=D.bCounterpartyPerformsWork; FOGEntityId Counterparty=C.CounterpartyId;
    if (Work)
    {
        Work->TryGetBoolField(TEXT("counterparty_performs_work"),Commission);
        const TSharedPtr<FJsonObject>* Saved=nullptr;
        if (Work->TryGetObjectField(TEXT("context"),Saved)) Counterparty=OGObjectWork::Id(*Saved,TEXT("counterparty_id"));
    }
    Allowed=false;
    if (!Commission || !C.CraftingManifestationId.IsValid() || C.CraftingManifestationId!=Counterparty) return true;
    FOGWorldIndividualView Actual;
    if (!FOGCharacterWorldStateService(Store).ReadIndividual(Counterparty,Tick,Actual,Error)) return false;
    Allowed=Actual.bAvailable; return true;
}
bool OwnedItems(IOGWorldStore& Store,const FOGEntityId& Owner,bool IncludeManifestations,int64 Tick,
    TArray<FOGItemInstanceRecord>& Out,TSet<FOGEntityId>& Equipped,FString& Quote,FString& Error)
{
    TArray<FOGEntityId> Owners={Owner};
    if (IncludeManifestations)
    {
        TArray<FOGCharacterManifestationRecord> Copies;
        if (!Store.ListCharacterManifestationsByOwner(Owner,Copies,Error)) return false;
        // Preserve already-held historical inventories; do not borrow stock
        // from bodies that this Ruler had not yet acquired at the action tick.
        for (const auto& M:Copies)
            if (M.ManifestationId.IsValid() && M.OwningRulerId==Owner &&
                M.AcquisitionWorldTick>=0 && M.AcquisitionWorldTick<=Tick)
                Owners.AddUnique(M.ManifestationId);
    }
    TSet<FOGEntityId> Seen;
    for (const auto& Id:Owners)
    {
        TArray<FOGItemInstanceRecord> Items; TArray<FOGEquipmentBindingRecord> Bindings;
        if (!Store.ListItemInstancesByOwner(Id,Items,Error) || !Store.ListEquipmentBindings(Id,Bindings,Error)) return false;
        for (const auto& I:Items)
        {
            if (I.OwnerEntityId!=Id || Seen.Contains(I.ItemId))
            { Error=TEXT("Inconsistent canonical object ownership."); return false; }
            Seen.Add(I.ItemId);
            bool bAvailable=false;
            if (!FOGPhysicalItemStack::ReadAvailableAt(I,Tick,bAvailable,Error)) return false;
            if (bAvailable) Out.Add(I);
        }
        for (const auto& B:Bindings)
        {
            Equipped.Add(B.ItemId); AppendObjectServicePart(Quote,B.ItemId.ToString()); AppendObjectServicePart(Quote,B.WearerEntityId.ToString());
            AppendObjectServicePart(Quote,B.SlotId.ToString()); AppendObjectServicePart(Quote,B.StateJson);
        }
    }
    // Every candidate is checked against the global binding index, including
    // invalid historical bindings outside the current ownership projection.
    for (const auto& I:Out)
    {
        bool Bound=false; FOGEquipmentBindingRecord B;
        if (!Store.TryReadEquipmentBindingByItem(I.ItemId,Bound,B,Error)) return false;
        if (Bound && !Equipped.Contains(I.ItemId))
        {
            Equipped.Add(I.ItemId);
            AppendObjectServicePart(Quote,B.ItemId.ToString());
            AppendObjectServicePart(Quote,B.WearerEntityId.ToString());
            AppendObjectServicePart(Quote,B.SlotId.ToString());
            AppendObjectServicePart(Quote,B.StateJson);
        }
    }
    Out.Sort([](const auto& A,const auto& B){return A.ItemId.ToString()<B.ItemId.ToString();});
    return true;
}
const UOGObjectDefinition* ResolveObject(const FOGContentId& Id,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* D=Library?Cast<UOGObjectDefinition>(Library->Resolve(TEXT("object"),Id)):nullptr;
    if (!D || !D->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("Object requires an installed native definition: ")+Id.ToString(); return nullptr; }
    return D;
}
}
bool FOGObjectActionService::Preview(const UOGObjectActionDefinition& D,const FOGObjectActionContext& InContext,
    int64 Tick,FOGObjectActionPreview& Out,FString& Error) const
{
    auto C=InContext;
    if (D.bCounterpartyPerformsWork) C.CraftingManifestationId=C.CounterpartyId;
    Out=FOGObjectActionPreview(); Error.Reset();
    if (!IsInGameThread() || !Store.IsOpen() || Tick<0 || !D.ValidateDefinition(Error)) return false;
    Out.ActionId=D.DefinitionId; Out.DisplayName=D.DisplayName; Out.Description=D.Description; Out.Context=C; Out.Outputs=D.Outputs;
    FString Quote=D.Fingerprint(),State; int64 Revision=0;
    if (!ReadParty(Store,C.RulerId,TEXT("ruler"),State,Revision,Error)) return false;
    TSharedPtr<FJsonObject> WorkRoot,Work; FOGProjectRecord WorkProject;
    if (C.ExecutionProjectId.IsValid())
    {
        if (!OGObjectWork::Read(Store,C.ExecutionProjectId,Tick,WorkProject,WorkRoot,Work,Error) ||
            WorkProject.OwnerEntityId!=C.RulerId || OGObjectWork::Terminal(WorkProject)) return false;
        AppendObjectServicePart(Quote,C.ExecutionProjectId.ToString());
    }
    AppendObjectServicePart(Quote,C.RulerId.ToString()); AppendObjectServicePart(Quote,C.CounterpartyId.ToString()); AppendObjectServicePart(Quote,C.SelectedItemId.ToString());
    AppendObjectServicePart(Quote,C.InteractorEntityId.ToString());
    if (C.SourceEventId.IsValid()) AppendObjectServicePart(Quote,C.SourceEventId.ToString());
    if (!Work && C.InteractorEntityId.IsValid())
    {
        bool Commandable=false;
        if (!FOGSovereigntyService(Store).CanCommandManifestation(C.RulerId,C.InteractorEntityId,Tick,NAME_None,Commandable,Error)) return false;
        if (!Commandable) Out.MissingRequirements.Add(TEXT("The actual interacting individual is unavailable or outside this Ruler's authority."));
    }
    if (D.UsesCounterparty())
    {
        if (C.CounterpartyId==C.RulerId || !ReadParty(Store,C.CounterpartyId,D.CounterpartyEntityKind,State,Revision,Error)) return false;
        Out.OfferId=OfferId(C.CounterpartyId,D.DefinitionId);
        bool Found=false; FName Kind; FString OfferState; int64 OfferRevision=0;
        if (!Store.TryReadEntity(Out.OfferId,Found,Kind,OfferState,OfferRevision,Error)) return false;
        TSharedPtr<FJsonObject> Offer; FString Action,Counterparty,Allowed; int64 Opens=0,Closes=0,Remaining=0;
        if (!Found || Kind!=TEXT("object_action_offer") || !Object(OfferState,Offer) ||
            !Offer->TryGetStringField(TEXT("action_id"),Action) || Action!=D.DefinitionId.ToString() ||
            !Offer->TryGetStringField(TEXT("counterparty_id"),Counterparty) || Counterparty!=C.CounterpartyId.ToString() ||
            !Offer->TryGetStringField(TEXT("allowed_ruler_id"),Allowed) ||
            !Integer(Offer,TEXT("remaining_uses_exact"),Remaining) || Remaining < -1 ||
            !Integer(Offer,TEXT("opens_tick_exact"),Opens) || !Integer(Offer,TEXT("closes_tick_exact"),Closes) ||
            Opens<0 || (Closes!=-1 && Closes<=Opens))
        { Out.MissingRequirements.Add(TEXT("No valid canonical offer is available from this counterparty.")); }
        else
        {
            int64 AvailabilityTick=0;
            if (Offer->HasField(TEXT("availability_tick_exact")) &&
                (!Integer(Offer,TEXT("availability_tick_exact"),AvailabilityTick) || AvailabilityTick<0 || AvailabilityTick>Tick))
            { Error=TEXT("The retained offer availability cannot prove this World tick."); return false; }
            bool Proven=false;
            if (!FindOfferPublication(Store,Out.OfferId,Offer,Action,Counterparty,Allowed,Opens,Closes,Remaining,Tick,Proven,Error)) return false;
            if (!Proven)
                Out.MissingRequirements.Add(TEXT("This offer does not have a matching canonical publication at this time."));
            else
            {
                if (!CheckOfferAvailabilityReceipt(Store,Out.OfferId,Offer,Action,Counterparty,Allowed,
                        Remaining,AvailabilityTick,Error)) return false;
                const bool ReservedOffer=Work && OGObjectWork::Id(Work,TEXT("offer_id"))==Out.OfferId &&
                    Work->GetStringField(TEXT("action_id"))==D.DefinitionId.ToString();
                if ((!Allowed.IsEmpty() && Allowed!=C.RulerId.ToString()) ||
                    (!ReservedOffer && (Remaining==0 || Tick<Opens || (Closes>=0 && Tick>=Closes))))
                    Out.MissingRequirements.Add(TEXT("This stored offer is unavailable, exhausted or outside its availability window."));
                Out.OfferStateJson=OfferState; Out.OfferRemaining=Remaining;
                AppendObjectServicePart(Quote,OfferState); AppendObjectServicePart(Quote,LexToString(OfferRevision));
            }
        }
    }
    else if (C.CounterpartyId.IsValid())
    { Error=TEXT("This definition has no counterparty operation."); return false; }
    if (D.UsesCounterparty() && !Work)
    {
        const auto Customer=C.InteractorEntityId.IsValid()?C.InteractorEntityId:C.RulerId;
        FOGWorldPresenceRecord Here,There; bool HereFound=false,ThereFound=false;
        if (!Store.TryReadWorldPresence(Customer,HereFound,Here,Error) || !Store.TryReadWorldPresence(C.CounterpartyId,ThereFound,There,Error)) return false;
        const bool Together=HereFound && ThereFound && Here.UpdatedWorldTick<=Tick && There.UpdatedWorldTick<=Tick && Here.LocationId==There.LocationId;
        bool Remote=false;
        if (!Together && !D.RemoteCounterpartyAccessJson.IsEmpty())
        {
            auto Access=OGObjectWork::Rules(C,HereFound?Here.LocationId:FOGEntityId(),Tick);
            if (!FOGStrategicRuleExecution::Evaluate(Store,D.RemoteCounterpartyAccessJson,Access,Remote,Error)) return false;
        }
        const bool Physical=D.Inputs.ContainsByPredicate([](const auto& Row)
            {return (Row.From==EOGObjectActionParty::Ruler && Row.Disposition!=EOGObjectInputDisposition::Retain) ||
                (Row.From==EOGObjectActionParty::Counterparty && Row.Disposition==EOGObjectInputDisposition::Transfer);}) ||
            D.Outputs.ContainsByPredicate([](const auto& Row){return Row.To==EOGObjectActionParty::Ruler;});
        if (!Together && (!Remote || Physical)) Out.MissingRequirements.Add(TEXT("This physical transaction requires the actual customer and counterparty at the same location."));
        if (D.CounterpartyEntityKind==TEXT("npc"))
        {
            FOGWorldIndividualView Other;
            if (!FOGCharacterWorldStateService(Store).ReadIndividual(C.CounterpartyId,Tick,Other,Error)) return false;
            if (!Other.bAvailable) Out.MissingRequirements.Add(TEXT("The actual merchant or professional is unavailable."));
        }
    }
    if (D.RequiredCraftFacilityLocationId.IsValid())
    {
        bool AtSite=false, SiteFound=false;
        FOGWorldPresenceRecord Presence;
        FOGLocationRecord Site;
        if (!Store.TryReadWorldPresence(C.CounterpartyId,AtSite,Presence,Error) ||
            !Store.TryReadLocation(D.RequiredCraftFacilityLocationId,SiteFound,Site,Error)) return false;
        if (!AtSite || Presence.EntityId!=C.CounterpartyId || Presence.LocationId!=D.RequiredCraftFacilityLocationId ||
            Presence.UpdatedWorldTick<0 || Presence.UpdatedWorldTick>Tick || !Presence.LocalPosition.IsFinite() ||
            !SiteFound || Site.LocationId!=D.RequiredCraftFacilityLocationId ||
            Site.LatestGeometryWorldTick<0 || Site.LatestGeometryWorldTick>Tick || !Site.bPhysicallyAccessible)
            Out.MissingRequirements.Add(TEXT("The required physical crafting station is not available at its authored site."));
        else
        {
            Out.CraftFacilityLocationId=Site.LocationId;
            AppendObjectServicePart(Quote,Site.LocationId.ToString());
            AppendObjectServicePart(Quote,LexToString(Site.LatestGeometryWorldTick));
            if (D.RequiredOperationalFacilityId.IsValid())
            {
                bool Operational=false; FOGEntityId Receipt;
                if (!FOGProjectService::ReadOperationalFacilityAt(Store,D.RequiredOperationalFacilityId,
                        Site.LocationId,Tick,Operational,Receipt,Error)) return false;
                if (!Operational)
                    Out.MissingRequirements.Add(TEXT("The exact authored production facility is not operational."));
                else
                {
                    Out.OperationalFacilityId=D.RequiredOperationalFacilityId;
                    Out.OperationalFacilityReceiptId=Receipt;
                    AppendObjectServicePart(Quote,Out.OperationalFacilityId.ToString());
                    AppendObjectServicePart(Quote,Out.OperationalFacilityReceiptId.ToString());
                }
            }
        }
    }
    if (D.RestoreHealthBps>0)
    {
        if (!C.HealthRecipientId.IsValid())
        { Error=TEXT("Select the character who will use this consumable."); return false; }
        if (C.HealthRecipientId!=C.RulerId)
        {
            FOGCharacterManifestationRecord Copy; bool Found=false;
            if (!Store.TryReadCharacterManifestation(C.HealthRecipientId,Found,Copy,Error)) return false;
            if (!Found || !IsOwnedBodyAt(Copy,C.HealthRecipientId,C.RulerId,Tick))
            { Error=TEXT("Consumable recovery requires the Ruler or an active owned Manifestation."); return false; }
        }
        FOGStoredCombatVitality Saved; bool Found=false;
        if (!FOGCombatVitalityService(Store).Read(C.HealthRecipientId,Found,Saved,Error)) return false;
        if (Found && Saved.WorldTick>Tick)
        { Error=TEXT("Consumable recovery cannot use vitality from after the reviewed World tick."); return false; }
        if (!Found || Saved.CurrentHp.GetSign()<=0)
            Out.MissingRequirements.Add(TEXT("This character has no living saved HP to restore."));
        else
        {
            Out.bRestoresHealth=true; Out.HealthBattleId=Saved.BattleId; Out.HealthBefore=Saved.CurrentHp;
            Out.HealthMaximum=Saved.MaximumHpAtCommit;
            if (!FOGCombatVitalityService::TryResolveRestoredHealth(Saved,D.RestoreHealthBps,Out.HealthAfter,Error))
                return false;
            if (FOGLargeNumber::Compare(Out.HealthAfter,Out.HealthBefore)<=0)
                Out.MissingRequirements.Add(TEXT("This character would not regain any HP."));
            for (const auto& Value:{C.HealthRecipientId.ToString(),Saved.LifeId.ToString(),Saved.ReceiptId.ToString(),
                Out.HealthBefore.ToExactString(),Out.HealthAfter.ToExactString(),Out.HealthMaximum.ToExactString()})
                AppendObjectServicePart(Quote,Value);
        }
    }
    if (D.RequiredCrafterSkillId.IsValid())
    {
        bool Commandable=false;
        if (C.CraftingManifestationId.IsValid() && !FOGSovereigntyService(Store).CanCommandManifestation(
            C.RulerId,C.CraftingManifestationId,Tick,TEXT("project"),Commandable,Error)) return false;
        if (!Commandable && !CommissionedWorker(Store,D,C,Work,Tick,Commandable,Error)) return false;
        if (!Commandable ||
            (D.Practice.Gain>0 && C.PracticingManifestationId!=C.CraftingManifestationId))
            Out.MissingRequirements.Add(TEXT("Choose the active owned character who will perform this craft."));
        else
        {
            TArray<FOGEntitySkillRecord> Skills;
            if (!Store.ListEntitySkills(C.CraftingManifestationId,Skills,Error)) return false;
            const auto* Skill=Skills.FindByPredicate([&](const auto& Row)
            { return Row.OwnerEntityId==C.CraftingManifestationId && Row.SkillId==D.RequiredCrafterSkillId; });
            bool Qualified=false;
            if (Skill && !FOGCharacterProgressionService(Store).ReadSkillStateAt(*Skill,D.RequiredCrafterSkillState,Tick,Qualified,Error))
                return false;
            if (!Qualified)
                Out.MissingRequirements.Add(TEXT("The chosen crafter has not learned this recipe's required technique."));
            else
                for (const auto& Value:{C.CraftingManifestationId.ToString(),
                    Skill->SkillId.ToString(),Skill->CurrentState.ToString(),LexToString(Skill->LearnedWorldTick),
                    LexToString(Skill->bHasStateObservedWorldTick),LexToString(Skill->StateObservedWorldTick),Skill->DevelopmentStateJson})
                    AppendObjectServicePart(Quote,Value);
        }
    }
    else if (C.CraftingManifestationId.IsValid() && D.Work.DurationTicks==0 && !C.ExecutionProjectId.IsValid())
    { Error=TEXT("This authored operation does not bind a crafting character."); return false; }

    if (!D.RequiredRecipeDiscoveryId.IsEmpty())
    {
        FOGKnowledgeFactRecord Fact;
        bool Found=false;
        if (!OGNarrative::ReadDiscoveryFact(Store,C.RulerId,D.RequiredRecipeDiscoveryId,Found,Fact,Error))
            return false;
        if (!Found || Fact.BeliefState!=TEXT("confirmed") ||
            Fact.LearnedWorldTick>Tick || Fact.UpdatedWorldTick>Tick)
            Out.MissingRequirements.Add(TEXT("This recipe's required knowledge has not been confirmed."));
        else
        {
            Out.RecipeKnowledgeSourceEventId=Fact.SourceEventId;
            for (const auto& Value:{Fact.SourceEventId.ToString(),Fact.SourceEntityId.ToString(),
                LexToString(Fact.UpdatedWorldTick),LexToString(Fact.ConfidenceBps),Fact.ValueJson})
                AppendObjectServicePart(Quote,Value);
        }
    }
    TArray<FOGItemInstanceRecord> PlayerItems,OtherItems; TSet<FOGEntityId> Equipped;
    if (!OwnedItems(Store,C.RulerId,true,Tick,PlayerItems,Equipped,Quote,Error) ||
        (D.UsesCounterparty() && !OwnedItems(Store,C.CounterpartyId,false,Tick,OtherItems,Equipped,Quote,Error))) return false;
    TArray<FOGItemInstanceRecord> ReservedPlayerItems,ReservedOtherItems;
    if (Work && (!OwnedItems(Store,OGObjectWork::Escrow(Work,EOGObjectActionParty::Ruler),false,Tick,ReservedPlayerItems,Equipped,Quote,Error) ||
        !OwnedItems(Store,OGObjectWork::Escrow(Work,EOGObjectActionParty::Counterparty),false,Tick,ReservedOtherItems,Equipped,Quote,Error))) return false;
    if (C.SelectedItemId.IsValid())
    {
        bool Reserved=false;
        if (!ReadWorkReservation(Store,C.SelectedItemId,C.ExecutionProjectId,Reserved,Error)) return false;
        if (Reserved) Out.MissingRequirements.Add(TEXT("The selected object is committed to another actual Project."));
    }
    TSet<FOGEntityId> Used;
    if (D.Kind==EOGObjectActionKind::Repair)
    {
        const auto* Item=PlayerItems.FindByPredicate([&](const auto& I){return I.ItemId==C.SelectedItemId && I.DefinitionId==D.SubjectObjectId;});
        if (!Item) Out.MissingRequirements.Add(TEXT("Select an owned instance of this repair's exact object definition."));
        else
        {
            TSharedPtr<FJsonObject> Condition;
            FOGItemDurabilityState Before;
            if (!FOGItemDurabilityState::Read(Item->DurabilityStateJson,Before,Error,&Condition)) return false;
            if (Before.IsUsable() && Before.ConditionBps>=D.RepairToConditionBps)
                Out.MissingRequirements.Add(TEXT("This repair would not improve the selected item."));
            Condition->SetNumberField(TEXT("condition_bps"),D.RepairToConditionBps); Condition->SetBoolField(TEXT("broken"),false);
            Out.bRepairsSubject=true; Out.SubjectBefore=*Item; Out.SubjectDurabilityAfter=Write(Condition.ToSharedRef());
            Out.RepairBeforeConditionBps=Before.ConditionBps; Out.RepairAfterConditionBps=D.RepairToConditionBps; Out.bSubjectWasBroken=Before.bBroken;
            ItemQuote(Quote,*Item); Used.Add(Item->ItemId);
            if (!QuoteSinglePhysicalSubject(Store,*Item,Quote,Out.MissingRequirements,Error)) return false;
        }
    }
    if (D.Kind==EOGObjectActionKind::Enhance)
    {
        const auto* Item=PlayerItems.FindByPredicate([&](const auto& Row)
        { return Row.ItemId==C.SelectedItemId && Row.DefinitionId==D.SubjectObjectId; });
        if (!Item || Item->CurrentRankId!=D.EnhanceFromRankId || Item->QualityId!=D.EnhanceFromQualityId)
            Out.MissingRequirements.Add(TEXT("Select an owned item at this enhancement's exact starting Rank and Quality."));
        else
        {
            if (!ResolveObject(Item->DefinitionId,Error)) return false;
            Out.bEnhancesSubject=true; Out.SubjectBefore=*Item;
            Out.EnhancedObjectId=Item->DefinitionId;
            if (D.ItemDevelopment.Id.IsValid())
            {
                auto* Library=UOGDefinitionLibrary::Get();
                const auto* Development=Library?Cast<UOGEquipmentDevelopmentDefinition>(Library->Resolve(D.ItemDevelopment.System,D.ItemDevelopment.Id)):nullptr;
                if (!Development || Development->ObjectId!=Item->DefinitionId || !Development->ValidateDefinition(Error) ||
                    !Development->ValidateResolvedReferences([&](FName System,const FOGContentId& Id){return Library->Resolve(System,Id);},Error))
                { if (Error.IsEmpty()) Error=TEXT("The selected item transformation has no exact installed source model contract."); return false; }
                Out.EnhancedObjectId=Development->ResultModel();
                if (!ResolveObject(Out.EnhancedObjectId,Error)) return false;
            }
            Out.EnhancedRankId=D.EnhanceToRankId; Out.EnhancedQualityId=D.EnhanceToQualityId;
            ItemQuote(Quote,*Item); Used.Add(Item->ItemId);
            if (Out.EnhancedObjectId!=Item->DefinitionId) AppendObjectServicePart(Quote,Out.EnhancedObjectId.ToString());
            if (!QuoteSinglePhysicalSubject(Store,*Item,Quote,Out.MissingRequirements,Error)) return false;
            TArray<FOGItemModifierRecord> Modifiers;
            if (!Store.ListItemModifiers(Item->ItemId,Modifiers,Error)) return false;
            for (const auto& Modifier:Modifiers)
            {
                AppendObjectServicePart(Quote,Modifier.ModifierId.ToString());
                AppendObjectServicePart(Quote,LexToString(Modifier.Ordinal));
                AppendObjectServicePart(Quote,Modifier.StateJson);
            }
            if (Equipped.Contains(Item->ItemId))
            {
                FOGEquipmentCatalog Equipment;
                FString RulesError;
                if (!FOGEquipmentCatalog::LoadInstalled(Equipment,RulesError,!Store.IsWriteTransactionActive()))
                    Out.MissingRequirements.Add(TEXT("This equipped item's resulting slot rule is unavailable."));
                else
                {
                    auto Enhanced=*Item;
                    Enhanced.DefinitionId=Out.EnhancedObjectId;
                    Enhanced.CurrentRankId=D.EnhanceToRankId; Enhanced.QualityId=D.EnhanceToQualityId;
                    // Equipped was established including the global reverse index.
                    // Prove the actual wearer instead of accepting an empty local
                    // scan for a historical, foreign, or unprojected binding.
                    bool Bound=false, WearerFound=false;
                    FOGEquipmentBindingRecord Binding;
                    FOGCharacterManifestationRecord Wearer;
                    if (!Store.TryReadEquipmentBindingByItem(Item->ItemId,Bound,Binding,Error) ||
                        (Bound && !Store.TryReadCharacterManifestation(Binding.WearerEntityId,WearerFound,Wearer,Error)))
                        return false;
                    const bool Compatible=Bound && Binding.ItemId==Item->ItemId &&
                        Binding.WearerEntityId!=C.RulerId && WearerFound &&
                        IsOwnedBodyAt(Wearer,Binding.WearerEntityId,C.RulerId,Tick) &&
                        (Item->OwnerEntityId==C.RulerId || Item->OwnerEntityId==Wearer.ManifestationId) &&
                        Equipment.FindRule(Wearer,Binding.SlotId,Enhanced);
                    if (!Compatible)
                        Out.MissingRequirements.Add(TEXT("The resulting item model and grade have no authored rule for its current body and equipped slot."));
                    AppendObjectServicePart(Quote,Equipment.Fingerprint());
                }
            }
        }
    }
    TSet<FOGEntityId> PractitionerEquipment;
    if (D.Practice.Gain>0 && C.PracticingManifestationId.IsValid())
    {
        TArray<FOGEquipmentBindingRecord> Bindings;
        if (!Store.ListEquipmentBindings(C.PracticingManifestationId,Bindings,Error)) return false;
        for (const auto& Binding:Bindings) PractitionerEquipment.Add(Binding.ItemId);
    }
    TSet<FOGEntityId> CrafterEquipment;
    if (D.RequiredCrafterSkillId.IsValid() && C.CraftingManifestationId.IsValid())
    {
        TArray<FOGEquipmentBindingRecord> Bindings;
        if (!Store.ListEquipmentBindings(C.CraftingManifestationId,Bindings,Error)) return false;
        for (const auto& Binding:Bindings)
            if (Binding.WearerEntityId==C.CraftingManifestationId) CrafterEquipment.Add(Binding.ItemId);
    }
    TMap<FOGEntityId,int64> ReservedUnits;
    bool SelectedUsed=false;
    // For the same exact party, object, Rank and Quality, retained tool
    // eligibility is narrower (or includes equipped tools unavailable to
    // spending). Reserve those rows first without reserving any unit twice.
    for (const bool bRetainingPass : {true,false})
    for (int32 InputIndex=0;InputIndex<D.Inputs.Num();++InputIndex)
    {
        const auto& Input=D.Inputs[InputIndex];
        if (bRetainingPass!=(Input.Disposition==EOGObjectInputDisposition::Retain)) continue;
        const auto* Definition=ResolveObject(Input.ObjectId,Error); if (!Definition) return false;
        const auto& Items=Work && Input.Disposition!=EOGObjectInputDisposition::Retain ?
            (Input.From==EOGObjectActionParty::Ruler?ReservedPlayerItems:ReservedOtherItems) :
            (Input.From==EOGObjectActionParty::Ruler?PlayerItems:OtherItems);
        TArray<const FOGItemInstanceRecord*> Matches;
        const bool PracticeTool=D.Practice.Gain>0 && Input.From==EOGObjectActionParty::Ruler &&
            Input.Disposition==EOGObjectInputDisposition::Retain && Input.ObjectId==D.Practice.ToolObjectId;
        // The native recipe presents Retain rows as required tools rather than
        // paid materials. Their actual condition matters even without practice.
        const bool CraftTool=D.Kind==EOGObjectActionKind::Craft &&
            Input.Disposition==EOGObjectInputDisposition::Retain;
        for (const auto& Item:Items)
        {
            bool Committed=false;
            if (!ReadWorkReservation(Store,Item.ItemId,C.ExecutionProjectId,Committed,Error)) return false;
            if (Committed) continue;
            if (Used.Contains(Item.ItemId) || Item.DefinitionId!=Input.ObjectId ||
                Item.CurrentRankId!=Input.RankId || Item.QualityId!=Input.QualityId ||
                (Input.Disposition!=EOGObjectInputDisposition::Retain && Equipped.Contains(Item.ItemId)))
                continue;
            if (PracticeTool &&
                ((Item.OwnerEntityId!=C.RulerId && Item.OwnerEntityId!=C.PracticingManifestationId) ||
                 (Equipped.Contains(Item.ItemId) && !PractitionerEquipment.Contains(Item.ItemId))))
                continue;
            if (CraftTool && D.RequiredCrafterSkillId.IsValid() &&
                ((Input.From==EOGObjectActionParty::Ruler &&
                  Item.OwnerEntityId!=C.RulerId && Item.OwnerEntityId!=C.CraftingManifestationId) ||
                 (Equipped.Contains(Item.ItemId) && !CrafterEquipment.Contains(Item.ItemId))))
                continue;
            if (PracticeTool || CraftTool)
            {
                FOGItemDurabilityState Durability;
                if (!FOGItemDurabilityState::Read(Item.DurabilityStateJson,Durability,Error)) return false;
                if (!Durability.IsUsable()) continue;
            }
            Matches.Add(&Item);
        }
        Matches.Sort([&](const FOGItemInstanceRecord& A,const FOGItemInstanceRecord& B)
        {
            if (bRetainingPass)
            {
                const bool AEquipped=Equipped.Contains(A.ItemId), BEquipped=Equipped.Contains(B.ItemId);
                if (AEquipped!=BEquipped) return AEquipped;
            }
            if ((A.ItemId==C.SelectedItemId)!=(B.ItemId==C.SelectedItemId)) return A.ItemId==C.SelectedItemId;
            return A.ItemId.ToString()<B.ItemId.ToString();
        });
        int32 Needed=Input.InstanceCount;
        for (const FOGItemInstanceRecord* Candidate : Matches)
        {
            if (Needed==0) break;
            const auto& Item=*Candidate;
            FOGContainerContentRecord Placement;
            if (!FOGPhysicalItemStack::Read(Store,Item,Placement,Error)) return false;
            auto& Reserved=ReservedUnits.FindOrAdd(Item.ItemId);
            const bool bSelectedConsumption=Input.Disposition==EOGObjectInputDisposition::Consume &&
                Input.From==EOGObjectActionParty::Ruler;
            const int64 ReservedForSelected=D.Kind==EOGObjectActionKind::Use && !SelectedUsed &&
                Item.ItemId==C.SelectedItemId && !bSelectedConsumption ? 1 : 0;
            const int32 Count=static_cast<int32>(FMath::Min<int64>(Needed,Placement.Amount-Reserved-ReservedForSelected));
            if (Count<=0) continue;
            Reserved+=Count;
            Needed-=Count;
            SelectedUsed|=Item.ItemId==C.SelectedItemId && Input.Disposition==EOGObjectInputDisposition::Consume && Input.From==EOGObjectActionParty::Ruler;
            FOGObjectActionSelectedInput Selection; Selection.Item=Item; Selection.DisplayName=Definition->DisplayName;
            Selection.RecipeInputIndex=InputIndex;
            Selection.Disposition=Input.Disposition;
            Selection.UnitCount=Count;
            Selection.SourceContainerId=Placement.ContainerId;
            Selection.StackAmount=Placement.Amount;
            if (Placement.ContainerId.IsValid())
            {
                AppendObjectServicePart(Quote,Placement.ContainerId.ToString());
                AppendObjectServicePart(Quote,LexToString(Placement.Amount));
                AppendObjectServicePart(Quote,LexToString(Count));
            }
            if (Input.Disposition==EOGObjectInputDisposition::Retain) Selection.NewOwnerId=Item.OwnerEntityId;
            else if (Input.Disposition==EOGObjectInputDisposition::Transfer)
                Selection.NewOwnerId=Input.From==EOGObjectActionParty::Ruler?C.CounterpartyId:C.RulerId;
            ItemQuote(Quote,Item);
            TArray<FOGItemModifierRecord> Modifiers;
            if (!Store.ListItemModifiers(Item.ItemId,Modifiers,Error)) return false;
            for (const auto& M:Modifiers)
            { AppendObjectServicePart(Quote,M.ModifierId.ToString()); AppendObjectServicePart(Quote,FString::FromInt(M.Ordinal)); AppendObjectServicePart(Quote,M.StateJson); }
            Out.Inputs.Add(MoveTemp(Selection));
        }
        if (Needed>0)
            Out.MissingRequirements.Add(FString::Printf(TEXT("Missing %d of %d required units of %s at the specified rank and quality."),
                Needed,Input.InstanceCount,*Definition->DisplayName.ToString()));
    }
    if (D.Practice.Gain>0)
    {
        const auto* Tool=Out.Inputs.FindByPredicate([&](const auto& Input)
        {
            return Input.Disposition==EOGObjectInputDisposition::Retain && Input.Item.DefinitionId==D.Practice.ToolObjectId &&
                (Input.Item.OwnerEntityId==C.RulerId || Input.Item.OwnerEntityId==C.PracticingManifestationId);
        });
        bool Found=false; FOGCharacterManifestationRecord Copy;
        if (C.PracticingManifestationId.IsValid() &&
            !Store.TryReadCharacterManifestation(C.PracticingManifestationId,Found,Copy,Error)) return false;
        if (!Found || Copy.ManifestationId!=C.PracticingManifestationId || Copy.OwningRulerId!=C.RulerId ||
            !Copy.IsLiveLifecycle() || Copy.AcquisitionWorldTick<0 || Copy.AcquisitionWorldTick>Tick)
            Out.MissingRequirements.Add(TEXT("Choose the active owned character performing this practice."));
        else if (!Tool)
            Out.MissingRequirements.Add(TEXT("The practicing character needs the actual required tool."));
        else
        {
            if (!FOGInventoryEquipmentService(Store).ReadVerifiedProficiency(Copy.ManifestationId,D.Practice.ProficiencyId,Found,Out.PracticeBefore,Error))
                return false;
            if (!Found)
            {
                Out.PracticeBefore.OwnerEntityId=Copy.ManifestationId;
                Out.PracticeBefore.ProficiencyId=D.Practice.ProficiencyId;
            }
            if (Out.PracticeBefore.ProficiencyValue<0 || Out.PracticeBefore.OwnerEntityId!=Copy.ManifestationId ||
                Out.PracticeBefore.ProficiencyId!=D.Practice.ProficiencyId)
            { Error=TEXT("Saved proficiency does not match the practicing character and tool."); return false; }
            const int32 ExistingGrade=D.Practice.Grades.IndexOfByPredicate(
                [&](const auto& Grade){return Grade.GradeId==Out.PracticeBefore.GradeId;});
            if (Out.PracticeBefore.GradeId.IsValid() && ExistingGrade==INDEX_NONE)
                Out.MissingRequirements.Add(TEXT("The installed practice rule does not include the saved proficiency grade."));
            else if (Out.PracticeBefore.UpdatedWorldTick>Tick)
                Out.MissingRequirements.Add(TEXT("This practice cannot precede the character's retained proficiency history."));
            else if (Out.PracticeBefore.ProficiencyValue>MAX_int64-D.Practice.Gain)
                Out.MissingRequirements.Add(TEXT("This proficiency cannot retain more practice."));
            else
            {
                Out.PracticeAfter=Out.PracticeBefore;
                Out.PracticeAfter.ProficiencyValue+=D.Practice.Gain;
                Out.PracticeAfter.UpdatedWorldTick=Tick;
                for (int32 I=ExistingGrade+1; I<D.Practice.Grades.Num(); ++I)
                {
                    const auto& Grade=D.Practice.Grades[I];
                    if (Grade.MinimumValue>Out.PracticeAfter.ProficiencyValue) break;
                    Out.PracticeAfter.GradeId=Grade.GradeId;
                }
                Out.bGrantsPractice=true;
                Out.PracticeToolName=Tool->DisplayName;
                Out.PracticeToolId=Tool->Item.ItemId;
                for (const auto& Value:{Copy.ManifestationId.ToString(),Copy.ActiveVersionId.ToString(),
                    D.Practice.ProficiencyId.ToString(),Out.PracticeBefore.GradeId.ToString(),
                    LexToString(Out.PracticeBefore.ProficiencyValue),LexToString(Out.PracticeBefore.UpdatedWorldTick),
                    Out.PracticeBefore.StateJson})
                    AppendObjectServicePart(Quote,Value);
            }
        }
    }
    if (D.Kind==EOGObjectActionKind::Use && !SelectedUsed)
        Out.MissingRequirements.Add(TEXT("Select the owned consumable instance used by this action."));
    for (const auto& Change:D.Resources)
    {
        FOGObjectActionWalletPreview Wallet; Wallet.OwnerId=Party(C,Change.Account); Wallet.ResourceId=Change.ResourceId; Wallet.DisplayName=Change.DisplayName;
        if (Work && Change.Amount<0) Wallet.OwnerId=OGObjectWork::Escrow(Work,Change.Account);
        bool Found=false; if (!Store.TryReadResourceBalance(Wallet.OwnerId,Change.ResourceId,Found,Wallet.Before,Error, Tick)) return false;
        if (!Found) Wallet.Before=0;
        if (Wallet.Before<0) { Error=TEXT("Stored resource balance is invalid."); return false; }
        if (Change.Amount<0 && Wallet.Before < -Change.Amount)
        { Out.MissingRequirements.Add(TEXT("Insufficient ")+Change.DisplayName.ToString()+(Change.Account==EOGObjectActionParty::Ruler?TEXT("."):TEXT(" in the counterparty stock."))); Wallet.After=Wallet.Before; }
        else if (Change.Amount>0 && Change.Amount>MAX_int64-Wallet.Before)
        { Out.MissingRequirements.Add(Change.DisplayName.ToString()+TEXT(" would exceed its balance limit.")); Wallet.After=Wallet.Before; }
        else Wallet.After=Wallet.Before+Change.Amount;
        AppendObjectServicePart(Quote,Wallet.OwnerId.ToString()); AppendObjectServicePart(Quote,Wallet.ResourceId.ToString()); AppendObjectServicePart(Quote,LexToString(Wallet.Before));
        Out.Wallets.Add(Wallet);
    }
    for (const auto& Output:D.Outputs)
    {
        const auto* Spec=ResolveObject(Output.ObjectId,Error);
        if (!Spec) return false;
        if (Spec->DefinitionId!=Output.ObjectId)
        { Error=TEXT("Craft output resolved to a different authored object."); return false; }
        FOGItemInstanceRecord Archetype;
        Archetype.DefinitionId=Spec->DefinitionId;
        Archetype.OwnerEntityId=Party(C,Output.To);
        // Finished commissioned goods remain at their real worksite until collected or shipped.
        if (C.ExecutionProjectId.IsValid() && Output.To==EOGObjectActionParty::Ruler) Archetype.OwnerEntityId=C.ExecutionProjectId;
        Archetype.CurrentRankId=Spec->InitialRankId;
        Archetype.QualityId=Spec->InitialQualityId;
        Archetype.DurabilityStateJson=Spec->InitialDurabilityJson;
        Archetype.EvolutionStateJson=Spec->InitialEvolutionJson;
        for (const auto& Value:{Archetype.DefinitionId.ToString(),Archetype.CurrentRankId.ToString(),Archetype.QualityId.ToString(),
            Archetype.DurabilityStateJson,Archetype.EvolutionStateJson}) AppendObjectServicePart(Quote,Value);
        Out.OutputArchetypes.Add(MoveTemp(Archetype));
    }
    FOGEntityId Location=Work?WorkProject.LocationId:D.RequiredCraftFacilityLocationId;
    const FOGEntityId Actor=C.CraftingManifestationId.IsValid()?C.CraftingManifestationId:
        (C.InteractorEntityId.IsValid()?C.InteractorEntityId:C.RulerId);
    FOGWorldPresenceRecord Presence; bool Present=false;
    if (!Store.TryReadWorldPresence(Actor,Present,Presence,Error)) return false;
    if (!Location.IsValid() && Present && Presence.UpdatedWorldTick<=Tick) Location=Presence.LocationId;
    if (D.Work.DurationTicks>0 || C.ExecutionProjectId.IsValid())
    {
        bool Commandable=false;
        if (!FOGSovereigntyService(Store).CanCommandManifestation(C.RulerId,Actor,Tick,TEXT("project"),Commandable,Error)) return false;
        if (!Commandable && !CommissionedWorker(Store,D,C,Work,Tick,Commandable,Error)) return false;
        if (!Commandable || !Present || Presence.UpdatedWorldTick>Tick || Presence.LocationId!=Location)
            Out.MissingRequirements.Add(TEXT("Production requires its available assigned craftsperson at the actual work site."));
    }
    auto Requirements=OGObjectWork::Rules(C,Location,Tick,Work); bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,D.RequirementsJson,Requirements,Eligible,Error)) return false;
    if (!Eligible) Out.MissingRequirements.Add(TEXT("The authored local object requirements are not satisfied."));
    if (D.ItemDevelopment.Id.IsValid() && Out.bEnhancesSubject)
    {
        bool Qualified=false; FString Reason;
        if (!FOGEquipmentDevelopmentService::Qualify(Store,D,Out,Tick,Qualified,Out.ItemDevelopmentProof,Reason,Error)) return false;
        if (!Qualified) Out.MissingRequirements.Add(Reason);
        else AppendObjectServicePart(Quote,Write(Out.ItemDevelopmentProof.ToSharedRef()));
    }
    AppendObjectServicePart(Quote,Location.ToString());
    Out.bCanApply=Out.MissingRequirements.IsEmpty(); Out.ConfirmationToken=ObjectActionStableDigest(Quote); return true;
}
bool FOGObjectActionService::Apply(const UOGObjectActionDefinition& Definition,const FOGObjectActionPreview& Reviewed,
    const FOGEntityId& Request,int64 Tick,bool& Already,TArray<FOGEntityId>& Created,FString& Error)
{ return ApplyImpl(Definition,Reviewed,Request,Tick,Already,Created,Error,false); }
bool FOGObjectActionService::ApplyWithinTransaction(const UOGObjectActionDefinition& Definition,const FOGObjectActionPreview& Reviewed,
    const FOGEntityId& Request,int64 Tick,bool& Already,TArray<FOGEntityId>& Created,FString& Error)
{ return ApplyImpl(Definition,Reviewed,Request,Tick,Already,Created,Error,true); }
bool FOGObjectActionService::ApplyImpl(const UOGObjectActionDefinition& D,const FOGObjectActionPreview& Reviewed,
    const FOGEntityId& RequestId,int64 Tick,bool& AlreadyApplied,TArray<FOGEntityId>& CreatedItems,FString& Error,bool bRequiresCallerTransaction,
    const FOGWorldStrategicEffectExecutor& Effects,FOGCanonicalClockRuntime* Clock,bool bCompletingWork)
{
    AlreadyApplied=false; CreatedItems.Reset(); Error.Reset();
    if ((D.Work.DurationTicks>0 || Reviewed.Context.ExecutionProjectId.IsValid()) && !bCompletingWork)
    { Error=TEXT("Timed object production must execute through its actual Project and canonical clock."); return false; }
    if (!D.GameplayEffects.IsEmpty() && (!Effects || !Clock || !Clock->IsResolvingGameplayAction() || Clock->GetGameplayObservationTick()!=Tick))
    { Error=TEXT("Object World consequences require the authoritative gameplay execution transaction."); return false; }
    if (bRequiresCallerTransaction && !Store.IsWriteTransactionActive())
    { Error=TEXT("Cross-system object execution requires the caller's active write transaction."); return false; }
    if (!IsInGameThread() || !RequestId.IsValid() || Reviewed.ConfirmationToken.IsEmpty() || Reviewed.ActionId!=D.DefinitionId || Tick<0 ||
        !Store.BeginTransaction(Error)) return false;
    // The Store opens a savepoint when the reward/parent transaction is
    // already active. A failed operation must not leave partial wallet or
    // item mutations eligible for the caller's later commit.
    auto Fail=[&]()
    {
        FString RollbackError;
        if (!Store.RollbackTransaction(RollbackError)) Error+=TEXT(" | Rollback: ")+RollbackError;
        CreatedItems.Reset();
        return false;
    };
    bool Found=false; FOGWorldEvent Previous;
    if (!Store.TryReadWorldEvent(RequestId,Found,Previous,Error)) return Fail();
    if (Found)
    {
        TSharedPtr<FJsonObject> Receipt; FString Action,Token,Owner,Other,Subject;
        if (Previous.EventId!=RequestId || Previous.EventType!=ActionEvent ||
            Previous.PrimaryEntity!=Reviewed.Context.RulerId || Previous.WorldTick<0 || Previous.WorldTick>Tick ||
            !Object(Previous.PayloadJson,Receipt) ||
            !Receipt->TryGetStringField(TEXT("action_id"),Action) || Action!=D.DefinitionId.ToString() ||
            !Receipt->TryGetStringField(TEXT("confirmation_token"),Token) || Token!=Reviewed.ConfirmationToken ||
            !Receipt->TryGetStringField(TEXT("ruler_id"),Owner) || Owner!=Reviewed.Context.RulerId.ToString() ||
            !Receipt->TryGetStringField(TEXT("counterparty_id"),Other) || Other!=(Reviewed.Context.CounterpartyId.IsValid()?Reviewed.Context.CounterpartyId.ToString():TEXT("")) ||
            !Receipt->TryGetStringField(TEXT("selected_item_id"),Subject) || Subject!=(Reviewed.Context.SelectedItemId.IsValid()?Reviewed.Context.SelectedItemId.ToString():TEXT("")))
        { Error=TEXT("Request ID belongs to a different canonical object action."); return Fail(); }
        FString HealthRecipient;
        if ((Receipt->HasField(TEXT("health_recipient_id")) &&
             (!Receipt->TryGetStringField(TEXT("health_recipient_id"),HealthRecipient) ||
              HealthRecipient!=Reviewed.Context.HealthRecipientId.ToString())) ||
            (!Receipt->HasField(TEXT("health_recipient_id")) && Reviewed.Context.HealthRecipientId.IsValid()))
        { Error=TEXT("Request ID belongs to a different consumable recipient."); return Fail(); }
        if (Receipt->HasField(TEXT("retained_health_share")) &&
            !FOGCombatVitalityService(Store).VerifyRetainedHealthShare(Previous,Error)) return Fail();
        FString Practitioner;
        if ((Receipt->HasField(TEXT("practicing_manifestation_id")) &&
             (!Receipt->TryGetStringField(TEXT("practicing_manifestation_id"),Practitioner) ||
              Practitioner!=Reviewed.Context.PracticingManifestationId.ToString())) ||
            (!Receipt->HasField(TEXT("practicing_manifestation_id")) && Reviewed.Context.PracticingManifestationId.IsValid()))
        { Error=TEXT("Request ID belongs to a different practicing character."); return Fail(); }
        FString Crafter;
        if ((Receipt->HasField(TEXT("crafting_manifestation_id")) &&
             (!Receipt->TryGetStringField(TEXT("crafting_manifestation_id"),Crafter) ||
              Crafter!=Reviewed.Context.CraftingManifestationId.ToString())) ||
            (!Receipt->HasField(TEXT("crafting_manifestation_id")) && Reviewed.Context.CraftingManifestationId.IsValid()))
        { Error=TEXT("Request ID belongs to a different crafting character."); return Fail(); }
        if (!CheckWalletChangeReceipt(Receipt,Reviewed.Wallets,Error) ||
            !CheckPhysicalChangeReceipt(Store,Previous,Receipt,Error) ||
            !FOGEquipmentDevelopmentService::VerifyActionReceipt(Store,Previous,Error)) return Fail();
        const TArray<TSharedPtr<FJsonValue>>* Ids=nullptr;
        if (!Receipt->TryGetArrayField(TEXT("created_item_ids"),Ids)) { Error=TEXT("Stored object receipt is incomplete."); return Fail(); }
        int32 Ordinal=0;
        for (const auto& Value:*Ids)
        {
            FGuid Guid; FString Text;
            if (!Value || !Value->TryGetString(Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid())
            { Error=TEXT("Stored created-item ID is invalid."); return Fail(); }
            const FOGEntityId Id(Guid);
            if (Id!=ObjectOutputId(RequestId,Ordinal++) || !Previous.RelatedEntities.Contains(Id))
            { Error=TEXT("Stored created item does not match this action's exact output identity."); return Fail(); }
            bool Exists=false;
            FOGItemInstanceRecord Output;
            if (!Store.TryReadItemInstance(Id,Exists,Output,Error)) return Fail();
            TSharedPtr<FJsonObject> History;
            FString OriginAction,OriginEvent;
            // Later lawful transfer or consumption changes custody but not the
            // original action and event retained on this specific item.
            if (!Exists || Output.ItemId!=Id || Output.CreatedWorldTick!=Previous.WorldTick ||
                !Object(Output.HistoryStateJson,History) ||
                !History->TryGetStringField(TEXT("origin_object_action"),OriginAction) || OriginAction!=Action ||
                !History->TryGetStringField(TEXT("origin_event_id"),OriginEvent) || OriginEvent!=RequestId.ToString())
            { Error=TEXT("Stored created item no longer has matching canonical creation provenance."); return Fail(); }
            CreatedItems.Add(Id);
        }
        if (!Store.CommitTransaction(Error)) return Fail();
        AlreadyApplied=true; return true;
    }
    FOGObjectActionPreview Fresh;
    if (!Preview(D,Reviewed.Context,Tick,Fresh,Error)) return Fail();
    if (!Fresh.bCanApply || Fresh.ConfirmationToken!=Reviewed.ConfirmationToken)
    { Error=Fresh.bCanApply?TEXT("Objects, stock, prices or installed definitions changed. Review again."):FString::Join(Fresh.MissingRequirements,TEXT("\n")); return Fail(); }
    FOGCombatVitalityService Vitality(Store); FOGOwnedVitalityTransition EquipmentTransition;
    if ((Fresh.bRepairsSubject || Fresh.bEnhancesSubject) &&
        !Vitality.CaptureEquipmentStatTransition(Fresh.SubjectBefore.ItemId,nullptr,EquipmentTransition,Error,Tick))
        return Fail();
    for (const auto& Wallet:Fresh.Wallets)
        if (!Store.SetResourceBalance(Wallet.OwnerId,Wallet.ResourceId,Wallet.After,Error, Tick)) return Fail();
    TArray<TSharedPtr<FJsonValue>> Changes;
    TArray<FOGEntityId> TransferredItems;
    for (const auto& Input:Fresh.Inputs)
    {
        if (Input.Disposition==EOGObjectInputDisposition::Retain) continue;
        TArray<FOGEntityId> Received;
        if (!FOGPhysicalItemStack::Take(Store,Input.Item,Input.NewOwnerId,Input.UnitCount,RequestId,Tick,Received,Error,
            TEXT("last_object_action_event"),Fresh.Context.ExecutionProjectId)) return Fail();
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("item_id"),Input.Item.ItemId.ToString());
        Row->SetStringField(TEXT("definition_id"),Input.Item.DefinitionId.ToString());
        Row->SetStringField(TEXT("owner_before"),Input.Item.OwnerEntityId.ToString());
        Row->SetStringField(TEXT("owner_after"),Input.NewOwnerId.IsValid()?Input.NewOwnerId.ToString():TEXT(""));
        Row->SetStringField(TEXT("units_exact"),LexToString(Input.UnitCount));
        Row->SetNumberField(TEXT("recipe_input_index"),Input.RecipeInputIndex);
        if (Input.SourceContainerId.IsValid()) Row->SetStringField(TEXT("source_container_id"),Input.SourceContainerId.ToString());
        TArray<TSharedPtr<FJsonValue>> ReceivedIds;
        for (const auto& Id:Received)
        {
            ReceivedIds.Add(MakeShared<FJsonValueString>(Id.ToString()));
            TransferredItems.AddUnique(Id);
        }
        Row->SetArrayField(TEXT("received_item_ids"),MoveTemp(ReceivedIds));
        Row->SetStringField(TEXT("disposition"),Input.Disposition==EOGObjectInputDisposition::Consume?TEXT("consumed"):TEXT("transferred"));
        Changes.Add(MakeShared<FJsonValueObject>(Row));
    }
    if (Fresh.bRepairsSubject)
    {
        auto Subject=Fresh.SubjectBefore; Subject.DurabilityStateJson=Fresh.SubjectDurabilityAfter;
        TSharedPtr<FJsonObject> History;
        if (!Object(Subject.HistoryStateJson,History)) { Error=TEXT("Stored repair provenance is invalid."); return Fail(); }
        History->SetStringField(TEXT("last_repair_event"),RequestId.ToString());
        History->SetStringField(FOGPhysicalItemStack::MutationTickField,LexToString(Tick));
        Subject.HistoryStateJson=Write(History.ToSharedRef());
        if (!Store.UpsertItemInstance(Subject,Tick,Error)) return Fail();
    }
    TSharedPtr<FJsonObject> ItemDevelopment;
    if (Fresh.bEnhancesSubject)
    {
        auto Subject=Fresh.SubjectBefore;
        Subject.CurrentRankId=Fresh.EnhancedRankId;
        Subject.QualityId=Fresh.EnhancedQualityId;
        TSharedPtr<FJsonObject> History;
        if (!Object(Subject.HistoryStateJson,History)) { Error=TEXT("Stored item provenance is invalid."); return Fail(); }
        History->SetStringField(TEXT("last_enhancement_event"),RequestId.ToString());
        History->SetStringField(FOGPhysicalItemStack::MutationTickField,LexToString(Tick));
        Subject.HistoryStateJson=Write(History.ToSharedRef());
        if (D.ItemDevelopment.Id.IsValid() && !FOGEquipmentDevelopmentService::Apply(Store,D,Fresh,RequestId,Tick,
            Changes,Subject,ItemDevelopment,Error)) return Fail();
        if (Subject.DefinitionId!=Fresh.EnhancedObjectId)
        { Error=TEXT("The installed item development did not produce its exact reviewed model."); return Fail(); }
        if (!Store.UpsertItemInstance(Subject,Tick,Error)) return Fail();
    }
    int32 Ordinal=0;
    for (int32 OutputIndex=0;OutputIndex<Fresh.Outputs.Num();++OutputIndex)
    {
        const auto& Output=Fresh.Outputs[OutputIndex];
        for (int32 I=0;I<Output.InstanceCount;++I)
        {
            FOGItemInstanceRecord Item=Fresh.OutputArchetypes[OutputIndex];
            Item.CreatedWorldTick=Tick;
            Item.ItemId=ObjectOutputId(RequestId,Ordinal++);
            bool Exists=false; FName Kind; FString State; int64 Revision=0;
            if (!Store.TryReadEntity(Item.ItemId,Exists,Kind,State,Revision,Error)) return Fail();
            if (Exists) { Error=TEXT("Output identity already exists without this action's receipt."); return Fail(); }
            auto History=MakeShared<FJsonObject>(); History->SetStringField(TEXT("origin_object_action"),D.DefinitionId.ToString());
            History->SetStringField(TEXT("origin_event_id"),RequestId.ToString()); Item.HistoryStateJson=Write(History);
            if (!Store.UpsertItemInstance(Item,Tick,Error)) return Fail();
            CreatedItems.Add(Item.ItemId);
        }
    }
    FString OfferPublication;
    if (Fresh.OfferId.IsValid() && !Fresh.Context.ExecutionProjectId.IsValid())
    {
        TSharedPtr<FJsonObject> Offer;
        if (!Object(Fresh.OfferStateJson,Offer)) { Error=TEXT("Canonical offer snapshot is invalid."); return Fail(); }
        if (Fresh.OfferRemaining>0) Offer->SetStringField(TEXT("remaining_uses_exact"),LexToString(Fresh.OfferRemaining-1));
        Offer->TryGetStringField(TEXT("publication_event_id"),OfferPublication);
        Offer->SetStringField(TEXT("availability_tick_exact"),LexToString(Tick));
        Offer->SetStringField(TEXT("availability_receipt_version"),TEXT("v1"));
        Offer->SetStringField(TEXT("availability_event_id"),RequestId.ToString());
        if (!Store.UpsertEntity(Fresh.OfferId,TEXT("object_action_offer"),Tick,Write(Offer.ToSharedRef()),Error)) return Fail();
    }
    auto Receipt=MakeShared<FJsonObject>();
    if (Fresh.Context.CraftingManifestationId.IsValid())
    {
        Receipt->SetStringField(TEXT("crafting_manifestation_id"),Fresh.Context.CraftingManifestationId.ToString());
        Receipt->SetStringField(TEXT("crafting_skill_id"),D.RequiredCrafterSkillId.ToString());
    }
    if (Fresh.CraftFacilityLocationId.IsValid())
        Receipt->SetStringField(TEXT("craft_facility_location_id"),Fresh.CraftFacilityLocationId.ToString());
    if (Fresh.OperationalFacilityId.IsValid())
    {
        Receipt->SetStringField(TEXT("operational_facility_id"),Fresh.OperationalFacilityId.ToString());
        Receipt->SetStringField(TEXT("operational_facility_receipt_id"),Fresh.OperationalFacilityReceiptId.ToString());
    }
    if (Fresh.RecipeKnowledgeSourceEventId.IsValid())
    {
        Receipt->SetStringField(TEXT("recipe_discovery_id"),D.RequiredRecipeDiscoveryId.ToString());
        Receipt->SetStringField(TEXT("recipe_knowledge_source_event_id"),Fresh.RecipeKnowledgeSourceEventId.ToString());
    }
    if (Fresh.OfferId.IsValid() && !Fresh.Context.ExecutionProjectId.IsValid())
    {
        Receipt->SetStringField(TEXT("offer_id"),Fresh.OfferId.ToString());
        Receipt->SetStringField(TEXT("offer_publication_event_id"),OfferPublication);
        Receipt->SetStringField(TEXT("offer_uses_before_exact"),LexToString(Fresh.OfferRemaining));
        Receipt->SetStringField(TEXT("offer_uses_after_exact"),LexToString(Fresh.OfferRemaining== -1 ? -1 : Fresh.OfferRemaining-1));
    }
    if (Fresh.bGrantsPractice)
    {
        Receipt->SetStringField(TEXT("practicing_manifestation_id"),Fresh.Context.PracticingManifestationId.ToString());
        Receipt->SetStringField(TEXT("proficiency_id"),Fresh.PracticeAfter.ProficiencyId.ToString());
        Receipt->SetStringField(TEXT("practice_tool_id"),Fresh.PracticeToolId.ToString());
        Receipt->SetStringField(TEXT("practice_value_before_exact"),LexToString(Fresh.PracticeBefore.ProficiencyValue));
        Receipt->SetStringField(TEXT("practice_value_after_exact"),LexToString(Fresh.PracticeAfter.ProficiencyValue));
        Receipt->SetStringField(TEXT("practice_grade_before"),Fresh.PracticeBefore.GradeId.ToString());
        Receipt->SetStringField(TEXT("practice_grade_after"),Fresh.PracticeAfter.GradeId.ToString());
    }
    Receipt->SetStringField(TEXT("action_id"),D.DefinitionId.ToString());
    Receipt->SetStringField(TEXT("definition_fingerprint"),D.Fingerprint());
    Receipt->SetStringField(TEXT("confirmation_token"),Reviewed.ConfirmationToken);
    Receipt->SetStringField(TEXT("ruler_id"),Fresh.Context.RulerId.ToString());
    Receipt->SetStringField(TEXT("counterparty_id"),Fresh.Context.CounterpartyId.IsValid()?Fresh.Context.CounterpartyId.ToString():TEXT(""));
    Receipt->SetStringField(TEXT("selected_item_id"),Fresh.Context.SelectedItemId.IsValid()?Fresh.Context.SelectedItemId.ToString():TEXT(""));
    if (Fresh.Context.ExecutionProjectId.IsValid()) Receipt->SetStringField(TEXT("project_id"),Fresh.Context.ExecutionProjectId.ToString());
    Receipt->SetStringField(TEXT("physical_change_receipt"),TEXT("v1"));
    Receipt->SetArrayField(TEXT("item_changes"),MoveTemp(Changes));
    TArray<TSharedPtr<FJsonValue>> Outputs,Wallets;
    for (const auto& Id:CreatedItems) Outputs.Add(MakeShared<FJsonValueString>(Id.ToString()));
    Receipt->SetArrayField(TEXT("created_item_ids"),MoveTemp(Outputs));
    for (const auto& W:Fresh.Wallets)
    {
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("owner_id"),W.OwnerId.ToString());
        Row->SetStringField(TEXT("resource_id"),W.ResourceId.ToString()); Row->SetStringField(TEXT("before_exact"),LexToString(W.Before));
        Row->SetStringField(TEXT("after_exact"),LexToString(W.After)); Wallets.Add(MakeShared<FJsonValueObject>(Row));
    }
    Receipt->SetArrayField(TEXT("wallet_changes"),MoveTemp(Wallets));
    if (Fresh.bRepairsSubject)
    {
        Receipt->SetStringField(TEXT("repaired_item_id"),Fresh.SubjectBefore.ItemId.ToString());
        Receipt->SetStringField(TEXT("durability_before"),Fresh.SubjectBefore.DurabilityStateJson);
        Receipt->SetStringField(TEXT("durability_after"),Fresh.SubjectDurabilityAfter);
    }
    if (Fresh.bEnhancesSubject)
    {
        Receipt->SetStringField(TEXT("enhanced_item_id"),Fresh.SubjectBefore.ItemId.ToString());
        Receipt->SetStringField(TEXT("rank_before"),Fresh.SubjectBefore.CurrentRankId.ToString());
        Receipt->SetStringField(TEXT("rank_after"),Fresh.EnhancedRankId.ToString());
        Receipt->SetStringField(TEXT("quality_before"),Fresh.SubjectBefore.QualityId.ToString());
        Receipt->SetStringField(TEXT("quality_after"),Fresh.EnhancedQualityId.ToString());
        if (Fresh.EnhancedObjectId!=Fresh.SubjectBefore.DefinitionId)
        {
            Receipt->SetStringField(TEXT("object_before"),Fresh.SubjectBefore.DefinitionId.ToString());
            Receipt->SetStringField(TEXT("object_after"),Fresh.EnhancedObjectId.ToString());
        }
        if (ItemDevelopment) Receipt->SetObjectField(TEXT("item_development"),ItemDevelopment);
    }
    if (Fresh.bRestoresHealth)
    {
        Receipt->SetStringField(TEXT("battle_id"),Fresh.HealthBattleId.ToString());
        Receipt->SetStringField(TEXT("health_recipient_id"),Fresh.Context.HealthRecipientId.ToString());
        if (Fresh.HealthMaximum.HasExactAccumulation() && D.RestoreHealthBps>0 && D.RestoreHealthBps<10000 &&
            !Vitality.CaptureRetainedHealthShare(Fresh.Context.HealthRecipientId,D.RestoreHealthBps,Tick,
                Fresh.HealthBefore,Fresh.HealthMaximum,Fresh.HealthAfter,*Receipt,Error)) return Fail();
        auto Delta=MakeShared<FJsonObject>();
        Delta->SetStringField(TEXT("unit_id"),Fresh.Context.HealthRecipientId.ToString());
        Delta->SetStringField(TEXT("hp_before"),Fresh.HealthBefore.ToDebugString());
        Delta->SetStringField(TEXT("hp_after"),Fresh.HealthAfter.ToDebugString());
        Delta->SetStringField(TEXT("hp_exact_before"),Fresh.HealthBefore.ToExactString());
        Delta->SetStringField(TEXT("hp_exact_after"),Fresh.HealthAfter.ToExactString());
        Delta->SetStringField(TEXT("max_hp_after"),Fresh.HealthMaximum.ToDebugString());
        Delta->SetStringField(TEXT("max_hp_exact_after"),Fresh.HealthMaximum.ToExactString());
        TArray<TSharedPtr<FJsonValue>> Deltas;
        Deltas.Add(MakeShared<FJsonValueObject>(Delta));
        Receipt->SetArrayField(TEXT("unit_deltas"),MoveTemp(Deltas));
    }
    FOGEntityId EffectLocation=Fresh.CraftFacilityLocationId;
    FOGWorldPresenceRecord EffectPresence; bool PresenceFound=false;
    const auto EffectActor=Fresh.Context.CraftingManifestationId.IsValid()?Fresh.Context.CraftingManifestationId:
        (Fresh.Context.InteractorEntityId.IsValid()?Fresh.Context.InteractorEntityId:Fresh.Context.RulerId);
    if (!Store.TryReadWorldPresence(EffectActor,PresenceFound,EffectPresence,Error)) return Fail();
    if (!EffectLocation.IsValid() && PresenceFound && EffectPresence.UpdatedWorldTick<=Tick) EffectLocation=EffectPresence.LocationId;
    auto EffectContext=OGObjectWork::Rules(Fresh.Context,EffectLocation,Tick);
    Receipt->SetStringField(TEXT("actor_id"),EffectContext.ActorId.ToString());
    Receipt->SetStringField(TEXT("subject_id"),EffectContext.SubjectId.ToString());
    Receipt->SetStringField(TEXT("target_id"),EffectContext.TargetId.ToString());
    Receipt->SetStringField(TEXT("location_id"),EffectContext.LocationId.ToString());
    if (!OGObjectWork::PutOrigin(Store,Fresh.Context,Tick,Receipt,Error) ||
        !OGObjectWork::ResolveReceiptArrays(D.GameplayEffects,EffectContext,Receipt,Error)) return Fail();
    FOGWorldEvent Event; Event.EventId=RequestId; Event.EventType=ActionEvent; Event.WorldTick=Tick;
    Event.PrimaryEntity=Fresh.Context.RulerId; Event.bChronicleEligible=true; Event.PayloadJson=Write(Receipt);
    if (Fresh.Context.CounterpartyId.IsValid()) Event.RelatedEntities.Add(Fresh.Context.CounterpartyId);
    if (Fresh.Context.SourceEventId.IsValid()) Event.RelatedEntities.AddUnique(Fresh.Context.SourceEventId);
    if (Fresh.OfferId.IsValid()) Event.RelatedEntities.AddUnique(Fresh.OfferId);
    if (Fresh.CraftFacilityLocationId.IsValid()) Event.RelatedEntities.AddUnique(Fresh.CraftFacilityLocationId);
    if (Fresh.OperationalFacilityId.IsValid()) Event.RelatedEntities.AddUnique(Fresh.OperationalFacilityId);
    for (const auto& I:Fresh.Inputs) Event.RelatedEntities.AddUnique(I.Item.ItemId);
    for (const auto& Id:TransferredItems) Event.RelatedEntities.AddUnique(Id);
    for (const auto& Id:CreatedItems) Event.RelatedEntities.AddUnique(Id);
    if (Fresh.bRepairsSubject || Fresh.bEnhancesSubject) Event.RelatedEntities.AddUnique(Fresh.SubjectBefore.ItemId);
    if (ItemDevelopment) Event.RelatedEntities.AddUnique(OGObjectWork::Id(ItemDevelopment,TEXT("receipt_id")));
    if (Fresh.bRestoresHealth) Event.RelatedEntities.AddUnique(Fresh.Context.HealthRecipientId);
    if (Fresh.bGrantsPractice) Event.RelatedEntities.AddUnique(Fresh.Context.PracticingManifestationId);
    if (Fresh.Context.CraftingManifestationId.IsValid()) Event.RelatedEntities.AddUnique(Fresh.Context.CraftingManifestationId);
    if (!(EquipmentTransition.Origin?
            Vitality.AppendOwnedStatTransitionReceipt(EquipmentTransition,nullptr,Event,Error):
            Store.AppendWorldEvent(Event,Error)) ||
        (Fresh.bGrantsPractice && !FOGInventoryEquipmentService(Store).SetPracticeProficiency(Fresh.PracticeAfter,Event.EventId,Error)) ||
        (Fresh.bRestoresHealth && !FOGCombatVitalityService(Store).CommitConsumableRestoration(
            Fresh.Context.HealthRecipientId,D.RestoreHealthBps,Event,Error))) return Fail();
    if (ItemDevelopment)
    {
        if (!FOGEquipmentDevelopmentService::VerifyActionReceipt(Store,Event,Error)) return Fail();
        bool Bound=false; FOGEquipmentBindingRecord Binding; FOGItemInstanceRecord Item;
        if (!Store.TryReadEquipmentBindingByItem(Fresh.SubjectBefore.ItemId,Bound,Binding,Error)) return Fail();
        if (Bound)
        {
            bool Exists=false,Compatible=false;
            if (!Store.TryReadItemInstance(Binding.ItemId,Exists,Item,Error) || !Exists ||
                !FOGEquipmentGameplayService(Store).CanAttach(Binding.WearerEntityId,Item,Binding.SlotId,Tick,Compatible,Error)) return Fail();
            if (!Compatible) { Error=TEXT("The developed item is incompatible with its current physical attachment."); return Fail(); }
            FOGCharacterManifestationRecord Wearer;
            if (!Store.TryReadCharacterManifestation(Binding.WearerEntityId,Exists,Wearer,Error)) return Fail();
            if (Exists)
            {
                FOGCharacterEffectiveKitProjection Kit;
                if (!FOGCharacterEffectiveKit::Resolve(Store,Wearer.ManifestationId,Wearer.IdentityId,Wearer.ActiveVersionId,Tick,nullptr,Kit,Error)) return Fail();
            }
        }
    }
    if (!D.GameplayEffects.IsEmpty())
    {
        bool Applied=false; FString Reason;
        if (!Effects(D.GameplayEffects,EffectContext,Event.EventId,Applied,Reason,Error) || !Applied)
        { if (Error.IsEmpty()) Error=Reason.IsEmpty()?TEXT("The actual object consequence could not execute."):Reason; return Fail(); }
    }
    if (!Store.CommitTransaction(Error)) return Fail();
    return true;
}
bool FOGObjectActionService::PublishOffer(const UOGObjectActionDefinition& Definition,
    const FOGEntityId& Counterparty, const FOGEntityId& AllowedRuler, int64 RemainingUses,
    int64 Opens, int64 Closes, const FOGEntityId& RequestId, int64 Tick, FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || !Store.BeginTransaction(Error)) return false;
    if (PublishOfferInTransaction(Definition, Counterparty, AllowedRuler, RemainingUses,
            Opens, Closes, RequestId, Tick, Error) && Store.CommitTransaction(Error)) return true;
    FString Ignored;
    Store.RollbackTransaction(Ignored);
    return false;
}

FOGEntityId FOGObjectActionService::AuthoredPublicationId(const FOGEntityId& Counterparty,
    const FOGContentId& PublicationId, const FOGContentId& ActionId)
{
    return StableId(TEXT("object_offer_allocation|") + Counterparty.ToString() +
        TEXT("|") + PublicationId.ToString() + TEXT("|") + ActionId.ToString());
}

bool FOGObjectActionService::MatchesLegacyAuthoredOfferQuote(const FOGEntityId& Counterparty,
    const FOGObjectOfferSpecification& Spec,const FString& Quote,int64 Tick) const
{
    bool Proven=false;
    FString Error;
    return ReadActiveAuthoredAllocation(Counterparty,Spec,Tick,Proven,Error,&Quote) && Proven;
}
bool FOGObjectActionService::ReadActiveAuthoredAllocation(const FOGEntityId& Counterparty,
    const FOGObjectOfferSpecification& Spec, int64 Tick, bool& Active, FString& Error,
    const FString* ExpectedLegacyQuote) const
{
    Active=false;
    const auto Id=OfferId(Counterparty,Spec.ActionId);
    bool Found=false;
    FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Id,Found,Kind,State,Revision,Error)) return false;
    TSharedPtr<FJsonObject> Offer;
    if (!Found || Kind!=TEXT("object_action_offer") || !Object(State,Offer) ||
        (ExpectedLegacyQuote && State!=*ExpectedLegacyQuote)) return true;
    const auto ExpectedPublication=AuthoredPublicationId(Counterparty,Spec.PublicationId,Spec.ActionId);
    FString RetainedPublication, Action, Merchant, Allowed;
    int64 Opens=0,Closes=0,Remaining=0,AvailabilityTick=0;
    const bool bHasPublication=Offer->HasField(TEXT("publication_event_id"));
    if (ExpectedLegacyQuote && bHasPublication) return true;
    if (bHasPublication &&
        (!Offer->TryGetStringField(TEXT("publication_event_id"),RetainedPublication) ||
         RetainedPublication!=ExpectedPublication.ToString()))
        return true;
    if (!Offer->TryGetStringField(TEXT("action_id"),Action) || Action!=Spec.ActionId.ToString() ||
        !Offer->TryGetStringField(TEXT("counterparty_id"),Merchant) || Merchant!=Counterparty.ToString() ||
        !Offer->TryGetStringField(TEXT("allowed_ruler_id"),Allowed) ||
        Allowed!=(Spec.AllowedRulerId.IsValid()?Spec.AllowedRulerId.ToString():TEXT("")) ||
        !Integer(Offer,TEXT("opens_tick_exact"),Opens) || Opens!=Spec.OpensTick ||
        !Integer(Offer,TEXT("closes_tick_exact"),Closes) || Closes!=Spec.ClosesTick ||
        !Integer(Offer,TEXT("remaining_uses_exact"),Remaining) ||
        (ExpectedLegacyQuote ? (Spec.RemainingUses==-1 ? Remaining!=-1 : Remaining<=0 || Remaining>Spec.RemainingUses)
                             : Remaining!=Spec.RemainingUses) ||
        (Offer->HasField(TEXT("availability_tick_exact")) &&
         (!Integer(Offer,TEXT("availability_tick_exact"),AvailabilityTick) || AvailabilityTick<0 || AvailabilityTick>Tick)))
        return true;
    if (!CheckOfferAvailabilityReceipt(Store,Id,Offer,Action,Merchant,Allowed,Remaining,AvailabilityTick,Error)) return false;
    // A legacy balance can be attributed only when the exact expected
    // immutable publication is the unique matching retained allocation.
    bool Proven=false;
    if (!FindOfferPublication(Store,Id,Offer,Action,Merchant,Allowed,Opens,Closes,Remaining,Tick,Proven,Error,
            bHasPublication ? nullptr : &ExpectedPublication, bHasPublication ? nullptr : &Spec.RemainingUses)) return false;
    if (!Proven) return true;
    Active=true;
    return true;
}

bool FOGObjectActionService::PublishOffers(const UOGObjectOfferDefinition& Profile,
    const FOGEntityId& Counterparty, int64 Tick, FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || !Profile.ValidateDefinition(Error)) return false;
    auto* Library = UOGDefinitionLibrary::Get();
    if (!Library)
    {
        Error = TEXT("The installed object action library is unavailable.");
        return false;
    }
    if (!Store.BeginTransaction(Error)) return false;

    for (const FOGObjectOfferSpecification& Offer : Profile.Offers)
    {
        const auto* Action = Cast<UOGObjectActionDefinition>(Library->Resolve(TEXT("object_action"), Offer.ActionId));
        // Keep the original publication identity so saved receipts still prevent stock refills.
        const FOGEntityId RequestId = AuthoredPublicationId(Counterparty,Offer.PublicationId,Offer.ActionId);
        if (!Action || !PublishOfferInTransaction(*Action, Counterparty, Offer.AllowedRulerId,
                Offer.RemainingUses, Offer.OpensTick, Offer.ClosesTick, RequestId, Tick, Error))
        {
            FString Ignored;
            Store.RollbackTransaction(Ignored);
            Error = TEXT("Could not publish offer ") + Offer.ActionId.ToString() +
                TEXT(". ") + (Error.IsEmpty() ? FString(TEXT("The installed allocation is unavailable.")) : Error);
            return false;
        }
    }
    if (EnrollStandingSupply(Profile,Counterparty,Tick,Error) && Store.CommitTransaction(Error)) return true;
    FString Ignored;
    Store.RollbackTransaction(Ignored);
    return false;
}

bool FOGObjectActionService::PublishOfferInTransaction(const UOGObjectActionDefinition& D,
    const FOGEntityId& Counterparty, const FOGEntityId& AllowedRuler, int64 RemainingUses,
    int64 Opens, int64 Closes, const FOGEntityId& RequestId, int64 Tick, FString& Error)
{
    FString State; int64 Revision=0;
    if (!D.ValidateDefinition(Error) || !D.UsesCounterparty() || !RequestId.IsValid() || Tick<0 ||
        RemainingUses < -1 || Opens<0 || (Closes!=-1 && Closes<=Opens) ||
        !ReadParty(Store,Counterparty,D.CounterpartyEntityKind,State,Revision,Error)) return false;
    if (AllowedRuler.IsValid() && !ReadParty(Store,AllowedRuler,TEXT("ruler"),State,Revision,Error)) return false;
    auto Offer=MakeShared<FJsonObject>(); Offer->SetStringField(TEXT("action_id"),D.DefinitionId.ToString());
    Offer->SetStringField(TEXT("counterparty_id"),Counterparty.ToString());
    Offer->SetStringField(TEXT("allowed_ruler_id"),AllowedRuler.IsValid()?AllowedRuler.ToString():TEXT(""));
    Offer->SetStringField(TEXT("remaining_uses_exact"),LexToString(RemainingUses));
    Offer->SetStringField(TEXT("opens_tick_exact"),LexToString(Opens));
    Offer->SetStringField(TEXT("closes_tick_exact"),LexToString(Closes));
    const auto Id=OfferId(Counterparty,D.DefinitionId); const FString Json=Write(Offer);
    bool Found=false; FOGWorldEvent Prior;
    if (!Store.TryReadWorldEvent(RequestId,Found,Prior,Error)) return false;
    if (Found)
    {
        if (Prior.EventType!=OfferEvent || Prior.PrimaryEntity!=Id || Prior.PayloadJson!=Json)
        { Error=TEXT("Offer request ID belongs to a different event."); return false; }
        return true; // Never replenish already-consumed stock on publication retries.
    }
    bool CurrentFound=false;
    FName CurrentKind; FString CurrentState; int64 CurrentRevision=0;
    if (!Store.TryReadEntity(Id,CurrentFound,CurrentKind,CurrentState,CurrentRevision,Error)) return false;
    if (CurrentFound)
    {
        TSharedPtr<FJsonObject> Current;
        if (CurrentKind!=TEXT("object_action_offer") || !Object(CurrentState,Current))
        { Error=TEXT("Cannot replace an unrelated or invalid canonical merchant allocation."); return false; }
        int64 AvailableSince=0;
        if (Current->HasField(TEXT("availability_tick_exact")) &&
            (!Integer(Current,TEXT("availability_tick_exact"),AvailableSince) || AvailableSince<0 || AvailableSince>Tick))
        { Error=TEXT("A new merchant allocation cannot precede retained availability."); return false; }
        if (Current->HasField(TEXT("publication_event_id")))
        {
            FString Source; FGuid SourceId;
            FOGWorldEvent CurrentPublication; bool HasPublication=false;
            if (!Current->TryGetStringField(TEXT("publication_event_id"),Source) ||
                !FGuid::Parse(Source,SourceId) || !SourceId.IsValid())
            { Error=TEXT("Current merchant allocation has invalid publication identity."); return false; }
            if (!Store.TryReadWorldEvent(FOGEntityId(SourceId),HasPublication,CurrentPublication,Error)) return false;
            if (!HasPublication || CurrentPublication.EventType!=OfferEvent || CurrentPublication.PrimaryEntity!=Id ||
                CurrentPublication.WorldTick<0 || CurrentPublication.WorldTick>Tick)
            { Error=TEXT("A new merchant allocation requires valid prior publication chronology."); return false; }
        }
    }
    Offer->SetStringField(TEXT("publication_event_id"),RequestId.ToString());
    Offer->SetStringField(TEXT("availability_receipt_version"),TEXT("v1"));
    Offer->SetStringField(TEXT("availability_tick_exact"),LexToString(Tick));
    if (!Store.UpsertEntity(Id,TEXT("object_action_offer"),Tick,Write(Offer),Error)) return false;
    FOGWorldEvent Event; Event.EventId=RequestId; Event.EventType=OfferEvent; Event.PrimaryEntity=Id;
    Event.RelatedEntities={Counterparty}; if (AllowedRuler.IsValid()) Event.RelatedEntities.Add(AllowedRuler);
    Event.WorldTick=Tick; Event.PayloadJson=Json;
    return Store.AppendWorldEvent(Event,Error);
}
