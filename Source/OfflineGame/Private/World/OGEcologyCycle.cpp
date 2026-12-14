#include "World/OGEcologyCycle.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGEcologyMovement.h"
#include "World/OGEcologyResponse.h"
#include "World/OGStrategicRuleExecution.h"
#include "OGMilitaryLogisticsInternal.h"
#include "OGSovereigntyJson.h"

namespace OGEcologyCycle
{
using namespace OGMilitaryLogistics;

bool HabitatAt(IOGWorldStore& Store,const FOGEcologySourceState& Source,int64 At,FHabitat& Out,FString& Error)
{
    Out={}; bool Found=false; FOGLocationRecord Site,Region; FOGEntityId Domain;
    if (!Source.IsQuantified() || !Source.RequirePopulationStateAt(At,Error) ||
        !Store.TryReadLocation(Source.Location,Found,Site,Error) || !Found || Site.CreatedWorldTick>At ||
        Site.LatestGeometryWorldTick>At || Site.ParentLocationId!=Source.PopulationParent ||
        !Store.TryReadLocation(Site.ParentLocationId,Found,Region,Error) || !Found ||
        Region.CreatedWorldTick>At || Region.LatestGeometryWorldTick>At ||
        !FOGRealityGraphService(Store).ResolveLocationRealityTime(Source.Location,At,Out.Reality,Domain,Error) ||
        !FOGWorldSurfaceService::ReadSupportAt(Store,Source.Location,At,Out.Ground,Error) ||
        !OGWorldCatchment::ReadSite(Store,Source.Location,At,Out.Environment,Error))
    { if (Error.IsEmpty()) Error=TEXT("A population cannot use an absent, changed or future habitat."); return false; }
    Out.Parent=Site.ParentLocationId; Out.Territory=Site.TerritoryId;
    Out.Accessible=Site.bPhysicallyAccessible && Region.bPhysicallyAccessible && Out.Ground.CanRealize();
    return true;
}

bool ReadTerms(IOGWorldStore& Store,const FOGEcologySourceState& Source,int64 At,
    FOGEcologyPopulation& Profile,UOGEcologyHarvestDefinition*& Rule,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get(); Rule=Library?Cast<UOGEcologyHarvestDefinition>(
        Library->Resolve(UOGEcologyHarvestDefinition::SystemId(),Source.HarvestRule)):nullptr;
    FOGEntityId Bound; FString Original,Channel; bool Found=false; TSharedPtr<FJsonObject> Site;
    const TSharedPtr<FJsonObject> *Terms=nullptr,*Properties=nullptr,*Initial=nullptr;
    if (!Source.IsQuantified() || !Rule || !Rule->ValidateDefinition(Error) ||
        !Source.Payload->TryGetStringField(TEXT("original_source_id"),Original) ||
        !Rule->ReadExactSite(Store,Original,At,Bound,Error) || Bound!=Source.Location ||
        !OGSovereigntyJson::Load(Store,OGSovereigntyJson::StableId(TEXT("constructed_site"),Bound.ToString()),
            TEXT("constructed_site"),Found,Site,Error) || !Found ||
        Id(Site,TEXT("receipt_id"))!=Id(Source.Payload,TEXT("initial_population_cause_id")) ||
        !Site->TryGetObjectField(TEXT("properties"),Properties) || !Properties || !*Properties ||
        !(*Properties)->TryGetObjectField(TEXT("population_v1"),Initial) || !Initial || !*Initial ||
        !Source.Payload->TryGetObjectField(TEXT("population_v1"),Terms) || !Terms || !*Terms ||
        Json(*Initial)!=Json(*Terms) || !FOGEcologyPopulation::Parse(*Terms,Profile,Error) ||
        (Profile.Channel.IsValid() && (!Source.NetworkRoot.IsValid() ||
            !Source.Payload->TryGetStringField(TEXT("population_channel_id"),Channel) || Channel!=Profile.Channel.ToString())) ||
        (Profile.Recruitment>0 && !Rule->bAllowReproduction) || (Profile.Channel.IsValid() && !Rule->bAllowMigration))
    { if (Error.IsEmpty()) Error=TEXT("Ecological activity requires the original installed population and its construction terms."); return false; }
    return true;
}

namespace
{
bool Arm(IOGWorldStore& Store,const FOGEcologySourceState& Source,const FOGEcologyPopulation& Profile,
    const FHabitat& Habitat,const TSharedPtr<FJsonObject>& State,int64 At,int64& Due,
    FOGOptionalPackageHost* Host,FString& Error)
{
    if (!Deadline(Store,Source.Location,At,Profile.Interval,true,Due,Error)) return false;
    State->SetStringField(TEXT("status"),TEXT("occupied_cycle"));
    PutTick(State,TEXT("timer_start_tick"),At); PutTick(State,TEXT("timer_duration_ticks"),Profile.Interval);
    PutTick(State,TEXT("next_due_tick"),Due); PutTick(State,TEXT("occupation_epoch_exact"),Source.OccupationEpoch);
    PutTick(State,TEXT("source_population_revision_exact"),Source.PopulationRevision);
    Put(State,TEXT("habitat_support_epoch"),Habitat.Ground.SupportEpoch);
    Put(State,TEXT("habitat_environment_epoch"),Habitat.Environment.Epoch);
    State->SetBoolField(TEXT("suitable_at_start"),Habitat.Suitable());
    const auto Current=OGSovereigntyJson::Child(State,TEXT("population_cycle_v1"));
    const auto Cause=Id(State,TEXT("cause_event_id"));
    return FOGEcologyResponse::Enroll(Store,Source,Profile,Habitat,Cause,Current,At,Host,Error) &&
        OGEcologyMovement::Enroll(Store,Source,Profile,Habitat,Cause,Current,At,Host,Error);
}

FOGStrategicRuleContext ContextAt(const FOGEcologySourceState& S,const FHabitat& H,
    const FOGEntityId& Cause,int64 At,FOGOptionalPackageHost* Host)
{
    FOGStrategicRuleContext Context; Context.ActorId=S.Id; Context.SubjectId=S.Id; Context.LocationId=S.Location;
    Context.TerritoryId=H.Territory; Context.WorldTick=At; Context.PackageHost=Host;
    Context.Bindings.Add(TEXT("source"),S.Id); Context.Bindings.Add(TEXT("cause"),Cause);
    Context.Bindings.Add(TEXT("habitat_location"),H.Parent); Context.Bindings.Add(TEXT("reality"),H.Reality);
    Context.Facts=MakeShared<FJsonObject>(); Context.Evidence=MakeShared<FJsonObject>();
    Context.Facts->SetObjectField(TEXT("source_state"),S.Payload);
    Context.Facts->SetBoolField(TEXT("habitat_accessible"),H.Accessible);
    Context.Facts->SetBoolField(TEXT("habitat_supported"),H.Ground.CanRealize());
    Context.Facts->SetBoolField(TEXT("habitat_suitable"),H.Suitable());
    if (H.Environment.Facts) Context.Facts->SetObjectField(TEXT("habitat_terrain"),H.Environment.Facts);
    return Context;
}

// Foraging effort belongs to the source. Retain the last visited key even
// when satiated before the end of the page; no region-wide donor search.
bool Feed(IOGWorldStore& Store,const FOGEcologySourceState& Predator,const FHabitat& Habitat,
    const FOGEcologyFoodLink& Food,const FOGEntityId& Cause,int64 At,FOGOptionalPackageHost* Host,
    const TSharedPtr<FJsonObject>& Cursors,int64 Limit,int64& Energy,TArray<FOGEntityId>& Receipts,FString& Error)
{
    if (Energy>=Limit || !Habitat.Accessible) return true;
    const auto Key=Food.Rule.ToString(); const auto After=Id(Cursors,*Key); FOGEntityId Next;
    TArray<TPair<FOGEntityId,FString>> Page;
    if (!Store.ListPopulationSitesPage(Habitat.Parent,Food.Rule,{},Predator.Id,After,Food.Sites,Page,Next,Error)) return false;
    int64 Remaining=Food.Units; FOGEntityId Visited;
    for (const auto& Row:Page)
    {
        if (Energy>=Limit || Remaining==0) break;
        Visited=Row.Key;
        FOGEcologySourceState Prey;
        if (!Prey.Read(Store,Row.Value,Error) || !Prey.bReadFound || Prey.Id!=Row.Key || Prey.Id==Predator.Id ||
            Prey.HarvestRule!=Food.Rule || Prey.PopulationParent!=Habitat.Parent || !Prey.RequirePopulationStateAt(At,Error))
        { if (Error.IsEmpty()) Error=TEXT("A food source no longer matches its admitted habitat member."); return false; }
        if (Prey.Count<=Food.Protected) continue;
        FHabitat Here; FOGEcologyPopulation Terms; UOGEcologyHarvestDefinition* Rule=nullptr;
        if (!ReadTerms(Store,Prey,At,Terms,Rule,Error) || !HabitatAt(Store,Prey,At,Here,Error)) return false;
        if (!Here.Accessible || Here.Reality!=Habitat.Reality) continue;
        auto Context=ContextAt(Predator,Habitat,Cause,At,Host);
        Context.TargetId=Prey.Id; Context.LocationId=Habitat.Parent;
        Context.Bindings.Add(TEXT("prey"),Prey.Id); Context.Bindings.Add(TEXT("predator"),Predator.Id);
        Context.Bindings.Add(TEXT("prey_location"),Prey.Location); Context.Bindings.Add(TEXT("predator_location"),Predator.Location);
        Context.Facts->SetObjectField(TEXT("predator_state"),Predator.Payload); Context.Facts->SetObjectField(TEXT("prey_state"),Prey.Payload);
        Context.Facts->SetStringField(TEXT("habitat_scope"),TEXT("shared_parent"));
        PutTick(Context.Facts,TEXT("available_energy_exact"),Energy);
        bool Eligible=false;
        if (!Condition(Store,Food.Requirements,Context,Eligible,Error)) return false;
        if (!Eligible) continue;
        const int64 Room=Limit-Energy;
        const int64 Units=FMath::Min(FMath::Min(Prey.Count-Food.Protected,Remaining),1+(Room-1)/Food.EnergyPerUnit);
        const int64 Assimilated=Units>Room/Food.EnergyPerUnit ? Room : Units*Food.EnergyPerUnit;
        const int64 Before=Prey.Count,Reserve=Prey.Energy;
        auto Payload=MakeShared<FJsonObject>();
        Payload->SetStringField(TEXT("source_id"),Row.Value); Put(Payload,TEXT("source_entity_id"),Prey.Id);
        Payload->SetStringField(TEXT("harvest_rule_id"),Food.Rule.ToString());
        Put(Payload,TEXT("source_event_id"),Cause); Put(Payload,TEXT("cause_event_id"),Cause);
        Put(Payload,TEXT("predator_entity_id"),Predator.Id); Put(Payload,TEXT("predator_location_id"),Predator.Location);
        Payload->SetStringField(TEXT("predator_source_id"),Predator.Payload->GetStringField(TEXT("original_source_id")));
        PutTick(Payload,TEXT("predator_population_revision_exact"),Predator.PopulationRevision);
        PutTick(Payload,TEXT("source_population_revision_before"),Prey.PopulationRevision);
        PutTick(Payload,TEXT("units_consumed_exact"),Units); PutTick(Payload,TEXT("energy_assimilated_exact"),Assimilated);
        Put(Payload,TEXT("habitat_location_id"),Habitat.Parent);
        Payload->SetStringField(TEXT("habitat_scope"),TEXT("shared_parent"));
        Payload->SetObjectField(TEXT("resolution_evidence"),Context.Evidence);
        if (!Prey.SetPopulation(Store,Before-Units,Reserve-Prey.CarriedEnergy(Units),At,Error)) return false;
        Prey.DescribeChange(Payload,Before,Reserve);
        FOGWorldEvent Event; Event.EventId=FOGEntityId::NewId(); Event.PrimaryEntity=Prey.Id; Event.WorldTick=At;
        Event.EventType=TEXT("ecology.source_predated"); Event.RelatedEntities={Prey.Id,Prey.Location,Predator.Id,Predator.Location,Habitat.Parent,Cause};
        // A regional population transaction is not an observed physical hit
        // or a player's discovery, Chronicle report, inventory grant or kill.
        Event.bChronicleEligible=false; Event.PayloadJson=Json(Payload);
        if (!Store.AppendWorldEvent(Event,Error)) return false;
        Receipts.Add(Event.EventId); Energy+=Assimilated; Remaining-=Units;
    }
    if (!Page.IsEmpty() && Visited!=Page.Last().Key) Next=Visited;
    Put(Cursors,*Key,Next);
    return true;
}
}

bool Observe(IOGWorldStore& Store,const FOGEntityId& Runtime,const FOGEcologySourceState& Source,
    const FOGWorldEvent& Receipt,int64 At,FOGOptionalPackageHost* Host,FString& Error)
{
    if (!Source.IsQuantified() || Source.bRemoved) return true;
    TSharedPtr<FJsonObject> State; bool Found=false; int64 Created=At,Sequence=0;
    if (!OGSovereigntyJson::Load(Store,Runtime,TEXT("ecology_recovery"),Found,State,Error)) return false;
    if (Found)
    {
        int64 Updated=0;
        if (!Tick(State,TEXT("created_tick"),Created,Error) || !Tick(State,TEXT("sequence"),Sequence,Error) ||
            !Tick(State,TEXT("updated_tick"),Updated,Error) || Id(State,TEXT("source_entity_id"))!=Source.Id ||
            Updated>At || Created<0 || Created>Updated || Sequence<0)
        { if (Error.IsEmpty()) Error=TEXT("Ecological scheduling lost the original site's history."); return false; }
        if (State->HasField(TEXT("population_cycle_v1")))
        {
            int64 Epoch=0;
            if (!Tick(State,TEXT("occupation_epoch_exact"),Epoch,Error)) return false;
            // Partial harvest or a second observer must not postpone upkeep.
            if (Epoch==Source.OccupationEpoch && (State->GetStringField(TEXT("status"))==TEXT("occupied_cycle") ||
                Id(State,TEXT("last_cycle_receipt_id"))==Receipt.EventId || Id(State,TEXT("cause_event_id"))==Receipt.EventId)) return true;
        }
    }
    if (Sequence==MAX_int64) { Error=TEXT("Population history exhausted its exact phase identity."); return false; }
    FOGEcologyPopulation Terms; UOGEcologyHarvestDefinition* Rule=nullptr; FHabitat Habitat;
    TSharedPtr<FJsonObject> Provenance;
    if (!ReadTerms(Store,Source,At,Terms,Rule,Error) || !HabitatAt(Store,Source,At,Habitat,Error) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,Error)) return false;
    State=MakeShared<FJsonObject>(); State->SetStringField(TEXT("schema"),TEXT("ecology_recovery.v1"));
    State->SetObjectField(TEXT("population_cycle_v1"),MakeShared<FJsonObject>());
    State->SetObjectField(TEXT("provenance"),Provenance); Put(State,TEXT("source_entity_id"),Source.Id);
    State->SetStringField(TEXT("original_source_id"),Source.Payload->GetStringField(TEXT("original_source_id")));
    State->SetStringField(TEXT("harvest_rule_id"),Rule->DefinitionId.ToString());
    Put(State,TEXT("owner_id"),Source.Id); Put(State,TEXT("location_id"),Source.Location);
    Put(State,TEXT("cause_event_id"),Receipt.EventId); PutTick(State,TEXT("created_tick"),Created);
    PutTick(State,TEXT("sequence"),Sequence+1);
    int64 Due=-1;
    return Arm(Store,Source,Terms,Habitat,State,At,Due,Host,Error) &&
        Write(Store,Runtime,TEXT("ecology_recovery"),State,Created,At,Error);
}

