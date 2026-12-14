#include "Intelligence/OGIntelligenceOutcomeFeedback.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGProjectService.h"
#include "Content/OGDefinitionLibrary.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/SecureHash.h"

// A related character, route or location is not a join key for a plan.
// Require the exact output object and its own terminal production receipt.
namespace OGIssuedOutcomes
{
using FObject=TSharedPtr<FJsonObject>;
FString Field(const FObject& O,const TCHAR* K)
{ FString S; if (O) O->TryGetStringField(K,S); return S; }
FOGEntityId Id(const FObject& O,const TCHAR* K)
{
    FGuid G;
    return FGuid::Parse(Field(O,K),G) && G.IsValid()?FOGEntityId(G):FOGEntityId();
}
bool Parse(const FString& Text,FObject& Out)
{
    FString Ignored;
    return UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Ignored) &&
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) && Out;
}
bool Number(const FObject& O,const TCHAR* Key,int64& Out)
{
    const FString S=Field(O,Key);
    return LexTryParseString(Out,*S) && S==LexToString(Out) && Out>=0;
}
bool Read(IOGWorldStore& Store,const FOGWorldEvent& Cause,int64 Tick,FOGEntityId& Owner,FObject& Result,FString& Error)
{
    Owner={}; Result.Reset();
    if (!Cause.EventId.IsValid() || !Cause.PrimaryEntity.IsValid() || Cause.WorldTick<0 || Cause.WorldTick>Tick) return true;
    const auto Type=Cause.EventType;
    if (Type!=TEXT("dispatch.gathering_resolved") && Type!=TEXT("dispatch.authored_resolved") &&
        Type!=TEXT("logistics.resolved") && Type!=TEXT("foundation.strategy.project_refreshed") &&
        Type!=TEXT("foundation.strategy.project_started")) return true;
    FOGWorldEvent Receipt; bool Found=false;
    if (!Store.TryReadWorldEvent(Cause.EventId,Found,Receipt,Error)) return false;
    if (!Found || Receipt.EventId!=Cause.EventId || Receipt.WorldTick!=Cause.WorldTick || Receipt.EventType!=Type ||
        Receipt.PrimaryEntity!=Cause.PrimaryEntity || Receipt.RelatedEntities!=Cause.RelatedEntities ||
        Receipt.PayloadJson!=Cause.PayloadJson) return true;
    FObject Body; if (!Parse(Receipt.PayloadJson,Body)) return true;
    FOGEntityId Produced,Sponsor; FString Kind,Outcome;
    int64 Started=-1; bool Success=false,CompleteSuccess=false;
    if (Type==TEXT("dispatch.gathering_resolved") || Type==TEXT("dispatch.authored_resolved"))
    {
        if (Receipt.RelatedEntities.IsEmpty()) return true;
        Produced=Receipt.RelatedEntities[0];
        FOGDispatchRecord Order;
        if (!Store.TryReadDispatch(Produced,Found,Order,Error)) return false;
        if (!Found || Order.DispatchId!=Produced || Order.OwnerEntityId!=Receipt.PrimaryEntity ||
            (Order.Type==EOGDispatchType::Gathering)!=(Type==TEXT("dispatch.gathering_resolved")) ||
            (Order.Status!=EOGDispatchStatus::Succeeded && Order.Status!=EOGDispatchStatus::Failed) ||
            Order.ResultJson!=Receipt.PayloadJson || Order.StartWorldTick<0 || Order.ResolveWorldTick>Receipt.WorldTick ||
            Order.OutcomeState.IsNone()) return true;
        for (const auto& Member:Order.ParticipantEntityIds) if (!Receipt.RelatedEntities.Contains(Member)) return true;
        Kind=TEXT("dispatch"); Outcome=Order.OutcomeState.ToString(); Sponsor=Order.OwnerEntityId; Started=Order.StartWorldTick;
        if (Body->HasField(TEXT("outcome")) && Field(Body,TEXT("outcome"))!=Outcome) return true;
        Success=Order.Status==EOGDispatchStatus::Succeeded && Order.OutcomeState!=TEXT("recalled");
        CompleteSuccess=Success && (Order.OutcomeState==TEXT("completed") || Order.OutcomeState==TEXT("resources_delivered"));
    }
    else if (Type==TEXT("logistics.resolved"))
    {
        Produced=Id(Body,TEXT("shipment_id")); const auto RouteId=Id(Body,TEXT("route_id"));
        if (!Produced.IsValid() || Receipt.PrimaryEntity!=Produced || !RouteId.IsValid() || !Receipt.RelatedEntities.Contains(RouteId)) return true;
        FName EntityKind; FString Json; int64 Revision=0,Updated=0,Sequence=0,Retained=0; FObject State;
        if (!Store.TryReadEntity(Produced,Found,EntityKind,Json,Revision,Error)) return false;
        if (!Found || EntityKind!=TEXT("logistics_shipment") || !Parse(Json,State) ||
            !Number(State,TEXT("created_tick"),Started) || !Number(State,TEXT("updated_tick"),Updated) ||
            Updated!=Receipt.WorldTick || Field(State,TEXT("last_outcome_json"))!=Receipt.PayloadJson ||
            !Number(Body,TEXT("sequence"),Sequence) || Sequence==MAX_int64 ||
            !Number(State,TEXT("sequence"),Retained) || Retained!=Sequence+1) return true;
        Sponsor=Id(State,TEXT("owner_id")); Outcome=Field(State,TEXT("status"));
        if (!Sponsor.IsValid() || !Receipt.RelatedEntities.Contains(Sponsor) || Field(Body,TEXT("outcome"))!=Outcome ||
            (Outcome!=TEXT("delivered") && Outcome!=TEXT("lost") && Outcome!=TEXT("captured") && Outcome!=TEXT("returned"))) return true;
        FOGLogisticsRouteRecord Route;
        if (!Store.TryReadLogisticsRoute(RouteId,Found,Route,Error)) return false;
        if (!Found || Route.RouteId!=RouteId || !Receipt.RelatedEntities.Contains(Route.OriginLocationId) ||
            !Receipt.RelatedEntities.Contains(Route.DestinationLocationId)) return true;
        Kind=TEXT("shipment"); Success=CompleteSuccess=Outcome==TEXT("delivered");
    }
    else
    {
        Sponsor=Receipt.PrimaryEntity;
        for (const auto& Candidate:Receipt.RelatedEntities)
        {
            FOGProjectRecord Project;
            if (!Store.TryReadProject(Candidate,Found,Project,Error)) return false;
            if (!Found || Project.OwnerEntityId!=Sponsor || Project.ProjectId!=Candidate) continue;
            bool Recognized=false,Completed=false; FOGEntityId Actual;
            if (!FOGProjectService::ReadCompletionAt(Store,Candidate,Sponsor,Tick,Recognized,Completed,Actual,Error)) return false;
            if (!Recognized || !Completed || Actual!=Receipt.EventId) continue;
            if (Produced.IsValid()) return true;
            Produced=Candidate; Started=Project.StartWorldTick;
        }
        Kind=TEXT("project"); Outcome=TEXT("completed"); Success=CompleteSuccess=true;
    }
    if (!Sponsor.IsValid() || !Produced.IsValid() || Started<0 || Started>Receipt.WorldTick) return true;
    Owner=Sponsor; Result=MakeShared<FJsonObject>();
    Result->SetStringField(TEXT("schema"),TEXT("noworld.issued-operation-result.v1"));
    Result->SetStringField(TEXT("owner_id"),Sponsor.ToString());
    Result->SetStringField(TEXT("issued_entity_id"),Produced.ToString());
    Result->SetStringField(TEXT("effect_kind"),Kind);
    Result->SetStringField(TEXT("issued_tick_exact"),LexToString(Started));
    Result->SetStringField(TEXT("terminal_receipt_id"),Receipt.EventId.ToString());
    Result->SetStringField(TEXT("terminal_tick_exact"),LexToString(Receipt.WorldTick));
    Result->SetStringField(TEXT("outcome"),Outcome);
    Result->SetBoolField(TEXT("operation_succeeded"),Success);
    Result->SetBoolField(TEXT("fully_succeeded"),CompleteSuccess);
    return true;
}
}

