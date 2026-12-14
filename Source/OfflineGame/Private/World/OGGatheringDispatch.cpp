#include "World/OGGatheringDispatch.h"
#include "World/OGProjectService.h"

#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "Runtime/OGReportService.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGDispatchService.h"
#include "World/OGDispatchAuthored.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGWorldExplorationService.h"
#include "World/OGEcologySourceState.h"
#include "World/OGInventoryStorageService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGSovereigntyService.h"
#include "World/OGCharacterWorldStateService.h"

namespace
{
const FName ResolverKey=FOGDispatchService::AuthoredResolverKey();
const FName StartedEvent(TEXT("dispatch.gathering_started"));
const FName ResolvedEvent(TEXT("dispatch.gathering_resolved"));
const FName AuthoredStartedEvent(TEXT("dispatch.authored_started"));
const FName AuthoredResolvedEvent(TEXT("dispatch.authored_resolved"));

struct FGatheringPlan
{
    FOGContentId Definition,Resource;
    FOGEntityId Territory,Origin;
    FOGDispatchEcologySource Ecology;
    FString Name,ResourceName;
    int64 Amount=0;
};

bool Parse(const FString& Json,TSharedPtr<FJsonObject>& Out)
{ return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Out) && Out.IsValid(); }
FString Serialize(const TSharedRef<FJsonObject>& Object)
{
    FString Result; FJsonSerializer::Serialize(Object,TJsonWriterFactory<>::Create(&Result)); return Result;
}
bool GuidField(const FJsonObject& Json,const TCHAR* Field,FOGEntityId& Out)
{
    FString Text; FGuid Guid;
    if (!Json.TryGetStringField(Field,Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid()) return false;
    Out=FOGEntityId(Guid); return true;
}
void WriteEcology(FJsonObject& Plan, const FOGDispatchEcologySource& Ecology)
{
    Plan.SetStringField(TEXT("ecology_source_id"), Ecology.OriginalId);
    Plan.SetStringField(TEXT("ecology_rule_id"), Ecology.HarvestRule.ToString());
    Plan.SetStringField(TEXT("ecology_item_id"), Ecology.RewardItem.ToString());
    Plan.SetStringField(TEXT("ecology_compartment_type"), Ecology.CompartmentType.ToString());
}

bool ReadEcology(const FJsonObject& Plan, FOGDispatchEcologySource& Ecology, const FOGContentId& Resource, int64 Amount)
{
    if (!Plan.HasField(TEXT("ecology_source_id"))) return Resource.IsValid();
    if (!Plan.TryGetStringField(TEXT("ecology_source_id"), Ecology.OriginalId) || Ecology.OriginalId.IsEmpty() ||
        !Plan.TryGetStringField(TEXT("ecology_rule_id"), Ecology.HarvestRule.Value) || !Ecology.HarvestRule.IsValid() ||
        !Plan.TryGetStringField(TEXT("ecology_item_id"), Ecology.RewardItem.Value) ||
        !Plan.TryGetStringField(TEXT("ecology_compartment_type"), Ecology.CompartmentType.Value)) return false;
    if (Resource.IsValid()) return Ecology.RewardItem.IsEmpty() && Ecology.CompartmentType.IsEmpty();
    return Resource.IsEmpty() && Ecology.RewardItem.IsValid() && Ecology.CompartmentType.IsValid() && Amount <= MAX_int32;
}

const UOGEcologyHarvestDefinition* FindEcologyRule(const FOGContentId& Id)
{
    const auto* Library = UOGDefinitionLibrary::Get();
    return Library ? Cast<UOGEcologyHarvestDefinition>(Library->Resolve(UOGEcologyHarvestDefinition::SystemId(), Id)) : nullptr;
}

bool MatchesEcologySite(const UOGEcologyHarvestDefinition& Rule, const FString& OriginalId,
    const FOGEntityId& Location, const FOGContentId& Resource, int64 Amount)
{
    FString RuleError;
    return Rule.ValidateDefinition(RuleError) && Rule.SurveySites.FindRef(OriginalId) == Location &&
        Rule.RewardResource == Resource && Rule.RewardAmount == Amount;
}

bool ClaimsAuthoredDispatchPolicy(const FOGDispatchRecord& Order)
{
    TSharedPtr<FJsonObject> Json;
    FString Schema;
    return Parse(Order.AbortPolicyJson, Json) && Json->TryGetStringField(TEXT("schema"), Schema) &&
        FName(*Schema) == ResolverKey;
}

bool DecodePlan(const FOGDispatchRecord& Order,FGatheringPlan& Out)
{
    TSharedPtr<FJsonObject> Json; FString Schema,Definition,Resource,Amount;
    if (!Parse(Order.AbortPolicyJson,Json) ||
        !Json->TryGetStringField(TEXT("schema"),Schema) || Schema!=ResolverKey.ToString() ||
        !Json->TryGetStringField(TEXT("definition_id"),Definition) ||
        !Json->TryGetStringField(TEXT("name"),Out.Name) ||
        !GuidField(*Json,TEXT("territory_id"),Out.Territory)) return false;
    Out.Definition=FOGContentId(Definition);
    if (!Out.Definition.IsValid()) return false;

    if (Order.Type!=EOGDispatchType::Gathering)
    {
        FString AuthoredPlan;
        return GuidField(*Json,TEXT("origin_location_id"),Out.Origin) &&
            Json->TryGetStringField(TEXT("authored_plan"),AuthoredPlan) && !AuthoredPlan.IsEmpty();
    }

    Out.Origin=Order.TargetEntityId;
    if (!Json->TryGetStringField(TEXT("resource_id"),Resource) ||
        !Json->TryGetStringField(TEXT("resource_name"),Out.ResourceName) ||
        !Json->TryGetStringField(TEXT("amount_exact"),Amount) || !LexTryParseString(Out.Amount,*Amount) ||
        Amount!=LexToString(Out.Amount) || Out.Amount<=0) return false;
    Out.Resource=FOGContentId(Resource);
    return ReadEcology(*Json, Out.Ecology, Out.Resource, Out.Amount);
}
TArray<TSharedPtr<FJsonValue>> DispatchPartyJson(const TArray<FOGEntityId>& Participants)
{
    TArray<TSharedPtr<FJsonValue>> Ids;
    for (const auto& Id:Participants) Ids.Add(MakeShared<FJsonValueString>(Id.ToString()));
    return Ids;
}

bool IsDistinctDispatchParty(const TArray<FOGEntityId>& Participants)
{
    TSet<FOGEntityId> Seen;
    for (const auto& Id:Participants)
    {
        if (!Id.IsValid() || Seen.Contains(Id)) return false;
        Seen.Add(Id);
    }
    return true;
}

FOGContentId DueContent(const FOGEntityId& Dispatch)
{ return FOGDispatchService::AuthoredDueContentId(Dispatch); }

bool HasHoldingAccess(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGEntityId& Territory,
    const FOGEntityId& Location,int64 Tick,bool& Allowed,FString& Error)
{
    return FOGTerritoryControlService(Store).HasSecuredControlAtLocation(
        Location, Ruler, Territory, Tick, Allowed, Error);
}
bool ReadStock(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGContentId& Resource,int64& Out,FString& Error,int64 Tick)
{
    bool Found=false; Out=0;
    if (!Store.TryReadResourceBalance(Owner,Resource,Found,Out,Error, Tick)) return false;
    if (!Found) Out=0;
    if (Out>=0) return true;
    Error=TEXT("The saved resource balance is invalid."); return false;
}
bool IsActiveOwned(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGEntityId& Participant,int64 Tick,bool& Owned,FString& Error)
{
    Owned=false;
    bool Found=false;
    bool Commandable=false;
    if (!FOGSovereigntyService(Store).CanCommandManifestation(Ruler,Participant,Tick,NAME_None,Commandable,Error)) return false;
    if (!Commandable) return true;
    FName Kind;
    FString State;
    int64 Revision=0;
    if (!Store.TryReadEntity(Participant,Found,Kind,State,Revision,Error)) return false;
    // A surviving ownership row is not a deployable body if its canonical
    // entity no longer represents that Manifestation. Keep it unavailable
    // rather than blocking authored disposition of the complete Dispatch.
    Owned=Found && (Kind==TEXT("character_manifestation") || Kind==TEXT("npc"));
    return true;
}

bool CheckExtractionReceiptJoin(IOGWorldStore& Store, const FOGWorldEvent& Receipt, FString& Error)
{
    TSharedPtr<FJsonObject> Details;
    const auto Fail=[&]() { Error=TEXT("Gathering settlement lacks its exact depletion evidence."); return false; };
    if (!Parse(Receipt.PayloadJson,Details)) return Fail();
    if (!Details->HasField(TEXT("extraction_event_id")) && !Details->HasField(TEXT("settlement_event_id")))
        return true; // legacy or non-extraction settlement
    FOGEntityId ExtractionId, SettlementId;
    if (!GuidField(*Details,TEXT("extraction_event_id"),ExtractionId) ||
        !GuidField(*Details,TEXT("settlement_event_id"),SettlementId) || SettlementId!=Receipt.EventId ||
        !Receipt.RelatedEntities.Contains(ExtractionId)) return Fail();
    FOGWorldEvent Extraction; bool Found=false;
    if (!Store.TryReadWorldEvent(ExtractionId,Found,Extraction,Error)) return false;
    if (!Found || Extraction.EventId!=ExtractionId || Extraction.EventType!=TEXT("ecology.source_extracted") ||
        Extraction.PrimaryEntity!=Receipt.PrimaryEntity || Extraction.WorldTick!=Receipt.WorldTick ||
        Extraction.PayloadJson!=Receipt.PayloadJson) return Fail();
    for (const auto& Linked : Extraction.RelatedEntities)
        if (!Receipt.RelatedEntities.Contains(Linked)) return Fail();
    return true;
}

bool ReadAccessibleEcologyDispatchSite(IOGWorldStore& Store, const FOGEntityId& SiteId,
    int64 Tick, bool& bAccessible, FString& Error)
{
    bAccessible = false;
    bool bFound = false;
    FOGLocationRecord Site;
    if (!Store.TryReadLocation(SiteId, bFound, Site, Error)) return false;
    if (!bFound || Site.CreatedWorldTick > Tick) return true;
    if (Site.LatestGeometryWorldTick > Tick)
    { Error = TEXT("Current ecology Location geometry cannot prove earlier physical access."); return false; }
    bAccessible = Site.LocationId == SiteId && Site.bPhysicallyAccessible;
    return true;
}

bool SettleEcologyExtraction(IOGWorldStore& Store, const FOGDispatchRecord& Order, const FGatheringPlan& Plan,
    int64 Tick, const FOGEntityId& ReceiptId, bool bOffline, FOGDispatchResolutionResult& Result,
    FOGWorldEvent& OutExtraction, FString& Error)
{
    const auto& Participant = Order.ParticipantEntityIds[0];
    FOGEcologySourceState Source;
    bool bAccess = false, bOwned = false, bKnown = false;
    Source.Id = FOGEcologySourceState::SourceId(Plan.Ecology.OriginalId);
    if (!Source.Id.IsValid())
    { Error = TEXT("Authored extraction has no exact ecology source identity."); return false; }
    if (!HasHoldingAccess(Store, Order.OwnerEntityId, Plan.Territory, Plan.Origin, Tick, bAccess, Error) ||
        (bAccess && !IsActiveOwned(Store, Order.OwnerEntityId, Participant, Tick, bOwned, Error)))
        return false;

    FString Unmet;
    if (!bAccess) Unmet = TEXT("The holding lost control of the source location.");
    else if (!bOwned) Unmet = TEXT("The assigned character is no longer available.");
    if (Unmet.IsEmpty())
    {
        bool bAccessible = false;
        if (!ReadAccessibleEcologyDispatchSite(Store, Plan.Origin, Tick, bAccessible, Error)) return false;
        if (!bAccessible) Unmet = TEXT("The surveyed source could no longer be reached physically.");
    }
    if (Unmet.IsEmpty() && (!Source.Read(Store, Plan.Ecology.OriginalId, Error) ||
        !Source.RequirePopulationStateAt(Tick, Error) ||
        !Source.IsKnownTo(Store, Order.OwnerEntityId, Order.ResolveWorldTick, bKnown, Error)))
        return false;

    if (Unmet.IsEmpty())
    {
        const auto* Rule = FindEcologyRule(Plan.Ecology.HarvestRule);
        if (!bKnown || Source.Location != Plan.Origin || Source.HarvestRule != Plan.Ecology.HarvestRule)
            Unmet = TEXT("The surveyed source could no longer be reached.");
        else if (Source.bRemoved) Unmet = TEXT("The source was depleted before the party arrived.");
        else if (!Rule || !MatchesEcologySite(*Rule, Plan.Ecology.OriginalId, Plan.Origin, Plan.Resource, Plan.Amount) ||
            Rule->RewardItem != Plan.Ecology.RewardItem || Rule->RewardContainerType != Plan.Ecology.CompartmentType)
        {
            Error = TEXT("Gathering cannot settle without the installed original ecology rule and exact reward contract.");
            return false;
        }
        else if (!Rule->ReadQualification(Store, Order.OwnerEntityId, Participant, Order.ResolveWorldTick, Unmet, Error)) return false;
        if (Unmet.IsEmpty() && Rule && !Rule->ReadSourceQualification(Store,Plan.Ecology.OriginalId,Order.OwnerEntityId,Participant,
            Tick,false,Unmet,Error)) return false;
    }

    FOGEntityId Item, Compartment;
    if (Unmet.IsEmpty() && Plan.Ecology.RewardItem.IsValid())
    {
        bool bCompartmentBlocked = false;
        FString AcquisitionError;
        if (!FOGInventoryStorageService(Store).AcquireStowedItem(Order.OwnerEntityId, Participant, Plan.Ecology.RewardItem,
            Plan.Ecology.CompartmentType, static_cast<int32>(Plan.Amount), Tick, ReceiptId, Item, Compartment, AcquisitionError, &bCompartmentBlocked))
        {
            if (!bCompartmentBlocked)
            {
                Error = MoveTemp(AcquisitionError);
                return false;
            }
            Unmet = MoveTemp(AcquisitionError);
        }
    }
    else if (Unmet.IsEmpty())
    {
        int64 Wallet = 0;
        if (!ReadStock(Store, Order.OwnerEntityId, Plan.Resource, Wallet, Error, Tick)) return false;
        if (Wallet > MAX_int64 - Plan.Amount)
            Unmet = TEXT("The receiving resource balance is full.");
        else if (!Store.SetResourceBalance(Order.OwnerEntityId, Plan.Resource, Wallet + Plan.Amount, Error, Tick)) return false;
    }

    const bool bSuccess = Unmet.IsEmpty();
    auto Details = MakeShared<FJsonObject>();
    Details->SetStringField(TEXT("source_id"), Plan.Ecology.OriginalId);
    Details->SetStringField(TEXT("source_entity_id"), Source.Id.ToString());
    Details->SetStringField(TEXT("delivered_exact"), LexToString(bSuccess ? Plan.Amount : 0));
    Details->SetStringField(TEXT("summary"), bSuccess
        ? FText::AsNumber(Plan.Amount).ToString() + TEXT(" ") + Plan.ResourceName +
            (Item.IsValid() ? TEXT(" returned in the assigned character's compartment.") : TEXT(" delivered."))
        : Unmet);
    Details->SetBoolField(TEXT("offline"), bOffline);
    if (Plan.Resource.IsValid()) Details->SetStringField(TEXT("resource_id"), Plan.Resource.ToString());
    if (Item.IsValid())
    {
        Details->SetStringField(TEXT("item_id"), Item.ToString());
        Details->SetStringField(TEXT("container_id"), Compartment.ToString());
    }
    const FOGEntityId ExtractionId=bSuccess?FOGEntityId::NewId():FOGEntityId();
    if (bSuccess)
    {
        Details->SetStringField(TEXT("extraction_event_id"),ExtractionId.ToString());
        Details->SetStringField(TEXT("settlement_event_id"),ReceiptId.ToString());
    }
    Result.bMandatoryObjectivesEvaluated = true;
    Result.bHardConstraintsEvaluated = true;
    Result.bSurvivalAbortPolicyEvaluated = true;
    Result.bSucceeded = bSuccess;
    Result.OutcomeState = bSuccess ? TEXT("resources_delivered") : TEXT("returned_without_stock");
    Result.ResultJson = Serialize(Details);
    if (!bSuccess) return true;

    FOGWorldEvent Event;
    Event.EventId = ExtractionId;
    Event.EventType = TEXT("ecology.source_extracted");
    Event.PrimaryEntity = Order.OwnerEntityId;
    Event.RelatedEntities = {Source.Id, Source.Location, Order.DispatchId, Participant};
    if (Item.IsValid())
    {
        Event.RelatedEntities.Add(Item);
        Event.RelatedEntities.Add(Compartment);
    }
    Event.WorldTick = Tick;
    Event.PayloadJson = Result.ResultJson;
    Event.bChronicleEligible = true;
    if (!Source.Write(Store, true, Tick, Error) || !Store.AppendWorldEvent(Event, Error) ||
        !FOGWorldExplorationService(Store).ObserveEcologyReceipt(Event.EventId,Tick,Error)) return false;
    OutExtraction=MoveTemp(Event);
    return true;
}

bool MatchesDispatchTimer(const FOGDispatchRecord& Order, const FOGWorldDirectorScheduleRecord& Timer)
{
    if (!Timer.ScheduleId.IsValid() || Timer.ContentId != DueContent(Order.DispatchId) || Timer.TemplateId.IsValid() ||
        !Timer.bHasEligibleSinceWorldTick || Timer.EligibleSinceWorldTick != Order.StartWorldTick ||
        !Timer.bHasScheduledStartWorldTick || Timer.ScheduledStartWorldTick != Order.ResolveWorldTick ||
        !Timer.bHasLatestStartWorldTick || Timer.LatestStartWorldTick != Order.ResolveWorldTick ||
        Timer.ResolutionSeed != Order.ResolutionSeed ||
        (Timer.Status == TEXT("completed") && Order.Status == EOGDispatchStatus::Active)) return false;
    TSharedPtr<FJsonObject> Provenance;
    FOGEntityId Id, Owner;
    FString Resolver;
    if (!Parse(Timer.DecisionProvenanceJson, Provenance) ||
        !GuidField(*Provenance, TEXT("dispatch_id"), Id) || Id != Order.DispatchId) return false;
    return (!Provenance->HasField(TEXT("resolver_key")) ||
            (Provenance->TryGetStringField(TEXT("resolver_key"), Resolver) && FName(*Resolver) == ResolverKey)) &&
        (!Provenance->HasField(TEXT("owner_id")) ||
            (GuidField(*Provenance, TEXT("owner_id"), Owner) && Owner == Order.OwnerEntityId));
}

bool FindIssuedDeadline(IOGWorldStore& Store, const FOGDispatchRecord& Order,
    FOGWorldDirectorScheduleRecord& Out, FString& Error, FOGWorldEvent* Issuance = nullptr)
{
    Out = FOGWorldDirectorScheduleRecord();
    if (Issuance) *Issuance = FOGWorldEvent();
    FGatheringPlan Plan;
    if (!DecodePlan(Order, Plan)) return true;
    const FName Started = Order.Type == EOGDispatchType::Gathering ? StartedEvent : AuthoredStartedEvent;
    FOGWorldEventCursor Cursor;
    bool bHasStart = false;
    FOGEntityId IssuedSchedule;
    do
    {
        TArray<FOGWorldEvent> Events;
        FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(Order.DispatchId, Started, true, 64, Cursor, Events, Next, Error)) return false;
        for (const auto& Event : Events)
        {
            if (!Event.EventId.IsValid() || Event.EventType != Started || Event.PrimaryEntity != Order.OwnerEntityId ||
                Event.WorldTick != Order.StartWorldTick || !Event.RelatedEntities.Contains(Order.DispatchId) ||
                !Event.RelatedEntities.Contains(Plan.Origin)) continue;
            TSharedPtr<FJsonObject> Receipt;
            FOGEntityId Id;
            const TArray<TSharedPtr<FJsonValue>>* Party = nullptr;
            FString Token;
            if (!Parse(Event.PayloadJson, Receipt) || !GuidField(*Receipt, TEXT("dispatch_id"), Id) ||
                Id != Order.DispatchId || !Receipt->TryGetStringField(TEXT("confirmation_token"), Token) || Token.IsEmpty() ||
                !Receipt->TryGetArrayField(TEXT("participant_ids"), Party) || !Party ||
                Party->Num() != Order.ParticipantEntityIds.Num()) continue;
            bool bPartyMatches = true;
            for (int32 Index = 0; Index < Party->Num(); ++Index)
            {
                FString Member;
                const auto& Value = (*Party)[Index];
                const FOGEntityId& Participant = Order.ParticipantEntityIds[Index];
                if (!Value || !Value->TryGetString(Member) || Member != Participant.ToString() ||
                    !Event.RelatedEntities.Contains(Participant)) { bPartyMatches = false; break; }
            }
            if (!bPartyMatches) continue;
            if (bHasStart || (Receipt->HasField(TEXT("deadline_schedule_id")) &&
                !GuidField(*Receipt, TEXT("deadline_schedule_id"), IssuedSchedule)))
            {
                Error = TEXT("Authored Dispatch has ambiguous or malformed issuance evidence.");
                return false;
            }
            bHasStart = true;
            if (Issuance) *Issuance = Event;
        }
        if (Cursor.EventId.IsValid() && Next.EventId.IsValid() &&
            (Next.WorldTick > Cursor.WorldTick ||
             (Next.WorldTick == Cursor.WorldTick && Next.EventId.ToString() >= Cursor.EventId.ToString())))
        {
            Error = TEXT("Authored Dispatch issuance history did not advance.");
            return false;
        }
        Cursor = Next;
    } while (Cursor.EventId.IsValid());
    if (!bHasStart) return true;

    if (IssuedSchedule.IsValid())
    {
        bool bFound = false;
        if (!Store.TryReadWorldDirectorSchedule(IssuedSchedule, bFound, Out, Error)) return false;
        if (bFound && MatchesDispatchTimer(Order, Out)) return true;
    }
    else
    {
        // Genuine older start receipts did not carry the Schedule ID. Only
        // their unique compatible immutable deadline can be resumed.
        TArray<FOGWorldDirectorScheduleRecord> Rows;
        if (!Store.ListWorldDirectorSchedulesByContent(DueContent(Order.DispatchId), Rows, Error)) return false;
        for (const auto& Timer : Rows)
        {
            if (!MatchesDispatchTimer(Order, Timer)) continue;
            if (Out.ScheduleId.IsValid())
            {
                Error = TEXT("Legacy authored Dispatch has more than one compatible deadline.");
                return false;
            }
            Out = Timer;
        }
        if (Out.ScheduleId.IsValid()) return true;
    }
    Error = TEXT("Authored Dispatch issuance has no exact saved Director deadline.");
    return false;
}

