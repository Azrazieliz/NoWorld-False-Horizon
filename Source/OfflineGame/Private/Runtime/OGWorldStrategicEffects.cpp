#include "Runtime/OGWorldStrategicRuntime.h"
#include "Runtime/OGFoundationStrategicRuntime.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "World/OGCivilizationLogisticsService.h"
#include "World/OGDomainCoreService.h"
#include "World/OGFactionWarService.h"
#include "World/OGGatheringDispatch.h"
#include "Misc/SecureHash.h"
#include "World/OGProjectService.h"
#include "World/OGRealityGraphService.h"
#include "World/OGSharedWorldStateService.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGTerritoryProjectDefinition.h"

namespace
{
FString Json(const TSharedPtr<FJsonObject>& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool Parse(const FString& Text,TSharedPtr<FJsonObject>& Object,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Object) || !Object)
    { if (Error.IsEmpty()) Error=TEXT("Authored strategic effect must be an unambiguous object."); return false; }
    return true;
}
FOGEntityId Entity(const TSharedPtr<FJsonObject>& P,const TCHAR* Key,const FOGStrategicRuleContext& C)
{
    FString Text; if (!P->TryGetStringField(Key,Text)) return {};
    return FOGStrategicRuleExecution::ResolveEntity(Text.StartsWith(TEXT("$"))?Text.Mid(1):Text,C);
}
bool Exact(const TSharedPtr<FJsonObject>& P,const TCHAR* K,int64& V,FString& Error)
{
    FString S; if (P->TryGetStringField(K,S) && LexTryParseString(V,*S) && S==LexToString(V)) return true;
    Error=FString::Printf(TEXT("Authored effect requires exact integer %s."),K); return false;
}
bool Entities(const TSharedPtr<FJsonObject>& P,const TCHAR* K,const FOGStrategicRuleContext& C,
    TArray<FOGEntityId>& Out,FString& Error)
{
    const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
    if (!P->TryGetArrayField(K,Items)) return true;
    for (const auto& Item:*Items)
    {
        FString Text; if (!Item || !Item->TryGetString(Text)) { Error=TEXT("Effect participant must be a canonical binding."); return false; }
        const auto Id=FOGStrategicRuleExecution::ResolveEntity(Text.StartsWith(TEXT("$"))?Text.Mid(1):Text,C);
        if (!Id.IsValid()) { Error=TEXT("Effect participant binding is unavailable."); return false; } Out.AddUnique(Id);
    }
    return true;
}
bool Costs(const TSharedPtr<FJsonObject>& P,const TCHAR* K,TArray<FOGProjectResourceCost>& Out,FString& Error)
{
    const TArray<TSharedPtr<FJsonValue>>* Items=nullptr; if (!P->TryGetArrayField(K,Items)) return true;
    for (const auto& Item:*Items)
    {
        if (!Item || Item->Type!=EJson::Object) return false;
        const auto O=Item->AsObject(); FString Resource; FOGProjectResourceCost Cost;
        if (!O->TryGetStringField(TEXT("resource_id"),Resource) || !FOGContentId(Resource).IsValid() ||
            !Exact(O,TEXT("amount"),Cost.Amount,Error) || Cost.Amount<=0) return false;
        Cost.ResourceId=FOGContentId(Resource); Out.Add(Cost);
    }
    return true;
}
}

bool FOGWorldStrategicRuntime::ApplyEffects(const TArray<FOGWorldStrategicEventEffect>& Effects,
    const FOGStrategicRuleContext& Context,const FOGEntityId& Cause,bool& Succeeded,FString& FailureReason,FString& Error)
{
    Succeeded=false; FailureReason.Reset();
    FOGCanonicalReadStamp Stamp;
    if (!Clock.IsResolvingGameplayAction() || !Store.TryGetActiveTransactionReadStamp(Stamp) || Stamp.TransactionDepth<2)
    { Error=TEXT("Strategic effect batches require the event phase savepoint below the clock transaction."); return false; }
    auto PendingBefore=Clock.PendingGameplayDueActions;
    TSet<FName> AppliedReceiptKinds;
    for (int32 Index=0;Index<Effects.Num();++Index)
    {
        const auto& Effect=Effects[Index];
        if (Effect.Kind==TEXT("territorial_outcomes") || Effect.Kind==TEXT("facility_outcomes") || Effect.Kind==TEXT("geography_outcomes"))
        { if (AppliedReceiptKinds.Contains(Effect.Kind)) continue; AppliedReceiptKinds.Add(Effect.Kind); }
        FOGStrategicRuleContext C=Context;
        FGuid Request;
        FGuid::ParseExact(FMD5::HashAnsiString(*(Cause.ToString()+TEXT(":effect:")+LexToString(Index))),EGuidFormats::Digits,Request);
        C.Bindings.Add(TEXT("effect"),FOGEntityId(Request));
        FString EffectError;
        if (!ApplyEffect(Effect,C,Cause,EffectError))
        {
            Clock.PendingGameplayDueActions=MoveTemp(PendingBefore);
            FailureReason=FString::Printf(TEXT("%s: %s"),*Effect.Kind.ToString(),
                EffectError.IsEmpty()?TEXT("The canonical gameplay prerequisites could not be satisfied."):*EffectError);
            return true;
        }
    }
    Succeeded=true; return true;
}

