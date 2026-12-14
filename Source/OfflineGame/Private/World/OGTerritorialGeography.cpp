#include "World/OGRealityGraphService.h"
#include "World/OGSettlementCharter.h"
#include "World/OGSovereigntyDefinitions.h"
#include "World/OGStrategicRuleExecution.h"
#include "OGSovereigntyJson.h"

using namespace OGSovereigntyJson;

namespace
{
bool Provenance(IOGWorldStore& Store,const FOGEntityId& Id,int64 Tick,FOGWorldEvent& Event,FString& Error)
{
    bool Found=false;
    if (!Store.TryReadWorldEvent(Id,Found,Event,Error)) return false;
    if (!Found || Event.WorldTick>Tick)
    { Error=TEXT("Geographical change requires an already resolved canonical event."); return false; }
    return true;
}
bool GeographyProducer(FName Type)
{
    return Type==TEXT("civilization.settlement_admitted") ||
        Type==TEXT("war.engagement_resolved") || Type==TEXT("dispatch.resolved") ||
        Type==TEXT("dispatch.authored_resolved") || Type==TEXT("dispatch.gathering_resolved") ||
        Type==TEXT("project.completed") || Type==TEXT("project.phase_resolved") || Type==TEXT("world.strategic_resolved") ||
        Type==TEXT("noworld.narrative.command_applied") || Type==TEXT("individual.action_resolved") ||
        Type==TEXT("individual.promoted") || Type==TEXT("individual.state_changed") || Type==TEXT("individual.died") ||
        Type==TEXT("individual.revived") || Type==TEXT("individual.recruited") || Type==TEXT("individual.released") ||
        Type==TEXT("individual.existentially_destroyed") || Type==TEXT("individual.regressed") ||
        Type==TEXT("individual.reincarnated") || Type==TEXT("individual.terminated") ||
        Type==TEXT("individual.heroified") || Type==TEXT("relationship.resolved");
}
}

bool FOGRealityGraphService::BindLocationRealityTime(const FOGEntityId& LocationId,const FOGEntityId& RealityId,
    const FOGEntityId& TimeDomainId,const FOGEntityId& ProvenanceEventId,int64 WorldTick,FString& OutError)
{
    FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    bool Found=false; FOGLocationRecord Location; FOGRealityNodeRecord Reality; FOGTimeDomainRecord Time;
    FOGWorldEvent Event;
    if (!Store.TryReadLocation(LocationId,Found,Location,OutError) || !Found ||
        !Store.TryReadRealityNode(RealityId,Found,Reality,OutError) || !Found ||
        !Store.TryReadTimeDomain(TimeDomainId,Found,Time,OutError) || !Found ||
        !Provenance(Store,ProvenanceEventId,WorldTick,Event,OutError))
    { if (OutError.IsEmpty()) OutError=TEXT("Physical time ownership requires existing Location, Reality and Time Domain."); return false; }
    if (Location.CreatedWorldTick>WorldTick)
    { OutError=TEXT("Physical time ownership cannot precede its Location."); return false; }
    const FOGEntityId BindingId=StableId(TEXT("location_reality_binding"),LocationId.ToString());
    TSharedPtr<FJsonObject> State;
    if (!Load(Store,BindingId,TEXT("location_reality_binding"),Found,State,OutError)) return false;
    TArray<TSharedPtr<FJsonValue>> History;
    const TArray<TSharedPtr<FJsonValue>>* Existing=nullptr;
    if (State->TryGetArrayField(TEXT("history"),Existing)) History=*Existing;
    if (!History.IsEmpty())
    {
        auto Last=History.Last()->AsObject(); int64 LastTick=0;
        if (!Last || !Integer(Last,TEXT("world_tick"),LastTick) || LastTick>WorldTick)
        { OutError=TEXT("Physical time ownership cannot rewrite retained chronology."); return false; }
        FString LastReality,LastTime;
        Last->TryGetStringField(TEXT("reality_id"),LastReality); Last->TryGetStringField(TEXT("time_domain_id"),LastTime);
        if (LastReality==RealityId.ToString() && LastTime==TimeDomainId.ToString()) return Transaction.Commit();
    }
    auto Entry=MakeShared<FJsonObject>(); PutInteger(Entry,TEXT("world_tick"),WorldTick);
    Entry->SetStringField(TEXT("reality_id"),RealityId.ToString());
    Entry->SetStringField(TEXT("time_domain_id"),TimeDomainId.ToString());
    Entry->SetStringField(TEXT("source_event_id"),ProvenanceEventId.ToString());
    History.Add(MakeShared<FJsonValueObject>(Entry));
    State->SetStringField(TEXT("location_id"),LocationId.ToString()); State->SetArrayField(TEXT("history"),History);
    if (!Save(Store,BindingId,TEXT("location_reality_binding"),WorldTick,State,OutError)) return false;
    return Transaction.Commit();
}