bool RegisterOrder(IOGWorldStore& Store, FOGCanonicalClockRuntime& Clock, const FOGDispatchRecord& Order,
    FString& Error, bool bRequireIssued = true)
{
    FOGWorldDirectorScheduleRecord Issued;
    if (!FindIssuedDeadline(Store, Order, Issued, Error)) return false;
    if (!Issued.ScheduleId.IsValid())
    {
        if (!bRequireIssued) return true;
        Error = TEXT("The selected authored Dispatch was not canonically issued.");
        return false;
    }
    return Clock.RegisterDueAction(Issued.ScheduleId, ResolverKey, Order.OwnerEntityId, 0, 0, false, false, Error);
}
}

bool OGDispatchAuthored::ReadIssuance(IOGWorldStore& Store,const FOGDispatchRecord& Order,
    FOGWorldDirectorScheduleRecord& Schedule,FString& Error)
{
    if (!FindIssuedDeadline(Store,Order,Schedule,Error)) return false;
    if (Schedule.ScheduleId.IsValid()) return true;
    Error=TEXT("This order does not have a matching launch and deadline.");
    return false;
}

bool OGDispatchAuthored::ReadAuthority(IOGWorldStore& Store,const FOGDispatchRecord& Order,
    const FOGEntityId& Territory,const FOGEntityId& Origin,int64 Tick,bool& Access,
    TArray<FOGEntityId>& Unavailable,FString& Error)
{
    Unavailable.Reset();
    if (!HasHoldingAccess(Store,Order.OwnerEntityId,Territory,Origin,Tick,Access,Error)) return false;
    for (const auto& Participant:Order.ParticipantEntityIds)
    {
        bool Owned=false;
        if (!IsActiveOwned(Store,Order.OwnerEntityId,Participant,Tick,Owned,Error)) return false;
        if (!Owned) Unavailable.Add(Participant);
    }
    return true;
}