bool Advance(IOGWorldStore& Store,const FOGEntityId& Runtime,const TSharedPtr<FJsonObject>& State,
    int64 Created,int64 At,int64& OutDue,FString& Outcome,FOGOptionalPackageHost* Host,FString& Error)
{
    int64 Sequence=0,Updated=0,Due=-1,Epoch=0,Start=0,Interval=0;
    FString Original,Status; bool WasSuitable=false;
    const TSharedPtr<FJsonObject>* Cycle=nullptr;
    if (!State->TryGetObjectField(TEXT("population_cycle_v1"),Cycle) || !Cycle || !*Cycle ||
        !State->TryGetStringField(TEXT("original_source_id"),Original) || !State->TryGetStringField(TEXT("status"),Status) ||
        !Tick(State,TEXT("sequence"),Sequence,Error) || !Tick(State,TEXT("next_due_tick"),Due,Error) ||
        !Tick(State,TEXT("updated_tick"),Updated,Error) || !Tick(State,TEXT("occupation_epoch_exact"),Epoch,Error) ||
        !Tick(State,TEXT("timer_start_tick"),Start,Error) || !Tick(State,TEXT("timer_duration_ticks"),Interval,Error) ||
        !State->TryGetBoolField(TEXT("suitable_at_start"),WasSuitable) || Start<Created || Updated>At ||
        Sequence<0 || Sequence==MAX_int64)
    { if (Error.IsEmpty()) Error=TEXT("An occupied population has invalid canonical phase evidence."); return false; }
    if (Status!=TEXT("occupied_cycle") || Due<0 || At<Due) { OutDue=Due; return true; }
    FOGEcologySourceState S;
    if (!S.Read(Store,Original,Error) || !S.IsQuantified() || !S.RequirePopulationStateAt(At,Error) ||
        S.Id!=Id(State,TEXT("source_entity_id")) || S.Location!=Id(State,TEXT("location_id")) ||
        S.HarvestRule.ToString()!=State->GetStringField(TEXT("harvest_rule_id")))
    { if (Error.IsEmpty()) Error=TEXT("Population cycle has lost its exact source."); return false; }
    if (S.bRemoved || Epoch!=S.OccupationEpoch)
    {
        State->SetStringField(TEXT("status"),TEXT("superseded")); PutTick(State,TEXT("next_due_tick"),-1);
        PutTick(State,TEXT("sequence"),Sequence+1);
        return Write(Store,Runtime,TEXT("ecology_recovery"),State,Created,At,Error);
    }
    FOGEcologyPopulation P; UOGEcologyHarvestDefinition* Rule=nullptr; FHabitat H;
    TSharedPtr<FJsonObject> Provenance; const TSharedPtr<FJsonObject>* Saved=nullptr;
    if (!ReadTerms(Store,S,At,P,Rule,Error) || !HabitatAt(Store,S,At,H,Error) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,Error) ||
        !State->TryGetObjectField(TEXT("provenance"),Saved) || !Saved || !*Saved ||
        Json(Provenance)!=Json(*Saved) || Interval!=P.Interval)
    { if (Error.IsEmpty()) Error=TEXT("The retained population needs its originally admitted source."); return false; }
    int64 Actual=-1;
    if (!Deadline(Store,S.Location,Start,Interval,true,Actual,Error)) return false;
    if (Actual<0 || Actual>At)
    {
        OutDue=Actual; PutTick(State,TEXT("next_due_tick"),Actual); PutTick(State,TEXT("sequence"),Sequence+1);
        return Write(Store,Runtime,TEXT("ecology_recovery"),State,Created,At,Error);
    }
    const auto Cause=Id(State,TEXT("cause_event_id"));
    FOGEcologyResponse Response;
    if (!FOGEcologyResponse::Read(Store,S,P,H,At,Host,Response,Error)) return false;
    const bool Sustained=((WasSuitable && H.Suitable()) || Response.Stage.IsValid()) &&
        H.Ground.SupportEpoch==Id(State,TEXT("habitat_support_epoch")) &&
        H.Environment.Epoch==Id(State,TEXT("habitat_environment_epoch"));
    const int64 Capacity=Response.Capacity;
    const int64 Before=S.Count,Reserve=S.Energy;
    const auto Current=*Cycle;
    int64 Arrived=0,Held=0;
    if (!OGEcologyMovement::Newcomers(Current,S,Arrived,Held,Error)) return false;
    Current->RemoveField(TEXT("recent_arrivals_exact")); Current->RemoveField(TEXT("recent_arrival_energy_exact"));
    const int64 Residents=Before-Arrived,Room=FMath::Max<int64>(0,Capacity-Arrived);
    const int64 Supply=Sustained && Residents?FMath::Min(Response.Supply,P.EnergyCapacity-Reserve):0;
    int64 Energy=Reserve-Held+Supply;
    auto Cursors=OGSovereigntyJson::Child(Current,TEXT("food_cursors"));
    TArray<FOGEntityId> Consumed;
    if (Residents) for (const auto& Link:P.Food)
        if (!Feed(Store,S,H,Link,Cause,At,Host,Cursors,P.EnergyCapacity-Held,Energy,Consumed,Error)) return false;
    const int64 Fed=FMath::Min(Residents,Energy/Response.Maintenance);
    const int64 Upkeep=Fed*Response.Maintenance;
    Energy-=Upkeep;
    OGEcologyMovement::FArrival Moved;
    if (Arrived) Current->RemoveField(TEXT("migration_plan_v1"));
    if (!OGEcologyMovement::Advance(Store,S,P,H,Cause,Current,Fed,Energy,At,Moved,Host,Error)) return false;
    Energy-=Moved.Energy;
    const int64 Remaining=Residents-Moved.Count;
    const int64 Loss=FMath::Min(P.MaximumDecline,Remaining-FMath::Min(Room,Fed-Moved.Count));
    int64 Alive=Remaining-Loss,Born=0;
    const int64 Dissipated=Alive?0:Energy;
    if (!Alive) Energy=0;
    if (!Response.Close(Store,S,P,H,Cause,Current,Start,At,Alive,FMath::Min(Alive,Fed-Moved.Count),Energy,Host,Error)) return false;
    auto Context=ContextAt(S,H,Cause,At,Host);
    if (Response.Stage.IsValid()) Context.Facts->SetStringField(TEXT("habitat_response_id"),Response.Stage.ToString());
    PutTick(Context.Facts,TEXT("survivors_exact"),Alive); PutTick(Context.Facts,TEXT("available_energy_exact"),Energy);
    PutTick(Context.Facts,TEXT("effective_capacity_exact"),Capacity);
    if (Sustained && Loss==0 && !Moved.Count && Alive<Room && Response.Recruit && P.Recruitment>0 && Alive>=P.Breeders && Energy>=P.BirthEnergy)
    {
        bool Allowed=false;
        if (!Condition(Store,P.BirthRequirements,Context,Allowed,Error)) return false;
        if (Allowed)
        {
            Born=FMath::Min(FMath::Min(P.Recruitment,Room-Alive),Energy/P.BirthEnergy);
            Energy-=Born*P.BirthEnergy; Alive+=Born;
        }
    }
    Alive+=Arrived; Energy+=Held;
    bool Changed=false;
    const auto PriorRevision=S.PopulationRevision;
    if (!Response.Commit(Store,S,Alive,Energy,At,Changed,Error)) return false;
    if (!OGEcologyMovement::Publish(Store,S,Runtime,Cause,Before,Reserve,PriorRevision,At,Moved,Error)) return false;
    // The party was fed first. In a declining habitat let it keep making
    // progress if those same fed adults survived; births do not count as
    // substitutes. Any later outside removal still changes the revision.
    if (Current->HasField(TEXT("migration_plan_v1")))
    {
        const auto Plan=OGSovereigntyJson::Child(Current,TEXT("migration_plan_v1"));
        int64 Units=0;
        if (!Tick(Plan,TEXT("units_exact"),Units,Error)) return false;
        if (Remaining-Loss-P.Retain<Units) Current->RemoveField(TEXT("migration_plan_v1"));
        else PutTick(Plan,TEXT("origin_revision"),S.PopulationRevision);
    }
    const bool Effects=Changed || !Consumed.IsEmpty();
    auto Report=MakeShared<FJsonObject>(); Report->SetBoolField(TEXT("effects_applied"),Effects);
    if (Effects)
    {
        auto Pld=MakeShared<FJsonObject>(); Put(Pld,TEXT("source_event_id"),Cause);
        Put(Pld,TEXT("source_entity_id"),S.Id); Pld->SetStringField(TEXT("source_id"),Original);
        Pld->SetStringField(TEXT("harvest_rule_id"),S.HarvestRule.ToString());
        PutTick(Pld,TEXT("source_population_revision_before"),PriorRevision);
        S.DescribeChange(Pld,Before,Reserve);
        PutTick(Pld,TEXT("habitat_supply_exact"),Supply); PutTick(Pld,TEXT("maintenance_exact"),Upkeep);
        PutTick(Pld,TEXT("recent_arrivals_exact"),Arrived); PutTick(Pld,TEXT("recent_arrival_energy_exact"),Held);
        PutTick(Pld,TEXT("migrants_exact"),Moved.Count); PutTick(Pld,TEXT("moving_energy_exact"),Moved.Energy);
        PutTick(Pld,TEXT("dissipated_energy_exact"),Dissipated);
        if (Moved.Receipt.IsValid()) Put(Pld,TEXT("movement_receipt_id"),Moved.Receipt);
        PutTick(Pld,TEXT("decline_exact"),Loss); PutTick(Pld,TEXT("births_exact"),Born);
        PutTick(Pld,TEXT("birth_cost_exact"),Born*P.BirthEnergy); PutTick(Pld,TEXT("effective_capacity_exact"),Capacity);
        PutTick(Pld,TEXT("cycle_start_world_tick"),Start); PutIds(Pld,TEXT("food_receipts"),Consumed);
        Pld->SetObjectField(TEXT("resolution_evidence"),Context.Evidence);
        FOGWorldEvent Event; Response.Describe(Pld,Event);
        if (!Event.EventId.IsValid()) Event.EventId=FOGEntityId::NewId();
        Event.EventType=TEXT("ecology.population_changed");
        Event.WorldTick=At; Event.PrimaryEntity=S.Id; Event.RelatedEntities={S.Id,S.Location,H.Parent,Runtime,Cause};
        Event.bChronicleEligible=false; Event.PayloadJson=Json(Pld);
        if (!Store.AppendWorldEvent(Event,Error)) return false;
        Put(State,TEXT("last_cycle_receipt_id"),Event.EventId); Put(Report,TEXT("population_receipt_id"),Event.EventId);
    }
    // At a closed equilibrium there is no need to tick every inactive
    // region. An actual harvest, external predation, habitat change or
    // reintroduction restarts an interval through the same receipt observer.
    const bool Resting=!Changed && Sustained && S.Count==P.Capacity && P.Food.IsEmpty() &&
        !P.Channel.IsValid() && P.Responses.IsEmpty();
    if (!Alive || Resting)
    {
        State->SetStringField(TEXT("status"),Alive?TEXT("resting_population"):TEXT("vacant"));
        PutTick(State,TEXT("next_due_tick"),-1); OutDue=-1;
    }
    else if (!Arm(Store,S,P,H,State,At,OutDue,Host,Error)) return false;
    PutTick(State,TEXT("sequence"),Sequence+1); State->SetBoolField(TEXT("effects_applied"),Effects);
    if (!Write(Store,Runtime,TEXT("ecology_recovery"),State,Created,At,Error)) return false;
    Outcome=Json(Report); return true;
}
}