bool FOGRealityGraphService::ResolveLocationRealityTime(const FOGEntityId& LocationId,int64 WorldTick,
    FOGEntityId& OutRealityId,FOGEntityId& OutTimeDomainId,FString& OutError) const
{
    OutRealityId={}; OutTimeDomainId={};
    TSet<FOGEntityId> Visited; FOGEntityId Cursor=LocationId;
    while (Cursor.IsValid())
    {
        if (Visited.Contains(Cursor)) { OutError=TEXT("Physical Location ancestry contains a cycle."); return false; }
        Visited.Add(Cursor);
        bool Found=false; FOGLocationRecord Location;
        if (!Store.TryReadLocation(Cursor,Found,Location,OutError)) return false;
        if (!Found || Location.CreatedWorldTick>WorldTick)
        { OutError=TEXT("Physical time ownership references an unknown or not-yet-existing Location."); return false; }
        TSharedPtr<FJsonObject> State;
        if (!Load(Store,StableId(TEXT("location_reality_binding"),Cursor.ToString()),TEXT("location_reality_binding"),Found,State,OutError)) return false;
        if (Found)
        {
            const TArray<TSharedPtr<FJsonValue>>* History=nullptr;
            if (!State->TryGetArrayField(TEXT("history"),History)) { OutError=TEXT("Location time history is missing."); return false; }
            for (int32 Index=History->Num()-1;Index>=0;--Index)
            {
                auto Entry=(*History)[Index]->AsObject(); int64 Tick=0;
                if (!Entry || !Integer(Entry,TEXT("world_tick"),Tick)) { OutError=TEXT("Location time history is malformed."); return false; }
                if (Tick<=WorldTick)
                {
                    if (!Id(Entry,TEXT("reality_id"),OutRealityId) || !Id(Entry,TEXT("time_domain_id"),OutTimeDomainId))
                    { OutError=TEXT("Location time history contains invalid ownership."); return false; }
                    return true;
                }
            }
        }
        // Existing authored Worlds sometimes use their Reality as the root Location.
        FOGRealityNodeRecord Reality;
        if (!Store.TryReadRealityNode(Cursor,Found,Reality,OutError)) return false;
        if (Found && Reality.TimeDomainId.IsValid())
        { OutRealityId=Reality.RealityId; OutTimeDomainId=Reality.TimeDomainId; return true; }
        Cursor=Location.ParentLocationId;
    }
    OutError=TEXT("The physical Location has no authored Reality and local-time ownership."); return false;
}

bool FOGRealityGraphService::ResolveLocalDurationDeadline(const FOGEntityId& LocationId,int64 StartWorldTick,
    FName DurationKind,int32 DurationCount,bool bStrictlyMoreThan,const FOGCalendarElapsedResolver& CalendarResolver,
    int64& OutDeadline,FString& OutError) const
{
    OutDeadline=0;
    if (StartWorldTick<0 || DurationCount<=0) { OutError=TEXT("A local deadline requires positive authored calendar duration."); return false; }
    FOGEntityId Reality,TimeDomain;
    if (!ResolveLocationRealityTime(LocationId,StartWorldTick,Reality,TimeDomain,OutError)) return false;
    FOGWorldTimeService Time(Store); const auto Resolver=FOGStrategicRuleExecution::CalendarResolver(CalendarResolver);
    int64 Low=StartWorldTick,High=StartWorldTick,Step=1; bool Elapsed=false;
    while (!Elapsed)
    {
        if (High==MAX_int64) { OutError=TEXT("Local calendar duration has no representable canonical deadline."); return false; }
        High=Step>MAX_int64-High?MAX_int64:High+Step;
        if (!Time.HasCalendarDuration(TimeDomain,StartWorldTick,High,DurationKind,DurationCount,
            bStrictlyMoreThan,Resolver,Elapsed,OutError)) return false;
        if (!Elapsed) { Low=High; Step=Step>MAX_int64/2?MAX_int64:Step*2; }
    }
    while (High-Low>1)
    {
        const int64 Middle=Low+(High-Low)/2;
        if (!Time.HasCalendarDuration(TimeDomain,StartWorldTick,Middle,DurationKind,DurationCount,
            bStrictlyMoreThan,Resolver,Elapsed,OutError)) return false;
        if (Elapsed) High=Middle; else Low=Middle;
    }
    OutDeadline=High; return true;
}