bool FOGGatheringDispatch::VerifyIssuedDeadline(IOGWorldStore& Store, const FOGDispatchRecord& Order,
    const FOGWorldDirectorScheduleRecord& Schedule, FString& Error, FOGWorldEvent* Issuance)
{
    FOGWorldDirectorScheduleRecord Issued;
    if (!FindIssuedDeadline(Store, Order, Issued, Error, Issuance)) return false;
    if (!Issued.ScheduleId.IsValid() || Issued.ScheduleId != Schedule.ScheduleId)
    {
        Error = TEXT("The deadline is not the one issued for this authored Dispatch.");
        return false;
    }
    return true;
}

bool UOGGatheringDispatchDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("gathering_dispatch") || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        DisplayName.IsEmpty() || !LocationId.IsValid() || DurationTicks<=0 || ParticipantRecoveryWorldTicks<0)
    { Error=TEXT("Dispatch requires an original source, issuing holding and duration."); return false; }
    if (DispatchType!=EOGDispatchType::Gathering)
    {
        if (!EcologySourceId.IsEmpty())
        {
            Error = TEXT("Only a Gathering order can collect a surveyed ecology source.");
            return false;
        }
        return OGDispatchAuthored::Validate(*this,Error);
    }
    if (!MissionStages.IsEmpty() || !HardConstraintsJson.IsEmpty() || !AbortWhenJson.IsEmpty())
    { Error = TEXT("Staged mission policies require an authored strategic Dispatch type; Gathering retains its exact extraction policy."); return false; }
    if ((ResourceId.IsValid() || (!EcologySourceId.IsEmpty() && ResourceId.IsEmpty())) &&
        !ResourceName.IsEmpty() && Amount>0 && MinimumPartySize==1 && MaximumPartySize==1) return true;
    Error=TEXT("Gathering dispatch requires original stock, quantity and one participant.");
    return false;
}

const UOGGatheringDispatchDefinition* FOGGatheringDispatch::FindDefinition(const FOGContentId& Id)
{
    auto* Library=UOGDefinitionLibrary::Get();
    return Library?Cast<UOGGatheringDispatchDefinition>(Library->Resolve(TEXT("gathering_dispatch"),Id)):nullptr;
}

bool FOGGatheringDispatch::ReadAssignedParticipants(IOGWorldStore& Store,TSet<FOGEntityId>& Out,FString& Error)
{
    return ReadAssignedExceptProject(Store,FOGEntityId(),Out,Error);
}

bool FOGGatheringDispatch::ReadAssignedExceptProject(IOGWorldStore& Store,const FOGEntityId& CurrentProject,
    TSet<FOGEntityId>& Out,FString& Error)
{
    Out.Reset();
    TSet<FOGEntityId> Assigned;
    FOGEntityId After;
    do
    {
        TArray<FOGEntityId> Ids; FOGEntityId Next;
        // Bound transient residency, not the number of assignments in a World.
        if (!Store.ListDispatchReservationIdsPage(After,64,Ids,Next,Error)) return false;
        for (const auto& Id:Ids)
        {
            bool Found=false;
            FOGDispatchRecord Order;
            if (!Store.TryReadDispatch(Id,Found,Order,Error)) return false;
            if (!Found || Order.DispatchId!=Id)
            { Error=TEXT("A reserved Dispatch does not match its stored order."); return false; }
            bool Reserves=false;
            if (!FOGDispatchService::ReadOrderReservation(Store,Order,Reserves,Error)) return false;
            if (!Reserves) continue;
            if (ClaimsAuthoredDispatchPolicy(Order))
            {
                FOGWorldDirectorScheduleRecord Issued;
                if (!FindIssuedDeadline(Store, Order, Issued, Error)) return false;
                if (!Issued.ScheduleId.IsValid()) continue; // An orphan did not reserve the party.
            }
            for (const auto& Participant:Order.ParticipantEntityIds) Assigned.Add(Participant);
        }
        if (Next.IsValid() && (Ids.IsEmpty() || Next!=Ids.Last() ||
            (After.IsValid() && Next.ToString()<=After.ToString())))
        { Error=TEXT("Dispatch reservation paging did not advance."); return false; }
        After=Next;
    } while (After.IsValid());
    TArray<FOGEntityId> Armies;
    if (!Store.ListEntityIdsByKind(TEXT("army"),Armies,Error)) return false;
    for (const auto& ArmyId : Armies)
    {
        bool Found=false; FOGArmyRecord Army;
        if (!Store.TryReadArmy(ArmyId,Found,Army,Error)) return false;
        if (!Found || Army.Headcount<=0 || Army.State==TEXT("destroyed") || Army.State==TEXT("captured") ||
            Army.State==TEXT("missing") || Army.State==TEXT("reinforced")) continue;
        for (const auto& Commander : Army.CommanderEntityIds) Assigned.Add(Commander);
    }
    TArray<FOGEntityId> Autonomous;
    if (!Store.ListEntityIdsByKind(TEXT("individual_autonomy"),Autonomous,Error)) return false;
    TArray<FOGEntityId> Explorations;
    if (!Store.ListEntityIdsByKind(TEXT("exploration_operation"),Explorations,Error)) return false;
    Autonomous.Append(Explorations);
    for (const auto& RuntimeId:Autonomous)
    {
        bool Found=false; FName Kind; FString Json; int64 Revision=0; TSharedPtr<FJsonObject> State;
        if (!Store.TryReadEntity(RuntimeId,Found,Kind,Json,Revision,Error)) return false;
        if (!Found || !Parse(Json,State)) continue;
        bool Reserves=false; FOGEntityId Actor;
        if (State->TryGetBoolField(TEXT("reserves_actor"),Reserves) && Reserves && GuidField(*State,TEXT("actor_id"),Actor)) Assigned.Add(Actor);
    }
    TArray<FOGEntityId> Projects;
    if (!Store.ListEntityIdsByKind(TEXT("project"),Projects,Error)) return false;
    for (const auto& ProjectId:Projects)
    {
        if (ProjectId==CurrentProject) continue;
        bool Found=false; FOGProjectRecord Project; TSharedPtr<FJsonObject> Payload;
        if (!Store.TryReadProject(ProjectId,Found,Project,Error)) return false;
        if (!Found || Project.Status!=EOGProjectStatus::Active || !Parse(Project.PayloadJson,Payload) ||
            !Payload->HasTypedField<EJson::Object>(TEXT("object_action_execution"))) continue;
        TArray<FOGProjectAssignmentRecord> Assignments;
        if (!Store.ListProjectAssignments(Project.ProjectId,Assignments,Error)) return false;
        for (const auto& Assignment:Assignments)
            if (FOGProjectService::IsActiveAssignment(Assignment)) Assigned.Add(Assignment.AssigneeEntityId);
    }
    Out=MoveTemp(Assigned);
    return true;
}

