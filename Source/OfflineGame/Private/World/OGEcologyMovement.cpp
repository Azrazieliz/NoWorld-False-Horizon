#include "World/OGEcologyMovement.h"
#include "World/OGEcologyResponse.h"
#include "World/OGEcologyHarvest.h"
#include "OGMilitaryLogisticsInternal.h"
#include "OGSovereigntyJson.h"

namespace OGEcologyMovement
{
using namespace OGMilitaryLogistics;
using OGEcologyCycle::FHabitat;

namespace
{
struct FCorridor
{
    TArray<FOGLocationRecord> Path;
    TSharedPtr<FJsonObject> Witness,Tests;
    FOGEcologySourceState Destination;
    int64 Count=0;
};

// Both sites must point to the same *actual* ancestor at their individually
// selected depths. A matching channel label alone is never a route.
bool Ancestors(IOGWorldStore& Store,const FOGEcologySourceState& Source,int32 Depth,int64 At,
    TArray<FOGLocationRecord>& Out,FString& Error)
{
    auto Current=Source.Location; TSet<FOGEntityId> Seen;
    for (int32 Left=Depth;;--Left)
    {
        FOGLocationRecord Here; bool Found=false;
        if (!Current.IsValid() || Seen.Contains(Current) || !Store.TryReadLocation(Current,Found,Here,Error) ||
            !Found || Here.LocationId!=Current || Here.CreatedWorldTick>At || Here.LatestGeometryWorldTick>At ||
            (Left==0 && Current!=Source.NetworkRoot))
        { if (Error.IsEmpty()) Error=TEXT("A migration channel no longer joins its exact admitted geography."); return false; }
        Seen.Add(Current); Out.Add(Here);
        if (!Left) return true;
        Current=Here.ParentLocationId;
    }
}

bool Trace(IOGWorldStore& Store,const FOGEcologySourceState& Source,const FOGEcologyPopulation& Terms,
    const FOGEcologyPopulation& Inbound,const FOGEntityId& Reality,int64 At,FCorridor& Out,FString& Error)
{
    TArray<FOGLocationRecord> Back;
    if (!Ancestors(Store,Source,Terms.AncestorDepth,At,Out.Path,Error) ||
        !Ancestors(Store,Out.Destination,Inbound.AncestorDepth,At,Back,Error)) return false;
    // Keep the lowest common ancestor once. Do not invent a detour via
    // the network root when these two sites already share a nearer region.
    while (Out.Path.Num()>1 && Back.Num()>1 &&
        Out.Path[Out.Path.Num()-2].LocationId==Back[Back.Num()-2].LocationId)
    {
        Out.Path.Pop(EAllowShrinking::No); Back.Pop(EAllowShrinking::No);
    }
    for (int32 I=Back.Num()-2;I>=0;--I) Out.Path.Add(Back[I]);
    if (Out.Path.Num()<2) return true;
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Place:Out.Path)
    {
        if (!Place.bPhysicallyAccessible || !Terms.TraversableKinds.Contains(Place.Kind) ||
            !Inbound.TraversableKinds.Contains(Place.Kind)) return true;
        FOGWorldSiteGround Ground; FOGSiteEnvironment Environment; FOGEntityId World,Domain;
        if (!FOGRealityGraphService(Store).ResolveLocationRealityTime(Place.LocationId,At,World,Domain,Error) ||
            !FOGWorldSurfaceService::ReadSupportAt(Store,Place.LocationId,At,Ground,Error) ||
            !OGWorldCatchment::ReadSite(Store,Place.LocationId,At,Environment,Error)) return false;
        if (World!=Reality || !Ground.CanRealize() || (!Environment.Suitable && Place.LocationId!=Source.Location)) return true;
        auto Row=MakeShared<FJsonObject>(); Put(Row,TEXT("location_id"),Place.LocationId);
        Put(Row,TEXT("parent_location_id"),Place.ParentLocationId); Row->SetStringField(TEXT("kind"),Place.Kind.ToString());
        Put(Row,TEXT("reality_id"),World); Put(Row,TEXT("time_domain_id"),Domain);
        Put(Row,TEXT("support_epoch_id"),Ground.SupportEpoch); Put(Row,TEXT("environment_epoch_id"),Environment.Epoch);
        PutTick(Row,TEXT("geometry_world_tick"),Place.LatestGeometryWorldTick);
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Out.Witness=MakeShared<FJsonObject>(); Out.Witness->SetArrayField(TEXT("locations"),Rows);
    Put(Out.Witness,TEXT("network_root_id"),Source.NetworkRoot);
    Out.Witness->SetStringField(TEXT("channel_id"),Terms.Channel.ToString());
    return true;
}

bool Assess(IOGWorldStore& Store,const FOGEcologySourceState& Source,const FOGEcologyPopulation& Terms,
    const FHabitat& Habitat,const FOGEntityId& Cause,const FString& Original,const FOGEntityId& Key,
    int64 At,int64 Requested,FOGOptionalPackageHost* Host,FCorridor& Out,FString& Error)
{
    Out={};
    if (!Habitat.Accessible || Source.Count<=Terms.Retain || !Terms.Channel.IsValid()) return true;
    auto& D=Out.Destination;
    if (!D.Read(Store,Original,Error) || !D.IsQuantified() || D.Id!=Key || D.Id==Source.Id ||
        D.HarvestRule!=Source.HarvestRule || D.NetworkRoot!=Source.NetworkRoot ||
        !D.RequirePopulationStateAt(At,Error))
    { if (Error.IsEmpty()) Error=TEXT("A migration site lost the exact source and population admitted to this channel."); return false; }
    if (D.Count>=D.Capacity || D.Location==Source.Location) return true;
    FOGEcologyPopulation Inbound; UOGEcologyHarvestDefinition* Rule=nullptr; FHabitat Destination;
    if (!OGEcologyCycle::ReadTerms(Store,D,At,Inbound,Rule,Error) ||
        !OGEcologyCycle::HabitatAt(Store,D,At,Destination,Error)) return false;
    if (!Destination.Accessible || !Destination.Suitable() || Destination.Reality!=Habitat.Reality ||
        Inbound.Channel!=Terms.Channel) return true;
    FOGEcologyResponse Sender,Receiver;
    if (!FOGEcologyResponse::Read(Store,Source,Terms,Habitat,At,Host,Sender,Error) ||
        !FOGEcologyResponse::Read(Store,D,Inbound,Destination,At,Host,Receiver,Error)) return false;
    // A receiving colony's locally learned tolerance is not a right of
    // entry for newcomers. The destination itself must remain suitable.
    if (D.Count>=Receiver.Capacity) return true;
    const int64 Space=Receiver.Capacity-D.Count;
    int64 Maximum=FMath::Min(FMath::Min(Source.Count-Terms.Retain,Terms.MovementLimit),Space);
    if (Sender.ExcessOnly) Maximum=FMath::Min(Maximum,FMath::Max<int64>(0,Source.Count-Sender.Capacity));
    if (!Maximum || Requested>Maximum) return true;
    if (!Trace(Store,Source,Terms,Inbound,Habitat.Reality,At,Out,Error)) return false;
    if (!Out.Witness) return true;
    if (Sender.Receipt.IsValid()) Put(Out.Witness,TEXT("origin_response_receipt"),Sender.Receipt);
    if (Receiver.Receipt.IsValid()) Put(Out.Witness,TEXT("destination_response_receipt"),Receiver.Receipt);

    const int64 Units=Requested?Requested:Maximum;
    FOGStrategicRuleContext C; C.WorldTick=At; C.PackageHost=Host;
    C.Bindings.Add(TEXT("source"),Source.Id); C.Bindings.Add(TEXT("destination"),D.Id);
    C.Bindings.Add(TEXT("origin_location"),Source.Location); C.Bindings.Add(TEXT("destination_location"),D.Location);
    C.Bindings.Add(TEXT("network_root"),Source.NetworkRoot); C.Bindings.Add(TEXT("cause"),Cause);
    C.Facts=MakeShared<FJsonObject>(); C.Facts->SetObjectField(TEXT("source_state"),Source.Payload);
    C.Facts->SetObjectField(TEXT("destination_state"),D.Payload);
    C.Facts->SetObjectField(TEXT("corridor"),Out.Witness);
    C.Facts->SetStringField(TEXT("travel_stage"),Requested?TEXT("passage"):TEXT("departure"));
    C.Facts->SetBoolField(TEXT("source_suitable"),Habitat.Suitable());
    const int64 Effective=Sender.Capacity;
    if (Sender.Stage.IsValid()) C.Facts->SetStringField(TEXT("source_response_id"),Sender.Stage.ToString());
    if (Receiver.Stage.IsValid()) C.Facts->SetStringField(TEXT("destination_response_id"),Receiver.Stage.ToString());
    C.Facts->SetBoolField(TEXT("source_over_capacity"),Source.Count>Effective);
    PutTick(C.Facts,TEXT("effective_capacity_exact"),Effective); PutTick(C.Facts,TEXT("migrants_exact"),Units);
    PutTick(C.Facts,TEXT("destination_space_exact"),Space);
    if (Habitat.Environment.Facts) C.Facts->SetObjectField(TEXT("source_terrain"),Habitat.Environment.Facts);
    if (Destination.Environment.Facts) C.Facts->SetObjectField(TEXT("destination_terrain"),Destination.Environment.Facts);
    C.ActorId=Source.Id; C.SubjectId=Source.Id; C.TargetId=D.Id;
    C.LocationId=Source.Location; C.TerritoryId=Habitat.Territory;
    C.Evidence=MakeShared<FJsonObject>(); bool Allowed=false;
    if (!Condition(Store,Terms.TravelRequirements,C,Allowed,Error)) return false;
    if (!Allowed) return true;
    Out.Tests=MakeShared<FJsonObject>(); Out.Tests->SetObjectField(TEXT("departure"),C.Evidence);
    C.ActorId=D.Id; C.SubjectId=D.Id; C.TargetId=Source.Id;
    C.LocationId=D.Location; C.TerritoryId=Destination.Territory;
    C.Evidence=MakeShared<FJsonObject>(); Allowed=false;
    if (!Condition(Store,Inbound.ArrivalRequirements,C,Allowed,Error)) return false;
    if (!Allowed) return true;
    Out.Tests->SetObjectField(TEXT("arrival"),C.Evidence); Out.Count=Units;
    return true;
}

bool ProtectArrival(IOGWorldStore& Store,const FArrival& A,int64 At,FString& Error)
{
    const auto& D=A.Destination;
    if (!D.Count) return true; // Reoccupation gets a fresh full interval.
    const auto Runtime=OGSovereigntyJson::StableId(TEXT("ecology_recovery"),D.Id.ToString());
    bool Found=false; TSharedPtr<FJsonObject> State;
    if (!OGSovereigntyJson::Load(Store,Runtime,TEXT("ecology_recovery"),Found,State,Error)) return false;
    if (!Found || State->GetStringField(TEXT("status"))!=TEXT("occupied_cycle")) return true;
    int64 Created=0,Updated=0,Start=0,Epoch=0;
    const TSharedPtr<FJsonObject>* Slot=nullptr;
    if (Id(State,TEXT("source_entity_id"))!=D.Id || !Tick(State,TEXT("created_tick"),Created,Error) ||
        !Tick(State,TEXT("updated_tick"),Updated,Error) || Updated>At ||
        !Tick(State,TEXT("timer_start_tick"),Start,Error) || Start>At ||
        !Tick(State,TEXT("occupation_epoch_exact"),Epoch,Error) ||
        !State->TryGetObjectField(TEXT("population_cycle_v1"),Slot) || !Slot || !*Slot)
    { if (Error.IsEmpty()) Error=TEXT("A receiving population lost its current ecological interval."); return false; }
    if (Epoch!=D.OccupationEpoch || Start==At) return true;
    const auto Cycle=*Slot;
    int64 Held=0,Energy=0;
    if (!Newcomers(Cycle,D,Held,Energy,Error)) return false;
    // The old interval may mature later in this very World tick. Neither
    // charge the new cohort retroactively nor use it as elapsed breeders.
    PutTick(Cycle,TEXT("recent_arrivals_exact"),Held+A.Count);
    PutTick(Cycle,TEXT("recent_arrival_energy_exact"),Energy+A.Energy);
    Cycle->RemoveField(TEXT("migration_plan_v1"));
    return Write(Store,Runtime,TEXT("ecology_recovery"),State,Created,At,Error);
}
}

bool Newcomers(const TSharedPtr<FJsonObject>& Cycle,const FOGEcologySourceState& Source,
    int64& Count,int64& Energy,FString& Error)
{
    Count=0; Energy=0;
    if (!Cycle->HasField(TEXT("recent_arrivals_exact")) && !Cycle->HasField(TEXT("recent_arrival_energy_exact"))) return true;
    if (!Tick(Cycle,TEXT("recent_arrivals_exact"),Count,Error) || Count<=0 ||
        !Tick(Cycle,TEXT("recent_arrival_energy_exact"),Energy,Error) || Energy<0)
    { if (Error.IsEmpty()) Error=TEXT("The recent cohort has invalid retained units or energy."); return false; }
    // A real harvest or predator may have removed some of this stock.
    Count=FMath::Min(Count,Source.Count); Energy=Count?FMath::Min(Energy,Source.Energy):0;
    return true;
}

bool Enroll(IOGWorldStore& Store,const FOGEcologySourceState& Source,const FOGEcologyPopulation& Terms,
    const FHabitat& Habitat,const FOGEntityId& Cause,const TSharedPtr<FJsonObject>& Cycle,
    int64 At,FOGOptionalPackageHost* Host,FString& Error)
{
    if (!Terms.Channel.IsValid() || !Habitat.Accessible || Source.Count<=Terms.Retain ||
        Cycle->HasField(TEXT("migration_plan_v1"))) return true;
    TArray<TPair<FOGEntityId,FString>> Page; FOGEntityId Next;
    if (!Store.ListPopulationSitesPage(Source.NetworkRoot,Source.HarvestRule,Terms.Channel,Source.Id,
        Id(Cycle,TEXT("migration_cursor")),Terms.DestinationChecks,Page,Next,Error)) return false;
    Put(Cycle,TEXT("migration_cursor"),Next);
    FCorridor Best;
    for (const auto& Row:Page)
    {
        FCorridor Candidate;
        if (!Assess(Store,Source,Terms,Habitat,Cause,Row.Value,Row.Key,At,0,Host,Candidate,Error)) return false;
        // Prefer useful relief, then fewer transitions; SQL key order
        // breaks equal candidates without a random or global scan.
        if (Candidate.Count>Best.Count || (Candidate.Count && Candidate.Count==Best.Count &&
            Candidate.Path.Num()<Best.Path.Num())) Best=MoveTemp(Candidate);
    }
    if (!Best.Count) return true;
    auto Plan=MakeShared<FJsonObject>(); Plan->SetObjectField(TEXT("corridor"),Best.Witness);
    Plan->SetObjectField(TEXT("enrollment_evidence"),Best.Tests);
    const auto& D=Best.Destination;
    Plan->SetStringField(TEXT("destination_source_id"),D.Payload->GetStringField(TEXT("original_source_id")));
    Put(Plan,TEXT("destination_source_entity_id"),D.Id); Put(Plan,TEXT("destination_location_id"),D.Location);
    PutTick(Plan,TEXT("departure_world_tick"),At); PutTick(Plan,TEXT("leg_start_world_tick"),At);
    PutTick(Plan,TEXT("leg_index"),0); PutTick(Plan,TEXT("units_exact"),Best.Count);
    PutTick(Plan,TEXT("origin_revision"),Source.PopulationRevision);
    PutTick(Plan,TEXT("destination_epoch"),D.OccupationEpoch); Plan->SetBoolField(TEXT("destination_vacant"),D.bRemoved);
    Cycle->SetObjectField(TEXT("migration_plan_v1"),Plan);
    return true;
}

bool Advance(IOGWorldStore& Store,const FOGEcologySourceState& Source,const FOGEcologyPopulation& Terms,
    const FHabitat& Habitat,const FOGEntityId& Cause,const TSharedPtr<FJsonObject>& Cycle,
    int64 Fed,int64 Energy,int64 At,FArrival& Arrival,FOGOptionalPackageHost* Host,FString& Error)
{
    Arrival={};
    if (!Cycle->HasField(TEXT("migration_plan_v1"))) return true;
    const TSharedPtr<FJsonObject> *Slot=nullptr,*Path=nullptr;
    if (!Cycle->TryGetObjectField(TEXT("migration_plan_v1"),Slot) || !Slot || !*Slot)
    { Error=TEXT("An ecological migration lacks its retained passage."); return false; }
    const auto Plan=*Slot;
    int64 Revision=0,Epoch=0,Leg=0,Start=0,Departure=0,Units=0; FString Original; bool Vacant=false;
    if (!Tick(Plan,TEXT("origin_revision"),Revision,Error) || !Tick(Plan,TEXT("destination_epoch"),Epoch,Error) ||
        !Tick(Plan,TEXT("units_exact"),Units,Error) || Units<=0 || !Tick(Plan,TEXT("leg_index"),Leg,Error) || Leg<0 ||
        !Tick(Plan,TEXT("departure_world_tick"),Departure,Error) || Departure<0 ||
        !Tick(Plan,TEXT("leg_start_world_tick"),Start,Error) || Start<Departure || Start>At ||
        !Plan->TryGetBoolField(TEXT("destination_vacant"),Vacant) ||
        !Plan->TryGetStringField(TEXT("destination_source_id"),Original) ||
        !Plan->TryGetObjectField(TEXT("corridor"),Path) || !Path || !*Path)
    { if (Error.IsEmpty()) Error=TEXT("The retained ecological passage has inconsistent phase evidence."); return false; }
    Cycle->RemoveField(TEXT("migration_plan_v1"));
    // Intervening population replacement, removal or arrivals invalidate
    // a chosen party. Never substitute newly born or unrelated members.
    if (Revision!=Source.PopulationRevision || Fed<Units) return true;
    FCorridor Route;
    if (!Assess(Store,Source,Terms,Habitat,Cause,Original,Id(Plan,TEXT("destination_source_entity_id")),
        At,Units,Host,Route,Error)) return false;
    const auto& D=Route.Destination;
    if (!Route.Count || D.Location!=Id(Plan,TEXT("destination_location_id")) ||
        D.OccupationEpoch!=Epoch || D.bRemoved!=Vacant || Json(*Path)!=Json(Route.Witness)) return true;
    if (Leg>=Route.Path.Num()-1)
    { Error=TEXT("The ecological passage no longer contains its retained leg."); return false; }
    int64 Due=-1;
    if (!Deadline(Store,Route.Path[static_cast<int32>(Leg)].LocationId,Start,Terms.PassageTicks,true,Due,Error)) return false;
    if (Due>=0 && Due<=At)
    {
        ++Leg;
        PutTick(Plan,TEXT("leg_index"),Leg); PutTick(Plan,TEXT("leg_start_world_tick"),At);
    }
    if (Leg<Route.Path.Num()-1)
    {
        Cycle->SetObjectField(TEXT("migration_plan_v1"),Plan);
        return true;
    }
    const int64 Carry=(Energy/Source.Count)*Units+FMath::Min(Units,Energy%Source.Count);
    if (Carry>D.EnergyCapacity-D.Energy) return true;
    Arrival.Count=Units; Arrival.Energy=Carry; Arrival.Destination=MoveTemp(Route.Destination);
    Plan->SetObjectField(TEXT("completion_evidence"),Route.Tests);
    Arrival.Evidence=Plan;
    return true;
}

bool Publish(IOGWorldStore& Store,const FOGEcologySourceState& Source,const FOGEntityId& Runtime,
    const FOGEntityId& Cause,int64 Before,int64 PriorReserve,int64 PriorRevision,int64 At,
    FArrival& A,FString& Error)
{
    if (!A.Count) return true;
    auto& D=A.Destination;
    if (!Store.IsWriteTransactionActive() || A.Count>Before-Source.Count || A.Count>D.Capacity-D.Count ||
        A.Energy>D.EnergyCapacity-D.Energy)
    { Error=TEXT("Migration requires conserved stock and one active ecological transaction."); return false; }
    const int64 Previous=D.Count,Reserve=D.Energy,Revision=D.PopulationRevision;
    if (!ProtectArrival(Store,A,At,Error) || !D.SetPopulation(Store,Previous+A.Count,Reserve+A.Energy,At,Error)) return false;
    auto P=MakeShared<FJsonObject>();
    P->SetStringField(TEXT("source_id"),Source.Payload->GetStringField(TEXT("original_source_id")));
    P->SetStringField(TEXT("harvest_rule_id"),Source.HarvestRule.ToString());
    P->SetStringField(TEXT("mechanism"),TEXT("migration")); P->SetObjectField(TEXT("population_passage_v1"),A.Evidence);
    Put(P,TEXT("source_event_id"),Cause); Put(P,TEXT("cause_event_id"),Cause); Put(P,TEXT("source_entity_id"),Source.Id);
    PutTick(P,TEXT("source_population_revision_before"),PriorRevision);
    Source.DescribeChange(P,Before,PriorReserve);
    P->SetStringField(TEXT("destination_source_id"),D.Payload->GetStringField(TEXT("original_source_id")));
    Put(P,TEXT("destination_source_entity_id"),D.Id); Put(P,TEXT("destination_location_id"),D.Location);
    PutTick(P,TEXT("destination_population_revision_before"),Revision); PutTick(P,TEXT("destination_population_revision_after"),D.PopulationRevision);
    PutTick(P,TEXT("destination_population_before_exact"),Previous); PutTick(P,TEXT("destination_population_after_exact"),D.Count);
    PutTick(P,TEXT("destination_energy_before_exact"),Reserve); PutTick(P,TEXT("destination_energy_after_exact"),D.Energy);
    PutTick(P,TEXT("migrants_exact"),A.Count); PutTick(P,TEXT("moving_energy_exact"),A.Energy);
    FOGWorldEvent Event; A.Receipt=FOGEntityId::NewId(); Event.EventId=A.Receipt; Event.PrimaryEntity=Source.Id;
    Event.EventType=TEXT("ecology.source_migrated"); Event.WorldTick=At; Event.bChronicleEligible=false;
    Event.RelatedEntities={Source.Id,D.Id,Source.Location,D.Location,Source.NetworkRoot,Cause,Runtime};
    Event.PayloadJson=Json(P);
    return Store.AppendWorldEvent(Event,Error);
}
}