bool FOGIntelligenceOutcomeFeedback::ReadIssuedOutcome(IOGWorldStore& Store,const FOGWorldEvent& Cause,int64 Tick,
    FOGEntityId& Sponsor,TSharedPtr<FJsonObject>& Result,FString& Error)
{ return OGIssuedOutcomes::Read(Store,Cause,Tick,Sponsor,Result,Error); }

namespace OGIssuedOutcomes
{
FOGEntityId OutcomeAddress(const FOGEntityId& Sponsor,const FString& Kind,const FOGEntityId& Issued)
{
    const FString Address=TEXT("noworld:issued_outcome:v1:")+Sponsor.ToString()+TEXT(":")+Kind+TEXT(":")+Issued.ToString();
    FGuid G; FGuid::ParseExact(FMD5::HashAnsiString(*Address),EGuidFormats::Digits,G); return FOGEntityId(G);
}
}

// A compact address, not a second completion authority. The corresponding
// terminal ledger event is re-opened on every use. Only the canonical receipt
// consumer can publish the address, in the same transaction as ingestion.
bool FOGIntelligenceOutcomeFeedback::AddressIssuedOutcome(IOGWorldStore& Store,const FOGWorldEvent& Cause,
    int64 Tick,FOGEntityId& Sponsor,FString& Error)
{
    TSharedPtr<FJsonObject> Result;
    if (!Store.IsWriteTransactionActive() || !ReadIssuedOutcome(Store,Cause,Tick,Sponsor,Result,Error)) return false;
    if (!Result) return true;
    const auto Address=OGIssuedOutcomes::OutcomeAddress(Sponsor,Result->GetStringField(TEXT("effect_kind")),
        OGIssuedOutcomes::Id(Result,TEXT("issued_entity_id")));
    bool Found=false; FName Kind; FString Text; int64 Revision=0;
    if (!Store.TryReadEntity(Address,Found,Kind,Text,Revision,Error)) return false;
    if (Found)
    {
        TSharedPtr<FJsonObject> Existing;
        if (Kind==TEXT("intelligence_issued_outcome") && OGIssuedOutcomes::Parse(Text,Existing) &&
            OGIssuedOutcomes::Id(Existing,TEXT("terminal_receipt_id"))==Cause.EventId) return true;
        Error=TEXT("The same issued operation cannot have two different terminal receipts."); return false;
    }
    auto Entry=MakeShared<FJsonObject>(); Entry->SetStringField(TEXT("terminal_receipt_id"),Cause.EventId.ToString());
    return FJsonSerializer::Serialize(Entry,TJsonWriterFactory<>::Create(&Text)) &&
        Store.UpsertEntity(Address,TEXT("intelligence_issued_outcome"),Tick,Text,Error);
}