bool FOGGatheringDispatch::IsAssigned(IOGWorldStore& Store,const FOGEntityId&,const FOGEntityId& Participant,
    bool& Assigned,FString& Error)
{
    Assigned=false;
    if (!Participant.IsValid()) return true;
    TSet<FOGEntityId> Reservations;
    if (!ReadAssignedParticipants(Store,Reservations,Error)) return false;
    Assigned=Reservations.Contains(Participant);
    return true;
}

bool FOGGatheringDispatch::Preview(const UOGGatheringDispatchDefinition& Definition,const FOGEntityId& Ruler,
    const FOGEntityId& Territory,const FOGEntityId& Participant,int64 Tick,FOGGatheringDispatchQuote& Out,FString& Error) const
{
    return PreviewParty(Definition,Ruler,Territory,TArray<FOGEntityId>{Participant},Tick,Out,Error);
}

bool FOGGatheringDispatch::PreviewParty(const UOGGatheringDispatchDefinition& Definition,const FOGEntityId& Ruler,
    const FOGEntityId& Territory,const TArray<FOGEntityId>& Participants,int64 Tick,
    FOGGatheringDispatchQuote& Out,FString& Error) const
{
    Out=FOGGatheringDispatchQuote(); Error.Reset();
    if (!Ruler.IsValid() || !Territory.IsValid() || !IsDistinctDispatchParty(Participants) || Tick<0 ||
        !Definition.ValidateDefinition(Error) || Definition.DurationTicks>=MAX_int64-Tick ||
        Definition.ParticipantRecoveryWorldTicks>=MAX_int64-Tick-Definition.DurationTicks)
    { if (Error.IsEmpty()) Error=TEXT("Choose a holding and distinct party members."); return false; }
    Out.DefinitionId=Definition.DefinitionId; Out.ResourceId=Definition.ResourceId; Out.RulerId=Ruler;
    Out.ParticipantIds=Participants;
    if (Participants.Num()==1) Out.ParticipantId=Participants[0];
    Out.TerritoryId=Territory; Out.LocationId=Definition.LocationId;
    Out.MinimumPartySize=Definition.MinimumPartySize;
    Out.MaximumPartySize=Definition.MaximumPartySize;
    Out.Name=Definition.DisplayName.ToString(); Out.ResourceName=Definition.ResourceName.ToString();
    Out.Type=Definition.DispatchType;
    Out.TargetLocationId=Definition.LocationId;
    const bool bGathering=Out.Type==EOGDispatchType::Gathering;
    Out.Amount=(bGathering || Definition.bTransferHoldingStock)?Definition.Amount:0;
    Out.Duration=Definition.DurationTicks;
    if (!bGathering && !OGDispatchAuthored::Prepare(Store,Definition,Out,Tick,Error)) return false;
    if (bGathering && Definition.ParticipantRecoveryWorldTicks > 0)
    {
        auto Recovery = MakeShared<FJsonObject>();
        Recovery->SetStringField(TEXT("origin"), Definition.LocationId.ToString());
        Recovery->SetStringField(TEXT("recovery_world_ticks_exact"), LexToString(Definition.ParticipantRecoveryWorldTicks));
        Recovery->SetArrayField(TEXT("mission_stages"), {});
        Out.AuthoredPlanJson = Serialize(Recovery);
    }
    if (!Out.bVisible) return true;
    const UOGEcologyHarvestDefinition* EcologyRule = nullptr;
    const bool bPhysicalSource = bGathering && !Definition.EcologySourceId.IsEmpty();
    if (bPhysicalSource)
    {
        FOGEcologySourceState Source;
        bool bKnown = false;
        if (!Source.Read(Store, Definition.EcologySourceId, Error) ||
            !Source.IsKnownTo(Store, Ruler, Tick, bKnown, Error)) return false;
        Out.bVisible = bKnown && Source.Location == Definition.LocationId;
        if (!Out.bVisible) return true;
        bool bAccessible = false;
        if (!ReadAccessibleEcologyDispatchSite(Store, Definition.LocationId, Tick, bAccessible, Error)) return false;
        if (!bAccessible)
        {
            Out.Reason = TEXT("The surveyed source cannot currently be reached physically.");
            return true;
        }
        EcologyRule = FindEcologyRule(Source.HarvestRule);
        if (!EcologyRule || !MatchesEcologySite(*EcologyRule, Definition.EcologySourceId, Definition.LocationId,
            Definition.ResourceId, Definition.Amount))
        {
            Out.Reason = TEXT("The surveyed source needs its original matching collection rule.");
            return true;
        }
        Out.Ecology.OriginalId = Definition.EcologySourceId;
        Out.Ecology.HarvestRule = Source.HarvestRule;
        Out.Ecology.RewardItem = EcologyRule->RewardItem;
        Out.Ecology.CompartmentType = EcologyRule->RewardContainerType;
        Out.Available = Source.bRemoved ? 0 : EcologyRule->RewardAmount;
    }
    if (Participants.Num()<Out.MinimumPartySize || Participants.Num()>Out.MaximumPartySize)
    {
        Out.Reason=Out.MinimumPartySize==Out.MaximumPartySize
            ? FString::Printf(TEXT("Select exactly %d participants."),Out.MinimumPartySize)
            : FString::Printf(TEXT("Select %d to %d participants."),Out.MinimumPartySize,Out.MaximumPartySize);
        return true;
    }
    if (!Out.Reason.IsEmpty()) return true;

    if (bGathering && !bPhysicalSource && Out.LocationId == Ruler)
    {
        Out.Reason = TEXT("Collection requires distinct site stock and receiving Ruler wallets.");
        return true;
    }

    bool Access=false;
    TSet<FOGEntityId> Assigned;
    if (!HasHoldingAccess(Store,Ruler,Territory,Definition.LocationId,Tick,Access,Error) ||
        !ReadAssignedParticipants(Store,Assigned,Error) ||
        (!bPhysicalSource && Out.Amount>0 && !ReadStock(Store,Definition.LocationId,Definition.ResourceId,Out.Available,Error, Tick))) return false;
    if (!Access) Out.Reason=TEXT("This holding no longer controls the issuing location.");
    for (const auto& Participant:Participants)
    {
        if (!Out.Reason.IsEmpty()) break;
        bool Owned=false;
        if (!IsActiveOwned(Store,Ruler,Participant,Tick,Owned,Error)) return false;
        if (!Owned) Out.Reason=TEXT("A party member is no longer available to follow this order.");
        else if (Assigned.Contains(Participant)) Out.Reason=TEXT("A selected participant already has an active dispatch.");
        else
        {
            bool ProjectCommitted=false;
            if (!FOGProjectService::IsAssigneeCommitted(Store,Participant,Tick,
                Tick+Definition.DurationTicks+Definition.ParticipantRecoveryWorldTicks,
                FOGEntityId(),ProjectCommitted,Error)) return false;
            if (ProjectCommitted) { Out.Reason=TEXT("A selected participant has an overlapping specialist assignment."); break; }
            bool bFound=false;
            FOGManifestationManagementMetadataRecord Metadata;
            if (!Store.TryReadManifestationManagementMetadata(Participant,bFound,Metadata,Error)) return false;
            if (bFound && Metadata.bLocked) Out.Reason=TEXT("A selected participant is locked.");
        }
    }
    if (Out.Reason.IsEmpty() && Out.Available<Out.Amount)
        Out.Reason = bPhysicalSource ? TEXT("The surveyed source is depleted.") : TEXT("The issuing location does not have enough stock.");
    if (Out.Reason.IsEmpty() && EcologyRule)
    {
        if (!EcologyRule->ReadQualification(Store, Ruler, Participants[0], Tick, Out.Reason, Error)) return false;
        if (Out.Reason.IsEmpty() && !EcologyRule->ReadSourceQualification(Store,Out.Ecology.OriginalId,Ruler,Participants[0],Tick,false,Out.Reason,Error)) return false;
        if (Out.Reason.IsEmpty() && Out.Ecology.CompartmentType.IsValid())
        {
            TArray<FOGInventoryContainerRecord> Compartments;
            if (!Store.ListInventoryContainersByOwner(Participants[0], Compartments, Error)) return false;
            if (!Compartments.ContainsByPredicate([&](const auto& Compartment)
                { return Compartment.ContainerTypeId == Out.Ecology.CompartmentType; }))
                Out.Reason = TEXT("The assigned character needs the required compartment.");
        }
    }
    if (!Out.Reason.IsEmpty()) return true;
    if (!bGathering)
    {
        bool Qualified=false;
        if (!OGDispatchAuthored::CheckQualification(Store,Definition,Out,Tick,Qualified,Error)) return false;
        if (!Qualified)
        {
            Out.Reason=FString::Printf(TEXT("This order requires %d participants with the authored capability."),
                Definition.MinimumQualifiedParticipants);
            return true;
        }
    }
    FString Key=Out.DefinitionId.ToString()+TEXT("|")+Out.RulerId.ToString()+TEXT("|")+Out.TerritoryId.ToString()+
        TEXT("|")+Out.LocationId.ToString()+TEXT("|")+Out.ParticipantId.ToString()+TEXT("|")+Out.ResourceId.ToString()+
        TEXT("|")+LexToString(Out.Amount)+TEXT("|")+LexToString(Out.Duration)+TEXT("|")+LexToString(Out.Available);
    if (bGathering && !Out.AuthoredPlanJson.IsEmpty()) Key += TEXT("|") + Out.AuthoredPlanJson;
    if (bPhysicalSource)
    {
        auto Contract = MakeShared<FJsonObject>();
        Contract->SetStringField(TEXT("gathering_key"), Key);
        WriteEcology(*Contract, Out.Ecology);
        Key = Serialize(Contract);
    }
    if (!bGathering)
    {
        auto Contract=MakeShared<FJsonObject>();
        Contract->SetStringField(TEXT("gathering_key"),Key);
        Contract->SetStringField(TEXT("name"),Out.Name);
        Contract->SetNumberField(TEXT("risk"),Out.Risk);
        Contract->SetNumberField(TEXT("tolerance"),Out.RiskTolerance);
        Contract->SetStringField(TEXT("plan"),Out.AuthoredPlanJson);
        Contract->SetArrayField(TEXT("participants"),DispatchPartyJson(Participants));
        TArray<TSharedPtr<FJsonValue>> Objectives;
        for (const auto& Objective:Out.Objectives)
        {
            auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("id"),Objective.ObjectiveId.Value);
            Row->SetNumberField(TEXT("priority"),Objective.Priority);
            Row->SetBoolField(TEXT("mandatory"),Objective.bMandatory);
            Row->SetStringField(TEXT("rule"),Objective.StateJson);
            Objectives.Add(MakeShared<FJsonValueObject>(Row));
        }
        Contract->SetArrayField(TEXT("objectives"),Objectives);
        Key=Serialize(Contract);
    }
    FTCHARToUTF8 Text(*Key);
    FMD5 Hash;
    Hash.Update(reinterpret_cast<const uint8*>(Text.Get()),Text.Length());
    uint8 Digest[16];
    Hash.Final(Digest);
    Out.Token=bGathering && !bPhysicalSource?FMD5::HashAnsiString(*Key):BytesToHex(Digest,16);
    Out.bCanStart=true;
    return true;
}