bool FOGRealityGraphService::AdmitTerritorialGeography(const FOGContentId& DefinitionId,int64 WorldTick,FString& OutError)
{
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Definition=Library?Cast<UOGTerritorialGeographyDefinition>(Library->Resolve(UOGTerritorialGeographyDefinition::SystemId(),DefinitionId)):nullptr;
    if (!Definition || !Definition->ValidateDefinition(OutError))
    { if (OutError.IsEmpty()) OutError=TEXT("Territorial geography is not installed."); return false; }
    FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    TSharedPtr<FJsonObject> DefinitionProvenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,nullptr,DefinitionProvenance,OutError)) return false;
    const FOGEntityId ReceiptId=StableId(TEXT("geography_admission"),DefinitionId.ToString()+Write(DefinitionProvenance)+Definition->GeometryJson);
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("definition_id"),DefinitionId.ToString());
    Payload->SetObjectField(TEXT("definition_provenance"),DefinitionProvenance);
    Payload->SetStringField(TEXT("source"),Definition->OriginalSourceReference);
    bool Replayed=false;
    if (!Receipt(Store,ReceiptId,TEXT("territory.geography_admitted"),ReceiptId,WorldTick,Payload,Replayed,OutError)) return false;
    if (Replayed) return Transaction.Commit();
    if (!Emit(Store,ReceiptId,TEXT("territory.geography_admitted"),ReceiptId,WorldTick,Payload,{},OutError)) return false;
    TArray<int32> Pending;
    for (int32 Index=0;Index<Definition->Locations.Num();++Index) Pending.Add(Index);
    while (!Pending.IsEmpty())
    {
        bool Progress=false;
        for (int32 I=Pending.Num()-1;I>=0;--I)
        {
            const auto& Authored=Definition->Locations[Pending[I]];
            bool Found=false; FOGLocationRecord Existing;
            if (Authored.Location.ParentLocationId.IsValid())
            {
                if (!Store.TryReadLocation(Authored.Location.ParentLocationId,Found,Existing,OutError)) return false;
                if (!Found) continue;
            }
            if (!Store.TryReadLocation(Authored.Location.LocationId,Found,Existing,OutError)) return false;
            if (!Found && !Store.UpsertLocation(Authored.Location,WorldTick,OutError)) return false;
            if (!BindLocationRealityTime(Authored.Location.LocationId,Authored.RealityId,Authored.TimeDomainId,ReceiptId,WorldTick,OutError)) return false;
            Pending.RemoveAt(I); Progress=true;
        }
        if (!Progress) { OutError=TEXT("Authored geography has unresolved or cyclic Location parents."); return false; }
    }
    for (const auto& Authored:Definition->Territories)
    {
        bool Found=false; FOGTerritoryRecord Existing;
        if (!Store.TryReadTerritory(Authored.TerritoryId,Found,Existing,OutError)) return false;
        if (!Found)
        {
            auto Neutral=Authored; Neutral.RulerId={}; Neutral.bMainTerritory=false; Neutral.ControlState=TEXT("neutral");
            if (!Store.UpsertTerritory(Neutral,WorldTick,OutError)) return false;
        }
    }
    for (const auto& Membership:Definition->Memberships)
        if (!Store.UpsertLocationTerritory(Membership,OutError,WorldTick)) return false;
    TSharedPtr<FJsonObject> Geometry;
    if (!Read(Definition->GeometryJson,Geometry,OutError)) return false;
    for (const auto& Pair:Geometry->Values)
    {
        FOGEntityId Territory; if (!FGuid::Parse(Pair.Key,Territory.Value) || !Pair.Value->AsObject())
        { OutError=TEXT("Geographical metadata must be keyed by canonical Territory identity."); return false; }
        if (!Save(Store,StableId(TEXT("territory_geometry"),Territory.ToString()),TEXT("territory_geometry"),WorldTick,Pair.Value->AsObject(),OutError)) return false;
    }
    return Transaction.Commit();
}