bool FOGIntelligenceOutcomeFeedback::RecallIssuedOutcome(IOGWorldStore& Store,const FOGEntityId& Sponsor,
    const FString& EffectKind,const FOGEntityId& Issued,int64 IssuedTick,int64 Tick,TSharedPtr<FJsonObject>& Result,FString& Error)
{
    Result.Reset();
    const auto Address=OGIssuedOutcomes::OutcomeAddress(Sponsor,EffectKind,Issued);
    bool Found=false; FName Kind; FString Text; int64 Revision=0;
    if (!Store.TryReadEntity(Address,Found,Kind,Text,Revision,Error)) return false;
    if (!Found) return true;
    TSharedPtr<FJsonObject> Index;
    if (Kind!=TEXT("intelligence_issued_outcome") || !OGIssuedOutcomes::Parse(Text,Index))
    { Error=TEXT("The coarse address for an issued operation is unreadable."); return false; }
    const auto Target=OGIssuedOutcomes::Id(Index,TEXT("terminal_receipt_id")); FOGWorldEvent Receipt;
    if (!Target.IsValid() || !Store.TryReadWorldEvent(Target,Found,Receipt,Error)) return false;
    if (!Found || Receipt.EventId!=Target || Receipt.WorldTick<IssuedTick || Receipt.WorldTick>Tick) return true;
    FOGEntityId ActualOwner;
    if (!ReadIssuedOutcome(Store,Receipt,Tick,ActualOwner,Result,Error)) return false;
    if (Result && (ActualOwner!=Sponsor || OGIssuedOutcomes::Id(Result,TEXT("issued_entity_id"))!=Issued ||
        Result->GetStringField(TEXT("effect_kind"))!=EffectKind ||
        Result->GetStringField(TEXT("issued_tick_exact"))!=LexToString(IssuedTick))) Result.Reset();
    return true;
}