bool FOGGatheringDispatch::CanCommandMember(IOGWorldStore& Store,const FOGEntityId& Ruler,
    const FOGEntityId& Participant,int64 Tick,bool& Allowed,FString& Error)
{
    return IsActiveOwned(Store,Ruler,Participant,Tick,Allowed,Error);
}

bool FOGGatheringDispatch::ReadCommandRoster(IOGWorldStore& Store,const FOGEntityId& Ruler,
    int64 Tick,TArray<FOGDispatchMember>& Out,FString& Error)
{
    Out.Reset();
    TSet<FOGEntityId> Roster,Assigned;
    TArray<FOGEntityId> ContractRulers;
    if (!FOGSovereigntyService(Store).ListContractRulers(Ruler,Tick,NAME_None,ContractRulers,Error) ||
        !ReadAssignedParticipants(Store,Assigned,Error)) return false;
    for (const auto& ContractRuler:ContractRulers)
    {
        TArray<FOGCharacterManifestationRecord> Copies;
        if (!Store.ListCharacterManifestationsByOwner(ContractRuler,Copies,Error)) return false;
        for (const auto& Copy:Copies)
            if (Copy.OwningRulerId==ContractRuler && Copy.AcquisitionWorldTick>=0 &&
                Copy.AcquisitionWorldTick<=Tick && Copy.IsLiveLifecycle()) Roster.Add(Copy.ManifestationId);
    }
    TArray<FOGWorldIndividualView> Individuals;
    if (!FOGCharacterWorldStateService(Store).ListContractIndividuals(Ruler,Tick,Individuals,Error)) return false;
    for (const auto& Individual:Individuals)
        if (Individual.bAvailable) Roster.Add(Individual.EntityId);
    TArray<FOGDispatchMember> Members;
    for (const auto& Person:Roster)
    {
        bool Commandable=false,Found=false;
        if (!CanCommandMember(Store,Ruler,Person,Tick,Commandable,Error)) return false;
        if (!Commandable) continue;
        FOGManifestationManagementMetadataRecord Metadata;
        if (!Store.TryReadManifestationManagementMetadata(Person,Found,Metadata,Error)) return false;
        auto& Entry=Members.AddDefaulted_GetRef();
        Entry.EntityId=Person;
        Entry.bAssigned=Assigned.Contains(Person);
        Entry.bLocked=Found && Metadata.bLocked;
    }
    Members.Sort([](const auto& A,const auto& B){return A.EntityId.ToString()<B.EntityId.ToString();});
    Out=MoveTemp(Members);
    return true;
}

bool FOGGatheringDispatch::SelectParty(const UOGGatheringDispatchDefinition& Definition,
    const FOGEntityId& Ruler, const FOGEntityId& Territory, int64 Tick,
    FOGGatheringDispatchQuote& Out, FString& Error, const FOGEntityId& ExcludedParticipant) const
{
    Out = {}; Error.Reset();
    if (!Ruler.IsValid() || !Territory.IsValid() || Tick < 0 || !Definition.ValidateDefinition(Error) ||
        Definition.DurationTicks >= MAX_int64 - Tick ||
        Definition.ParticipantRecoveryWorldTicks >= MAX_int64 - Tick - Definition.DurationTicks) return false;
    TArray<FOGDispatchMember> Roster;
    if (!ReadCommandRoster(Store,Ruler,Tick,Roster,Error)) return false;
    TArray<FOGEntityId> Available;
    for (const auto& Member:Roster)
    {
        const auto& Participant=Member.EntityId;
        if (Member.bAssigned || Member.bLocked || Participant==ExcludedParticipant) continue;
        bool Committed=false;
        if (!FOGProjectService::IsAssigneeCommitted(Store, Participant, Tick,
            Tick + Definition.DurationTicks + Definition.ParticipantRecoveryWorldTicks, {}, Committed, Error)) return false;
        if (!Committed) Available.Add(Participant);
    }
    if (Definition.DispatchType == EOGDispatchType::Gathering)
    {
        for (const auto& Participant : Available)
        {
            if (!PreviewParty(Definition, Ruler, Territory, {Participant}, Tick, Out, Error)) return false;
            if (Out.bCanStart) return true;
        }
        if (Out.Reason.IsEmpty()) Out.Reason = TEXT("No available participant meets this collection's actual requirements.");
        return true;
    }
    TArray<int32> Required;
    Required.Add(Definition.MinimumPartySize);
    const bool NeedsSkill = !Definition.RequiredParticipantSkillId.IsEmpty();
    if (NeedsSkill) Required.Add(Definition.MinimumQualifiedParticipants);
    TArray<const FOGAuthoredDispatchObjective*> Objectives;
    for (const auto& Objective : Definition.Objectives)
        if (Objective.bMandatory && !Objective.ParticipantRequirementJson.IsEmpty())
        { Objectives.Add(&Objective); Required.Add(Objective.MinimumQualifiedParticipants); }
    TArray<TArray<int32>> Coverage;
    FOGStrategicRuleContext Context;
    if (!OGDispatchAuthored::BuildContext(Store,Ruler,Territory,Definition.LocationId,
        Definition.TargetLocationId,{},Tick,Context,Error)) return false;
    for (const auto& Participant : Available)
    {
        TArray<int32> Axes; Axes.Add(1);
        if (NeedsSkill)
        {
            TArray<FOGEntitySkillRecord> Skills; bool Skilled = false;
            if (!Store.ListEntitySkills(Participant, Skills, Error)) return false;
            const auto* Skill = Skills.FindByPredicate([&](const auto& Row)
                { return Row.OwnerEntityId == Participant && Row.SkillId == Definition.RequiredParticipantSkillId; });
            if (Skill && !FOGCharacterProgressionService(Store).ReadSkillStateAt(*Skill,
                Definition.RequiredParticipantSkillState, Tick, Skilled, Error)) return false;
            Axes.Add(Skilled ? 1 : 0);
        }
        Context.ActorId = Participant;
        for (const auto* Objective : Objectives)
        {
            bool Qualified = false;
            if (!FOGStrategicRuleExecution::Evaluate(Store, Objective->ParticipantRequirementJson, Context, Qualified, Error)) return false;
            Axes.Add(Qualified ? 1 : 0);
        }
        Coverage.Add(MoveTemp(Axes));
    }
    TArray<TArray<int32>> Remaining;
    Remaining.SetNum(Available.Num() + 1);
    Remaining.Last().Init(0, Required.Num());
    for (int32 Index = Available.Num() - 1; Index >= 0; --Index)
    {
        Remaining[Index] = Remaining[Index + 1];
        for (int32 Axis = 0; Axis < Required.Num(); ++Axis) Remaining[Index][Axis] += Coverage[Index][Axis];
    }
    TArray<int32> Counts; Counts.Init(0, Required.Num());
    TArray<FOGEntityId> Selected;
    // Exact feasibility with suffix pruning avoids a heuristic power score.
    // All bounds come from the installed mission and the real available roster.
    TFunction<bool(int32, int32)> Search = [&](int32 Index, int32 Slots)
    {
        if (Available.Num() - Index < Slots) return false;
        for (int32 Axis = 0; Axis < Required.Num(); ++Axis)
            if (Counts[Axis] + FMath::Min(Slots, Remaining[Index][Axis]) < Required[Axis]) return false;
        if (Slots == 0) return true;
        if (Index >= Available.Num()) return false;
        Selected.Add(Available[Index]);
        for (int32 Axis = 0; Axis < Required.Num(); ++Axis) Counts[Axis] += Coverage[Index][Axis];
        if (Search(Index + 1, Slots - 1)) return true;
        Selected.Pop();
        for (int32 Axis = 0; Axis < Required.Num(); ++Axis) Counts[Axis] -= Coverage[Index][Axis];
        return Search(Index + 1, Slots);
    };
    for (int32 Size = Definition.MinimumPartySize; Size <= FMath::Min(Definition.MaximumPartySize, Available.Num()); ++Size)
        if (Search(0, Size)) return PreviewParty(Definition, Ruler, Territory, Selected, Tick, Out, Error);
    Out.Reason = TEXT("The available roster cannot satisfy the mandatory mission capabilities within its authored party size.");
    return true;
}