bool FOGWorldStrategicRuntime::ApplyEffect(const FOGWorldStrategicEventEffect& Effect,
    const FOGStrategicRuleContext& C,const FOGEntityId& Cause,FString& Error)
{
    if (!Clock.IsResolvingGameplayAction() || !Store.IsWriteTransactionActive() || C.WorldTick!=Clock.GetGameplayObservationTick())
    { Error=TEXT("Strategic effects require their exact canonical gameplay transaction."); return false; }
    bool Found=false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(Cause,Found,Event,Error) || !Found || Event.EventType!=TEXT("world.strategic_resolved") || Event.WorldTick!=C.WorldTick)
    { if (Error.IsEmpty()) Error=TEXT("Strategic effect has no canonical authored phase receipt."); return false; }
    TSharedPtr<FJsonObject> P; if (!Parse(Effect.PayloadJson,P,Error)) return false;
    if (Effect.Kind==TEXT("territorial_outcomes") || Effect.Kind==TEXT("facility_outcomes") || Effect.Kind==TEXT("geography_outcomes"))
    {
        TSharedPtr<FJsonObject> Receipt; if (!Parse(Event.PayloadJson,Receipt,Error)) return false;
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        if (!Receipt->TryGetArrayField(Effect.Kind.ToString(),Rows)) { Error=TEXT("Strategic phase did not retain its resolved consequence operands."); return false; }
        for (int32 I=0;I<Rows->Num();++I)
        {
            if (Effect.Kind==TEXT("territorial_outcomes"))
            {
                FOGTerritoryClaimRecord Claim;
                if (!FOGTerritoryControlService(Store).ApplyResolvedOutcome(Cause,I,C.WorldTick,
                    FOGStrategicRuleExecution::CalendarResolver(Clock.GetPolicy().MakeCalendarElapsedResolver()),Claim,Error)) return false;
            }
            else if (Effect.Kind==TEXT("facility_outcomes"))
            { FOGEntityId ReceiptId; if (!FOGProjectService(Store).ApplyFacilityOutcome(Cause,I,C.WorldTick,ReceiptId,Error)) return false; }
            else if (!FOGRealityGraphService(Store).ApplyGeographyOutcome(Cause,I,C.WorldTick,Error)) return false;
        }
        return true;
    }
    if (Effect.Kind==TEXT("resource_transfer"))
    {
        const auto From=Entity(P,TEXT("from"),C),To=Entity(P,TEXT("to"),C);
        FString Resource; int64 Amount=0,Source=0,Destination=0;
        if (!From.IsValid() || !To.IsValid() || !P->TryGetStringField(TEXT("resource_id"),Resource) ||
            !FOGContentId(Resource).IsValid() || !Exact(P,TEXT("amount"),Amount,Error) || Amount<=0) return false;
        if (!Store.TryReadResourceBalance(From,FOGContentId(Resource),Found,Source,Error,C.WorldTick)) return false;
        if (!Found || Source<Amount) { Error=TEXT("Strategic transfer cannot manufacture unavailable stock."); return false; }
        if (From==To) return true;
        if (!Store.TryReadResourceBalance(To,FOGContentId(Resource),Found,Destination,Error,C.WorldTick) || Destination>MAX_int64-Amount) return false;
        return Store.SetResourceBalance(From,FOGContentId(Resource),Source-Amount,Error,C.WorldTick) &&
            Store.SetResourceBalance(To,FOGContentId(Resource),Destination+Amount,Error,C.WorldTick);
    }
    if (Effect.Kind==TEXT("core_outcome"))
    {
        const auto Core=Entity(P,TEXT("core_id"),C); FString Operation;
        if (!Core.IsValid() || !P->TryGetStringField(TEXT("operation_id"),Operation) || !FOGContentId(Operation).IsValid()) return false;
        return FOGDomainCoreService(Store).ExecuteOperation(C.ActorId,Core,FOGContentId(Operation),Entity(P,TEXT("target_id"),C),
            C.Bindings.FindRef(TEXT("effect")),C.WorldTick,Error,Host);
    }
    if (Effect.Kind==TEXT("project"))
    {
        FString Definition;
        if (!P->TryGetStringField(TEXT("definition_id"),Definition)) return false;
        auto* Library=UOGDefinitionLibrary::Get();
        const auto* D=Library?Cast<UOGTerritoryProjectDefinition>(Library->Resolve(UOGTerritoryProjectDefinition::DefinitionSystem(),FOGContentId(Definition))):nullptr;
        if (!D) { Error=TEXT("Strategic construction requires its exact installed Project definition."); return false; }
        FOGEntityId Project,Schedule; FOGFoundationStrategicRuntime Runtime(Store);
        return D->Issue(Store,Runtime,C.ActorId,Entity(P,TEXT("territory_id"),C),C.WorldTick,Project,Schedule,Error,&Clock);
    }
    if (Effect.Kind==TEXT("project_interrupt"))
    {
        bool Cancel=false; FString Reason; P->TryGetBoolField(TEXT("cancel"),Cancel); P->TryGetStringField(TEXT("reason"),Reason);
        return FOGProjectService(Store).InterruptProject(Entity(P,TEXT("project_id"),C),Cause,C.WorldTick,Cancel,Reason,Error);
    }
    if (Effect.Kind==TEXT("military_operation"))
    {
        FOGMilitaryOperationRequest Request; Request.IssuerId=C.ActorId;
        Request.WarId=Entity(P,TEXT("war_id"),C); Request.FrontId=Entity(P,TEXT("front_id"),C);
        Request.TerritoryId=Entity(P,TEXT("territory_id"),C); Request.LocationId=Entity(P,TEXT("location_id"),C);
        Request.OrderId=Entity(P,TEXT("order_id"),C); FString Definition,Objective;
        if (!P->TryGetStringField(TEXT("definition_id"),Definition)) return false;
        Request.DefinitionId=FOGContentId(Definition); if (P->TryGetStringField(TEXT("objective_id"),Objective)) Request.ObjectiveId=FOGContentId(Objective);
        if (!Entities(P,TEXT("army_ids"),C,Request.ArmyIds,Error) || !Entities(P,TEXT("opposing_army_ids"),C,Request.OpposingArmyIds,Error) ||
            !Entities(P,TEXT("facility_ids"),C,Request.FacilityIds,Error)) return false;
        FOGEntityId Operation; int64 Due=-1;
        return FOGFactionWarService(Store).StartMilitaryOperation(Request,C.WorldTick,Operation,Due,Error);
    }
    if (Effect.Kind==TEXT("shipment"))
    {
        FOGShipmentRequest Request; Request.OwnerId=C.ActorId;
        Request.ProviderId=Entity(P,TEXT("provider_id"),C); Request.DestinationOwnerId=Entity(P,TEXT("destination_owner_id"),C);
        Request.MovingArmyId=Entity(P,TEXT("moving_army_id"),C); Request.ReinforceArmyId=Entity(P,TEXT("reinforce_army_id"),C);
        if (!Entities(P,TEXT("route_ids"),C,Request.RouteIds,Error) || !Costs(P,TEXT("cargo"),Request.Cargo,Error)) return false;
        FOGEntityId Shipment; int64 Due=-1;
        return FOGCivilizationLogisticsService(Store).StartShipment(Request,C.WorldTick,Shipment,Due,Error);
    }
    if (Effect.Kind==TEXT("dispatch"))
    {
        FString Definition;
        if (!P->TryGetStringField(TEXT("definition_id"),Definition)) return false;
        auto* Library=UOGDefinitionLibrary::Get();
        const auto* D=Library?Cast<UOGGatheringDispatchDefinition>(Library->Resolve(TEXT("gathering_dispatch"),FOGContentId(Definition))):nullptr;
        if (!D) { Error=TEXT("Autonomous Dispatch requires its actual installed mission definition."); return false; }
        FOGGatheringDispatch Service(Store); FOGGatheringDispatchQuote Quote;
        TArray<FOGEntityId> Participants;
        if (!Entities(P,TEXT("participants"),C,Participants,Error)) return false;
        const auto Territory=Entity(P,TEXT("territory_id"),C);
        if (P->HasField(TEXT("participants")))
        { if (!Service.PreviewParty(*D,C.ActorId,Territory,Participants,C.WorldTick,Quote,Error)) return false; }
        else if (!Service.SelectParty(*D,C.ActorId,Territory,C.WorldTick,Quote,Error)) return false;
        if (!Quote.bCanStart) { Error=Quote.Reason; return false; }
        return Service.Start(Quote,C.Bindings.FindRef(TEXT("effect")),Clock,Error);
    }
    if (Effect.Kind==TEXT("faction_relation"))
    {
        const auto A=Entity(P,TEXT("source_faction"),C),B=Entity(P,TEXT("target_faction"),C);
        FOGFactionRecord Faction; if (!Store.TryReadFaction(A,Found,Faction,Error) || !Found || Faction.LeaderRulerId!=C.ActorId)
        { Error=TEXT("Autonomous geopolitical response requires the actual faction leader."); return false; }
        FString Relation; bool Active=true; P->TryGetStringField(TEXT("relation"),Relation); P->TryGetBoolField(TEXT("active"),Active);
        FOGFactionWarService Service(Store);
        if (Relation==TEXT("alliance")) return Active?Service.FormAlliance(A,B,C.WorldTick,Error):Service.BreakAlliance(A,B,C.WorldTick,Error);
        if (Relation==TEXT("support")) return Service.SetSupport(A,B,Active,C.WorldTick,Error);
        if (Relation==TEXT("subordination")) return Service.SetSubordination(A,B,Active,C.WorldTick,Error);
        if (Relation==TEXT("war"))
        {
            FString Objective; if (!P->TryGetStringField(TEXT("objective"),Objective)) return false;
            FOGEntityId War; return Service.DeclareWar(A,B,FName(*Objective),Entity(P,TEXT("target_id"),C),C.WorldTick,War,Error);
        }
        Error=TEXT("The authored geopolitical response is unsupported."); return false;
    }
    if (Effect.Kind==TEXT("knowledge"))
    {
        FOGKnowledgeFactRecord Fact; Fact.OwnerEntityId=Entity(P,TEXT("owner_id"),C); if (!Fact.OwnerEntityId.IsValid()) Fact.OwnerEntityId=C.ActorId;
        Fact.SubjectEntityId=Entity(P,TEXT("subject_id"),C); FString Key,Belief; int64 Confidence=0;
        if (!P->TryGetStringField(TEXT("fact_key"),Key) || !P->TryGetStringField(TEXT("belief_state"),Belief) ||
            !Exact(P,TEXT("confidence_bps"),Confidence,Error) || Confidence<0 || Confidence>10000) return false;
        const TSharedPtr<FJsonObject>* Value=nullptr;
        if (!P->TryGetObjectField(TEXT("value"),Value)) return false;
        Fact.FactKey=FName(*Key); Fact.BeliefState=FName(*Belief); Fact.ConfidenceBps=static_cast<int32>(Confidence); Fact.ValueJson=Json(*Value);
        Fact.LearnedWorldTick=Fact.UpdatedWorldTick=Fact.EvidenceWorldTick=C.WorldTick; Fact.bHasEvidenceWorldTick=true;
        Fact.SourceEntityId=Event.PrimaryEntity; Fact.SourceEventId=Cause;
        return Store.UpsertKnowledgeFact(Fact,Error);
    }
    if (Effect.Kind==TEXT("world_state"))
    {
        const auto Subject=Entity(P,TEXT("subject_id"),C); FName Kind; FString Text; int64 Revision=0;
        if (!Store.TryReadEntity(Subject,Found,Kind,Text,Revision,Error) || !Found) return false;
        TSharedPtr<FJsonObject> State; const TSharedPtr<FJsonObject>* Changes=nullptr;
        if (!Parse(Text,State,Error) || !P->TryGetObjectField(TEXT("changes"),Changes)) return false;
        const TSharedPtr<FJsonObject>* Existing=nullptr;
        auto Strategic=State->TryGetObjectField(TEXT("strategic_state"),Existing)?*Existing:MakeShared<FJsonObject>();
        for (const auto& Change:(*Changes)->Values) Strategic->SetField(Change.Key,Change.Value);
        Strategic->SetStringField(TEXT("source_event_id"),Cause.ToString()); Strategic->SetStringField(TEXT("updated_world_tick"),LexToString(C.WorldTick));
        State->SetObjectField(TEXT("strategic_state"),Strategic);
        return Store.UpsertEntity(Subject,Kind,C.WorldTick,Json(State),Error);
    }
    Error=TEXT("The authored World event effect has no canonical execution adapter."); return false;
}