bool FOGRealityGraphService::ApplyGeographyOutcome(const FOGEntityId& SourceEventId,int32 OutcomeOrdinal,
    int64 WorldTick,FString& OutError)
{
    FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    FOGWorldEvent Source;
    if (!Provenance(Store,SourceEventId,WorldTick,Source,OutError)) return false;
    if (!GeographyProducer(Source.EventType))
    { OutError=TEXT("Geographical consequences require an actual applied gameplay receipt."); return false; }
    TSharedPtr<FJsonObject> SourceJson;
    if (!Read(Source.PayloadJson,SourceJson,OutError)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Outcomes=nullptr;
    if (!SourceJson->TryGetArrayField(TEXT("geography_outcomes"),Outcomes) || !Outcomes->IsValidIndex(OutcomeOrdinal))
    { OutError=TEXT("Resolved event contains no requested geographical consequence."); return false; }
    auto Outcome=(*Outcomes)[OutcomeOrdinal]->AsObject(); FOGEntityId TerritoryId;
    if (!Outcome || !Id(Outcome,TEXT("territory_id"),TerritoryId)) { OutError=TEXT("Invalid geographical consequence."); return false; }
    const FOGEntityId Request=StableId(TEXT("geography_outcome"),SourceEventId.ToString()+TEXT(":")+FString::FromInt(OutcomeOrdinal));
    bool Replayed=false;
    if (!Receipt(Store,Request,TEXT("territory.geography_changed"),TerritoryId,WorldTick,Outcome,Replayed,OutError)) return false;
    if (Replayed) return Transaction.Commit();
    bool Found=false; FOGTerritoryRecord Territory;
    if (!Store.TryReadTerritory(TerritoryId,Found,Territory,OutError)) return false;
    if (Source.EventType==TEXT("civilization.settlement_admitted") &&
        (!Found || OutcomeOrdinal!=0 || Outcomes->Num()!=1 ||
         !OGSettlementCharter::ValidateGeography(Store,Source,SourceJson,Outcome,TerritoryId,WorldTick,OutError)))
    { if (OutError.IsEmpty()) OutError=TEXT("A settlement may join only its already established Territory."); return false; }
    if (!Found)
    {
        Territory.TerritoryId=TerritoryId; Territory.ControlState=TEXT("neutral");
        if (!Id(Outcome,TEXT("root_location_id"),Territory.RootLocationId) || !Store.UpsertTerritory(Territory,WorldTick,OutError))
        { if (OutError.IsEmpty()) OutError=TEXT("A divided or consolidated Territory needs an existing physical root."); return false; }
    }
    const TArray<TSharedPtr<FJsonValue>>* Memberships=nullptr;
    if (Outcome->TryGetArrayField(TEXT("memberships"),Memberships))
        for (const auto& Value:*Memberships)
        {
            auto Row=Value->AsObject(); FOGLocationTerritoryRecord Membership; int64 Coverage=0; FString Relation;
            if (!Row || !Id(Row,TEXT("location_id"),Membership.LocationId) || !Integer(Row,TEXT("coverage_bps"),Coverage) ||
                Coverage<0 || Coverage>10000 || !Row->TryGetStringField(TEXT("relation"),Relation))
            { OutError=TEXT("Geographical consequence has invalid spatial coverage."); return false; }
            Membership.TerritoryId=TerritoryId; Membership.CoverageBps=static_cast<int32>(Coverage); Membership.RelationKind=FName(*Relation);
            if (!Store.UpsertLocationTerritory(Membership,OutError,WorldTick)) return false;
        }
    const TSharedPtr<FJsonObject>* Geometry=nullptr;
    if (Outcome->TryGetObjectField(TEXT("geometry"),Geometry) &&
        !Save(Store,StableId(TEXT("territory_geometry"),TerritoryId.ToString()),TEXT("territory_geometry"),WorldTick,*Geometry,OutError)) return false;
    if (!Emit(Store,Request,TEXT("territory.geography_changed"),TerritoryId,WorldTick,Outcome,{SourceEventId},OutError)) return false;
    return Transaction.Commit();
}