bool FOGGatheringDispatch::Start(const FOGGatheringDispatchQuote& Quote,const FOGEntityId& Request,
    FOGCanonicalClockRuntime& Clock,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || !Request.IsValid() || Quote.Token.IsEmpty())
    { Error=TEXT("Review a gathering dispatch before starting it."); return false; }
    const int64 Tick=Clock.GetGameplayObservationTick();
    const bool bNestedExecution = Store.IsWriteTransactionActive();
    if (!Clock.IsBoundToStore(Store) || Tick < 0 || !Store.IsOpen() ||
        (bNestedExecution && !Clock.IsResolvingGameplayAction()))
    { Error = TEXT("Dispatch issuance requires its exact live World clock or its owning canonical gameplay transaction."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    auto Rollback=[&](){FString Ignored; Store.RollbackTransaction(Ignored); return false;};

    bool Found=false; FOGWorldEvent Previous;
    if (!Store.TryReadWorldEvent(Request,Found,Previous,Error)) return Rollback();
    if (Found)
    {
        TSharedPtr<FJsonObject> Saved; FString Token; FOGEntityId Id;
        FOGDispatchRecord Order;
        const FName Expected=Quote.Type==EOGDispatchType::Gathering?StartedEvent:AuthoredStartedEvent;
        if (Previous.EventType!=Expected || Previous.PrimaryEntity!=Quote.RulerId || Previous.WorldTick>Tick ||
            !Parse(Previous.PayloadJson,Saved) || !Saved->TryGetStringField(TEXT("confirmation_token"),Token) ||
            Token!=Quote.Token || !GuidField(*Saved,TEXT("dispatch_id"),Id) ||
            !Store.TryReadDispatch(Id,Found,Order,Error) || !Found || Order.OwnerEntityId!=Quote.RulerId ||
            Order.ParticipantEntityIds!=Quote.ParticipantIds)
        { if (Error.IsEmpty()) Error=TEXT("Request belongs to a different dispatch."); return Rollback(); }
        if (bNestedExecution)
        {
            // A standing order can retry inside a Director resolution. Keep
            // this savepoint open until the clock accepts that exact deadline;
            // a standalone recovery would try to take the root transaction.
            FOGWorldDirectorScheduleRecord Issued;
            if (!FindIssuedDeadline(Store, Order, Issued, Error) || !Issued.ScheduleId.IsValid() ||
                !Clock.CommitNestedTransactionWithDueActions({Issued.ScheduleId},ResolverKey,Order.OwnerEntityId,Error))
            {
                if (Error.IsEmpty()) Error=TEXT("This order has no recoverable deadline.");
                return Rollback();
            }
            return true;
        }
        if (!Store.CommitTransaction(Error)) return Rollback();
        return RegisterOrder(Store,Clock,Order,Error);
    }
    const auto* Definition=FindDefinition(Quote.DefinitionId);
    FOGGatheringDispatchQuote Fresh;
    if (!Definition || !PreviewParty(*Definition,Quote.RulerId,Quote.TerritoryId,Quote.ParticipantIds,Tick,Fresh,Error) ||
        !Fresh.bCanStart || Fresh.Token!=Quote.Token)
    { if (Error.IsEmpty()) Error=Fresh.Reason.IsEmpty()?TEXT("The gathering order changed. Review it again."):Fresh.Reason; return Rollback(); }

    auto Plan=MakeShared<FJsonObject>();
    Plan->SetStringField(TEXT("schema"),ResolverKey.ToString()); Plan->SetStringField(TEXT("definition_id"),Fresh.DefinitionId.ToString());
    Plan->SetStringField(TEXT("resource_id"),Fresh.ResourceId.ToString()); Plan->SetStringField(TEXT("amount_exact"),LexToString(Fresh.Amount));
    Plan->SetStringField(TEXT("territory_id"),Fresh.TerritoryId.ToString()); Plan->SetStringField(TEXT("name"),Fresh.Name);
    Plan->SetStringField(TEXT("resource_name"),Fresh.ResourceName);
    if (!Fresh.AuthoredPlanJson.IsEmpty()) Plan->SetStringField(TEXT("authored_plan"), Fresh.AuthoredPlanJson);
    const bool bGathering=Fresh.Type==EOGDispatchType::Gathering;
    if (bGathering)
    {
        if (!Fresh.Ecology.OriginalId.IsEmpty()) WriteEcology(*Plan, Fresh.Ecology);
        FOGDispatchObjectiveRecord& Objective=Fresh.Objectives.AddDefaulted_GetRef();
        Objective.ObjectiveId=Fresh.DefinitionId;
        Objective.bMandatory=true;
        Objective.TargetEntityId=Fresh.LocationId;
    }
    else
    {
        Plan->SetStringField(TEXT("origin_location_id"),Fresh.LocationId.ToString());
        Plan->SetStringField(TEXT("authored_plan"),Fresh.AuthoredPlanJson);
    }
    FOGEntityId DispatchId;
    const int64 Due=Tick+Fresh.Duration;
    const int64 Seed=static_cast<int64>(GetTypeHash(Request));
    if (!FOGDispatchService(Store).StartDispatchWithAuthority(Fresh.RulerId,Fresh.TargetLocationId,Fresh.Type,
        Fresh.ParticipantIds,Tick,Due,Fresh.Risk,Fresh.RiskTolerance,Serialize(Plan),Fresh.Objectives,
        Fresh.Constraints,Seed,true,DispatchId,Error)) return Rollback();
    if (!Fresh.AuthoredPlanJson.IsEmpty())
    {
        FOGDispatchRecord Issued; bool HasIssued=false;
        if (!Store.TryReadDispatch(DispatchId,HasIssued,Issued,Error) || !HasIssued ||
            !FOGDispatchService(Store).InitializeMissionExecution(Issued,Fresh.AuthoredPlanJson,Error)) return Rollback();
    }

    auto Provenance=MakeShared<FJsonObject>();
    Provenance->SetStringField(TEXT("audit_reason"),TEXT("Resolve the authored dispatch at its saved deadline."));
    Provenance->SetObjectField(TEXT("world_state_inputs"),MakeShared<FJsonObject>());
    Provenance->SetObjectField(TEXT("package_versions"),MakeShared<FJsonObject>());
    Provenance->SetStringField(TEXT("dispatch_id"),DispatchId.ToString());
    Provenance->SetStringField(TEXT("resolver_key"),ResolverKey.ToString());
    Provenance->SetStringField(TEXT("owner_id"),Fresh.RulerId.ToString());
    FOGWorldDirectorScheduleRequest Schedule;
    Schedule.ContentId=DueContent(DispatchId); Schedule.EligibleSinceWorldTick=Tick;
    Schedule.EarliestStartWorldTick=Due; Schedule.LatestStartWorldTick=Due; Schedule.ResolutionSeed=Seed;
    Schedule.DecisionProvenanceJson=Serialize(Provenance);
    FOGWorldDirectorScheduleRecord Deadline;
    if (!FOGWorldDirectorService(Store).ScheduleEligibleContent(Schedule,Deadline,Error)) return Rollback();

    auto Receipt=MakeShared<FJsonObject>();
    Receipt->SetStringField(TEXT("dispatch_id"),DispatchId.ToString());
    Receipt->SetStringField(TEXT("deadline_schedule_id"),Deadline.ScheduleId.ToString());
    Receipt->SetStringField(TEXT("confirmation_token"),Fresh.Token);
    if (!bGathering)
    {
        TArray<FOGEntityId> BeforeLaunch;
        if (!OGDispatchAuthored::CaptureLaunchEvidence(Store, *Definition, Tick, BeforeLaunch, Error))
            return Rollback();
        Receipt->SetArrayField(TEXT("objective_evidence_before_launch_at_same_tick"), DispatchPartyJson(BeforeLaunch));
    }
    Receipt->SetArrayField(TEXT("participant_ids"),DispatchPartyJson(Fresh.ParticipantIds));
    FOGWorldEvent Event; Event.EventId=Request; Event.EventType=bGathering?StartedEvent:AuthoredStartedEvent; Event.WorldTick=Tick;
    Event.PrimaryEntity=Fresh.RulerId; Event.RelatedEntities={DispatchId,Fresh.LocationId};
    for (const auto& Participant:Fresh.ParticipantIds) Event.RelatedEntities.AddUnique(Participant);
    // The target can be unknown until a successful discovery.
    if (bGathering) Event.RelatedEntities.AddUnique(Fresh.TargetLocationId);
    Event.PayloadJson=Serialize(Receipt); Event.bChronicleEligible=true;
    // A visible, reserved Dispatch must also be runnable in this session.
    // The canonical clock publishes its registry with the originating World write.
    if (!Store.AppendWorldEvent(Event,Error) ||
        !(bNestedExecution ?
            Clock.CommitNestedTransactionWithDueActions({Deadline.ScheduleId},ResolverKey,Fresh.RulerId,Error) :
            Clock.CommitTransactionWithDueActions({Deadline.ScheduleId},ResolverKey,Fresh.RulerId,Error)))
        return Rollback();
    return true;
}

bool FOGGatheringDispatch::AttachClock(IOGWorldStore& Store,FOGCanonicalClockRuntime& Clock,FString& Error)
{
    Error.Reset();
    if (!Clock.IsBoundToStore(Store) || Clock.GetCanonicalWorldTick() < 0 ||
        !Store.IsOpen() || Store.IsWriteTransactionActive())
    { Error = TEXT("Dispatch recovery requires its own live canonical World clock."); return false; }
    Clock.RegisterResolver(ResolverKey,&FOGGatheringDispatch::Resolve);
    TArray<FOGEntityId> Ids;
    if (!Store.ListDispatchIds(FOGEntityId(),true,Ids,Error)) return false;
    for (const auto& Id:Ids)
    {
        bool Found=false; FOGDispatchRecord Order; FGatheringPlan Plan;
        if (!Store.TryReadDispatch(Id,Found,Order,Error)) return false;
        if (Found && DecodePlan(Order,Plan) && !RegisterOrder(Store,Clock,Order,Error,false)) return false;
    }
    return true;
}

bool FOGGatheringDispatch::ReadClockSettlementTick(IOGWorldStore& Store,
    const FOGWorldDirectorScheduleRecord& Schedule, const FOGEntityId& Scope, int64 ActivationTick,
    int64 ObservedTick, const FString& Outcome, int64& OutTick, FString& Error)
{
    OutTick = -1;
    TSharedPtr<FJsonObject> Provenance;
    FOGEntityId OrderId;
    if (!Store.IsWriteTransactionActive() || ActivationTick < 0 || ObservedTick < ActivationTick ||
        !Parse(Schedule.DecisionProvenanceJson, Provenance) ||
        !GuidField(*Provenance, TEXT("dispatch_id"), OrderId) || Schedule.ContentId != DueContent(OrderId))
    { Error = TEXT("Dispatch consequence observation requires its owning active clock frame."); return false; }
    bool bFound = false;
    FOGDispatchRecord Order;
    if (!Store.TryReadDispatch(OrderId, bFound, Order, Error)) return false;
    if (!bFound || Order.DispatchId != OrderId || Order.OwnerEntityId != Scope || Order.ResultJson != Outcome ||
        (Order.Status != EOGDispatchStatus::Succeeded && Order.Status != EOGDispatchStatus::Failed))
    { Error = TEXT("Dispatch consequence must match the just-settled canonical order."); return false; }

    FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(Schedule.ScheduleId, bFound, Receipt, Error)) return false;
    const FName Expected = Order.Type == EOGDispatchType::Gathering ? ResolvedEvent : AuthoredResolvedEvent;
    if (!bFound || Receipt.EventId != Schedule.ScheduleId || Receipt.EventType != Expected ||
        Receipt.PrimaryEntity != Order.OwnerEntityId || Receipt.PayloadJson != Outcome ||
        !Receipt.RelatedEntities.Contains(OrderId) ||
        Receipt.WorldTick < ActivationTick || Receipt.WorldTick > ObservedTick)
    { Error = TEXT("Dispatch clock completion cannot precede or substitute its exact authored consequence."); return false; }
    OutTick = Receipt.WorldTick;
    return true;
}

bool FOGGatheringDispatch::Resolve(IOGWorldStore& Store,const FOGWorldDirectorScheduleRecord& Schedule,
    int64 Tick,bool bOffline,FString& Outcome,FString& Error)
{
    Outcome.Reset(); Error.Reset();
    if (!Schedule.ScheduleId.IsValid() || Tick<0)
    { Error=TEXT("Dispatch settlement needs a canonical Director ID and world tick."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    auto Rollback=[&](){FString Ignored; Store.RollbackTransaction(Ignored); return false;};

    // Clock and World consequences share the same transaction. The passed
    // snapshot is a scheduling hint, not independent activation authority.
    FOGWorldDirectorScheduleRecord Current;
    bool ScheduleFound=false;
    if (!Store.TryReadWorldDirectorSchedule(Schedule.ScheduleId,ScheduleFound,Current,Error)) return Rollback();
    TSharedPtr<FJsonObject> Provenance; FOGEntityId Id;
    if (!ScheduleFound || Current.ScheduleId!=Schedule.ScheduleId || Current.Status!=TEXT("active") ||
        Current.ContentId!=Schedule.ContentId || Current.DecisionProvenanceJson!=Schedule.DecisionProvenanceJson ||
        Current.ResolutionSeed!=Schedule.ResolutionSeed || !Current.bHasScheduledStartWorldTick ||
        !Schedule.bHasScheduledStartWorldTick || Current.ScheduledStartWorldTick!=Schedule.ScheduledStartWorldTick ||
        Tick<Current.ScheduledStartWorldTick || !Parse(Current.DecisionProvenanceJson,Provenance) ||
        !GuidField(*Provenance,TEXT("dispatch_id"),Id) || Current.ContentId!=DueContent(Id))
    { Error=TEXT("The gathering deadline does not match the canonical active dispatch."); return Rollback(); }

    FOGWorldEvent Activation;
    if (!FOGWorldDirectorService(Store).ReadCanonicalActivation(Current,Tick,Activation,Error)) return Rollback();

    bool Found=false; FOGDispatchRecord Order; FGatheringPlan Plan;
    if (!Store.TryReadDispatch(Id,Found,Order,Error) || !Found || !DecodePlan(Order,Plan) ||
        Order.ResolveWorldTick!=Current.ScheduledStartWorldTick || Order.ResolutionSeed!=Current.ResolutionSeed ||
        Order.ParticipantEntityIds.IsEmpty() || !IsDistinctDispatchParty(Order.ParticipantEntityIds) ||
        (Order.Type==EOGDispatchType::Gathering && Order.ParticipantEntityIds.Num()!=1))
    { if (Error.IsEmpty()) Error=TEXT("The authored gathering dispatch is no longer readable."); return Rollback(); }
    // Existing deadlines predate the optional explicit resolver/owner
    // declaration. If present, both must agree with the exact saved order.
    FString RecordedResolver; FOGEntityId RecordedOwner;
    if ((Provenance->HasField(TEXT("resolver_key")) &&
         (!Provenance->TryGetStringField(TEXT("resolver_key"),RecordedResolver) || FName(*RecordedResolver)!=ResolverKey)) ||
        (Provenance->HasField(TEXT("owner_id")) &&
         (!GuidField(*Provenance,TEXT("owner_id"),RecordedOwner) || RecordedOwner!=Order.OwnerEntityId)))
    { Error=TEXT("The saved Dispatch deadline belongs to another resolver or owner."); return Rollback(); }

    FOGWorldEvent Issuance;
    if (!VerifyIssuedDeadline(Store, Order, Current, Error, &Issuance)) return Rollback();

    if (Order.Status!=EOGDispatchStatus::Active)
    {
        // The body of this resolver publishes this deterministic receipt
        // only with the authored outcome and its consequences. An arbitrary
        // terminal row cannot discharge the clock's remaining obligation.
        if (Order.Status!=EOGDispatchStatus::Succeeded && Order.Status!=EOGDispatchStatus::Failed)
        { Error=TEXT("The saved Dispatch has no supported terminal replay state."); return Rollback(); }
        FOGWorldEvent Receipt;
        const FName Expected=Order.Type==EOGDispatchType::Gathering?ResolvedEvent:AuthoredResolvedEvent;
        if (!Store.TryReadWorldEvent(Current.ScheduleId,Found,Receipt,Error)) return Rollback();
        if (!Found || Receipt.EventType!=Expected || Receipt.PrimaryEntity!=Order.OwnerEntityId ||
            Receipt.WorldTick<Activation.WorldTick || Receipt.WorldTick>Tick ||
            Receipt.PayloadJson!=Order.ResultJson || !Receipt.RelatedEntities.Contains(Id))
        { Error=TEXT("The terminal Dispatch has no matching authored settlement receipt."); return Rollback(); }
        for (const auto& Participant:Order.ParticipantEntityIds)
            if (!Receipt.RelatedEntities.Contains(Participant))
            { Error=TEXT("The terminal Dispatch receipt belongs to a different party."); return Rollback(); }
        if (Order.Type==EOGDispatchType::Gathering && !CheckExtractionReceiptJoin(Store,Receipt,Error))
            return Rollback();
        Outcome=Order.ResultJson;
        if (!Store.CommitTransaction(Error)) return Rollback();
        return true;
    }

    FOGWorldEvent RecallEvent;
    int64 ReviewedRevision=-1;
    if (!OGDispatchAuthored::ReadRecall(Store,Order,Current.ScheduleId,Tick,RecallEvent,ReviewedRevision,Error))
        return Rollback();
    FOGDispatchRecord Settled;
    FOGWorldEvent ExtractionEvidence;
    TOptional<EOGLocationKnowledgeLevel> LocationDiscovery;
    TOptional<FOGKnowledgeFactRecord> KnowledgeFact;
    const bool bGathering=Order.Type==EOGDispatchType::Gathering;
    TOptional<TSet<FOGEntityId>> LaunchBaseline;
    if (!bGathering)
    {
        TSharedPtr<FJsonObject> Start;
        if (!Parse(Issuance.PayloadJson, Start))
        { Error = TEXT("Authored Dispatch start evidence is unreadable."); return Rollback(); }
        const TCHAR* Field = TEXT("objective_evidence_before_launch_at_same_tick");
        if (Start->HasField(Field))
        {
            const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
            if (!Start->TryGetArrayField(Field, Items) || !Items)
            { Error = TEXT("Authored Dispatch launch evidence is not a valid event list."); return Rollback(); }
            TSet<FOGEntityId> Ids;
            for (const auto& Value : *Items)
            {
                FString Text;
                FGuid Guid;
                if (!Value || !Value->TryGetString(Text) ||
                    !FGuid::ParseExact(Text, EGuidFormats::DigitsWithHyphens, Guid) || !Guid.IsValid() ||
                    Ids.Contains(FOGEntityId(Guid)))
                { Error = TEXT("Authored Dispatch launch evidence has invalid or duplicate IDs."); return Rollback(); }
                Ids.Add(FOGEntityId(Guid));
            }
            LaunchBaseline = MoveTemp(Ids);
        }
    }
    const auto Resolver=[&](const FOGDispatchResolutionContext& Context,FOGDispatchResolutionResult& Result,FString& Failure)
    {
        if (RecallEvent.EventId.IsValid())
            return OGDispatchAuthored::SettleRecall(Store,Order,Context,RecallEvent,bOffline,Result,Failure);
        if (!bGathering)
        {
            bool Access=false;
            TArray<FOGEntityId> Unavailable;
            if (!OGDispatchAuthored::ReadAuthority(Store,Order,Plan.Territory,Plan.Origin,Tick,
                Access,Unavailable,Failure)) return false;
            return OGDispatchAuthored::Evaluate(Store,Order,Context,Plan.Origin,Current.ScheduleId,Tick,bOffline,Access,Unavailable,Result,LocationDiscovery,KnowledgeFact,Failure,
                LaunchBaseline.IsSet() ? &LaunchBaseline.GetValue() : nullptr);
        }
        if (Context.MandatoryObjectives.Num()!=1 || !Context.SecondaryObjectives.IsEmpty() || !Context.HardConstraints.IsEmpty() ||
            Context.MandatoryObjectives[0].ObjectiveId!=Plan.Definition ||
            Context.MandatoryObjectives[0].TargetEntityId!=Order.TargetEntityId)
        { Failure=TEXT("The dispatch objective no longer matches its authored gathering plan."); return false; }

        if (!Plan.Ecology.OriginalId.IsEmpty())
            return SettleEcologyExtraction(Store, Order, Plan, Tick, Current.ScheduleId, bOffline, Result, ExtractionEvidence, Failure);

        if (Order.TargetEntityId == Order.OwnerEntityId)
        {
            Failure=TEXT("Saved gathering source and receiving owner identify the same resource wallet.");
            return false;
        }
        bool Access=false,Owned=false;
        int64 Source=0,Wallet=0;
        if (!HasHoldingAccess(Store,Order.OwnerEntityId,Plan.Territory,Order.TargetEntityId,Tick,Access,Failure) ||
            (Access && !IsActiveOwned(Store,Order.OwnerEntityId,Order.ParticipantEntityIds[0],Tick,Owned,Failure))) return false;
        // An unavailable holding/party cannot collect. Known insufficient
        // source stock likewise makes receiving capacity irrelevant.
        if (Access && Owned && !ReadStock(Store,Order.TargetEntityId,Plan.Resource,Source,Failure, Tick)) return false;
        if (Access && Owned && Source>=Plan.Amount &&
            !ReadStock(Store,Order.OwnerEntityId,Plan.Resource,Wallet,Failure, Tick)) return false;
        Result.bMandatoryObjectivesEvaluated=true; Result.bHardConstraintsEvaluated=true;
        Result.bSurvivalAbortPolicyEvaluated=true;
        const bool Success=Access && Owned && Source>=Plan.Amount && Wallet<=MAX_int64-Plan.Amount;
        if (Success && (!Store.SetResourceBalance(Order.TargetEntityId,Plan.Resource,Source-Plan.Amount,Failure, Tick) ||
            !Store.SetResourceBalance(Order.OwnerEntityId,Plan.Resource,Wallet+Plan.Amount,Failure, Tick))) return false;
        Result.bSucceeded=Success;
        Result.OutcomeState=Success?TEXT("resources_delivered"):TEXT("returned_without_stock");
        auto Json=MakeShared<FJsonObject>();
        Json->SetStringField(TEXT("resource_id"),Plan.Resource.ToString());
        Json->SetStringField(TEXT("delivered_exact"),LexToString(Success?Plan.Amount:0));
        Json->SetStringField(TEXT("summary"),Success?FText::AsNumber(Plan.Amount).ToString()+TEXT(" ")+Plan.ResourceName+TEXT(" delivered."):
            !Access?TEXT("The holding lost access before collection."):!Owned?TEXT("The assigned copy is no longer available."):
            Source<Plan.Amount?TEXT("The site stock changed before collection."):TEXT("The receiving resource balance is full."));
        Json->SetBoolField(TEXT("offline"),bOffline);
        Result.ResultJson=Serialize(Json);
        return true;
    };
    if (!FOGDispatchService(Store).ResolveDispatchWithAuthority(Id,Tick,Resolver,true,Settled,Error)) return Rollback();
    FOGWorldEvent Receipt; Receipt.EventId=Current.ScheduleId; Receipt.EventType=bGathering?ResolvedEvent:AuthoredResolvedEvent;
    Receipt.WorldTick=Tick; Receipt.PrimaryEntity=Order.OwnerEntityId; Receipt.RelatedEntities={Id};
    for (const auto& Participant:Order.ParticipantEntityIds) Receipt.RelatedEntities.AddUnique(Participant);
    if (bGathering || LocationDiscovery.IsSet() || KnowledgeFact.IsSet()) Receipt.RelatedEntities.AddUnique(Order.TargetEntityId);
    if (RecallEvent.EventId.IsValid()) Receipt.RelatedEntities.AddUnique(RecallEvent.EventId);
    if (ExtractionEvidence.EventId.IsValid())
    {
        Receipt.RelatedEntities.AddUnique(ExtractionEvidence.EventId);
        for (const auto& Linked : ExtractionEvidence.RelatedEntities) Receipt.RelatedEntities.AddUnique(Linked);
    }
    Receipt.PayloadJson=Settled.ResultJson; Receipt.bChronicleEligible=true;
    FOGEntityId Report;
    if (!Store.AppendWorldEvent(Receipt,Error) ||
        !FOGDispatchService(Store).BeginParticipantRecovery(Settled,Tick,Receipt.EventId,Error) ||
        (KnowledgeFact.IsSet() && !Store.UpsertKnowledgeFact(KnowledgeFact.GetValue(),Error)) ||
        (LocationDiscovery.IsSet() && !FOGSharedWorldStateService(Store).RecordLocationDiscovery(
            Order.OwnerEntityId,Order.TargetEntityId,LocationDiscovery.GetValue(),Tick,Error,Receipt.EventId)) ||
        !FOGReportService(Store).CreateReport(Order.OwnerEntityId,Receipt.EventId,TEXT("dispatch"),
            0,Tick,Receipt.PayloadJson,Report,Error) || !Store.CommitTransaction(Error)) return Rollback();
    Outcome=MoveTemp(Settled.ResultJson);
    return true;
}

bool FOGGatheringDispatch::ReadOrders(const FOGEntityId& Ruler,TArray<FOGDispatchRecord>& Out,FString& Error) const
{
    Out.Reset();
    if (!Ruler.IsValid())
    { Error=TEXT("Dispatch history requires a selected Ruler."); return false; }
    TArray<FOGEntityId> Ids;
    if (!Store.ListDispatchIds(Ruler,false,Ids,Error)) return false;
    for (const auto& Id:Ids)
    {
        bool Found=false; FOGDispatchRecord Order; FGatheringPlan Plan;
        if (!Store.TryReadDispatch(Id,Found,Order,Error)) return false;
        if (!Found || !DecodePlan(Order, Plan)) continue;
        FOGWorldDirectorScheduleRecord Issued;
        if (!FindIssuedDeadline(Store, Order, Issued, Error)) return false;
        if (Issued.ScheduleId.IsValid()) Out.Add(MoveTemp(Order));
    }
    return true;
}

bool FOGGatheringDispatch::ReadSummary(const FOGDispatchRecord& Order,FString& Name,FString& Outcome)
{
    FGatheringPlan Plan;
    if (!DecodePlan(Order,Plan)) return false;
    Name=Plan.Name;
    TSharedPtr<FJsonObject> Result;
    if (Order.Status==EOGDispatchStatus::Active)
        Outcome=TEXT("Due at world tick ")+FText::AsNumber(Order.ResolveWorldTick).ToString();
    else if (!Parse(Order.ResultJson,Result) || !Result->TryGetStringField(TEXT("summary"),Outcome))
        Outcome=Order.OutcomeState.ToString();
    else if (Order.Type!=EOGDispatchType::Gathering)
    {
        const TArray<TSharedPtr<FJsonValue>>* Objectives=nullptr;
        if (Result->TryGetArrayField(TEXT("objectives"),Objectives) && Objectives)
            for (const auto& Value:*Objectives)
            {
                const TSharedPtr<FJsonObject>* Objective=nullptr;
                FString Label;
                bool bMet=false;
                if (Value.IsValid() && Value->TryGetObject(Objective) && Objective && Objective->IsValid() &&
                    (*Objective)->TryGetStringField(TEXT("name"),Label) &&
                    (*Objective)->TryGetBoolField(TEXT("met"),bMet))
                    Outcome+=TEXT("\n")+Label+(bMet?TEXT(" / met"):TEXT(" / unmet"));
            }
    }
    return true;
}
