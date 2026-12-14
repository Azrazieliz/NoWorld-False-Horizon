#include "World/OGCivilizationLogisticsService.h"
#include "OGWorldCatchment.h"
#include "World/OGWorldSurface.h"
#include "World/OGLogisticsManagement.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGSharedWorldStateService.h"
#include "Misc/SecureHash.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGSovereigntyService.h"
#include "World/OGPhysicalItemStack.h"
#include "World/OGProjectService.h"
#include "OGMilitaryLogisticsInternal.h"
#include "JsonObjectConverter.h"
#include "Misc/ScopeExit.h"

using namespace OGMilitaryLogistics;

UOGTransportDefinition::UOGTransportDefinition() { System=TEXT("world.transport"); }
bool UOGTransportDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error) ||
        !FOGStrategicRuleExecution::ValidatePredicate(Plan.RequirementsJson,Error) || !ValidCosts(Plan.DepartureCosts,Error)) return false;
    if (!Plan.InterceptorRequirementsJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(Plan.InterceptorRequirementsJson,Error)) return false;
    if (Plan.DurationTicks<0 || Plan.AvailabilityRetryTicks<0 || Plan.Outcomes.IsEmpty() || !Plan.MilitaryUnitLoad.HasValidExactEncoding() || Plan.MilitaryUnitLoad.GetSign()<0 ||
        !Plan.CapacityPoolId.IsValid() || !Plan.FixedCapacity.HasValidExactEncoding() || Plan.FixedCapacity.GetSign()<0 ||
        (!Plan.ProviderCapacityCapability.IsValid() && Plan.FixedCapacity.IsZero()) || Plan.KnownRiskBps<0 || Plan.KnownRiskBps>10000 ||
        Plan.RequestedIrreversibleLossBps<0 || Plan.RequestedIrreversibleLossBps>10000 || Plan.MaximumOfflineNewLossBps<0 || Plan.MaximumOfflineNewLossBps>10000)
    { Error=TEXT("Transport requires authored duration, load measures and causal outcomes."); return false; }
    if (Plan.RequestedIrreversibleLossBps==0 && Plan.DepartureCosts.ContainsByPredicate([](const auto& Cost){return Cost.Amount>0;}))
    { Error=TEXT("Autonomous transport consumption requires an authored offline consequence scope."); return false; }
    TSet<FOGContentId> Resources;
    for (const auto& Load:Plan.ResourceLoads)
    {
        if (!Load.ResourceId.IsValid() || Resources.Contains(Load.ResourceId) || !Load.LoadPerUnit.HasValidExactEncoding() || Load.LoadPerUnit.GetSign()<0)
        { Error=TEXT("Transport load mapping is invalid or duplicated."); return false; }
        Resources.Add(Load.ResourceId);
    }
    TSet<FOGContentId> Objects;
    for (const auto& Load:Plan.ObjectLoads)
    {
        if (!Load.ObjectId.IsValid() || Objects.Contains(Load.ObjectId) ||
            !Load.LoadPerUnit.HasValidExactEncoding() || Load.LoadPerUnit.GetSign()<=0)
        { Error=TEXT("Physical transport requires a distinct positive authored load for each carried object."); return false; }
        Objects.Add(Load.ObjectId);
    }
    for (const auto& Outcome:Plan.Outcomes)
    {
        if ((Outcome.Outcome!=TEXT("delivered") && Outcome.Outcome!=TEXT("interrupted") && Outcome.Outcome!=TEXT("lost") &&
             Outcome.Outcome!=TEXT("returned") && Outcome.Outcome!=TEXT("delayed") && Outcome.Outcome!=TEXT("captured")) ||
            Outcome.CargoLossBps<0 || Outcome.CargoLossBps>10000 || Outcome.MilitaryLossBps<0 || Outcome.MilitaryLossBps>10000 ||
            ((Outcome.Outcome==TEXT("delayed") || Outcome.Outcome==TEXT("interrupted")) && Outcome.DelayTicks<=0) ||
            (Outcome.Outcome==TEXT("captured") && Outcome.CaptureOwnerBinding.IsNone()))
        { Error=TEXT("Transport consequence is invalid or lacks its authored cause/delay."); return false; }
        if ((Outcome.CargoLossBps>0 || Outcome.MilitaryLossBps>0 || Outcome.Outcome==TEXT("lost") || Outcome.Outcome==TEXT("captured") ||
            Outcome.MilitaryCapabilityChanges.ContainsByPredicate([](const auto& Capability){return Capability.RetainedBps<10000;})) &&
            Plan.RequestedIrreversibleLossBps==0)
        { Error=TEXT("Destructive transport outcomes require an authored offline consequence scope."); return false; }
        if (!FOGStrategicRuleExecution::ValidatePredicate(Outcome.RequirementsJson,Error)) return false;
        for (const auto& Comparison:Outcome.InterceptionComparisons) if (!ValidateComparison(Comparison,Error)) return false;
        for (const auto& Change:Outcome.MilitaryCapabilityChanges)
            if (!Change.CapabilityId.IsValid() || Change.RetainedBps<0 || Change.RetainedBps>10000 ||
                !Change.AddedMagnitude.HasValidExactEncoding() || Change.AddedMagnitude.GetSign()<0)
            { Error=TEXT("Transport military consequence contains an invalid capability change."); return false; }
    }
    return true;
}

namespace
{
bool StockpileAt(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGEntityId& Location,int64 At,
    bool& Present,FString& Error)
{
    Present=true; bool Found=false;
    FOGDomainCoreRecord Core; FOGTerritoryRecord Territory;
    if (!Store.TryReadDomainCore(Owner,Found,Core,Error)) return false;
    const bool IsCore=Found;
    if (!Store.TryReadTerritory(IsCore ? Core.TerritoryId : Owner,Found,Territory,Error)) return false;
    if (!IsCore && !Found) return true; // Other resource owners retain their existing RPG inventory abstraction.
    if (!Found) { Error=TEXT("Transport stockpile has lost its canonical physical Territory."); return false; }
    Present=false;
    TArray<FOGTerritoryClaimRecord> Claims;
    if (!Store.ListActiveClaimsForLocation(Location,Claims,Error,At)) return false;
    for (const auto& Claim:Claims) if (Claim.TerritoryId==Territory.TerritoryId) { Present=true; return true; }
    FOGEntityId Current=Location; TSet<FOGEntityId> Visited;
    while (Current.IsValid())
    {
        if (Visited.Contains(Current)) { Error=TEXT("Stockpile physical ancestry contains a cycle."); return false; }
        Visited.Add(Current);
        if (Current==Territory.RootLocationId) { Present=true; return true; }
        FOGLocationRecord Place;
        if (!Store.TryReadLocation(Current,Found,Place,Error)) return false;
        if (!Found || Place.CreatedWorldTick>At) return true;
        Current=Place.ParentLocationId;
    }
    return true;
}
bool RequireSourceStockpile(IOGWorldStore& Store,const FOGEntityId& Owner,
    const FOGEntityId& SourceOwner,int64 WorldTick,FString& Error)
{
    if (SourceOwner!=Owner)
    {
        bool Found=false; FOGDomainCoreRecord Core;
        if (!Store.TryReadDomainCore(SourceOwner,Found,Core,Error)) return false;
        bool Allowed=Found && Core.ControllerRulerId==Owner;
        if (Found && !Allowed && !FOGSovereigntyService(Store).HasDelegatedPermission(Core.ControllerRulerId,
            Owner,Core.TerritoryId,TEXT("resource_allocation"),WorldTick,Allowed,Error)) return false;
        if (!Found)
        {
            TArray<FOGTerritoryClaimRecord> Claims;
            if (!Store.ListTerritoryClaimsByTerritory(SourceOwner,Claims,Error)) return false;
            for (const auto& Claim:Claims) if (Claim.RulerId==Owner && Claim.ControlState==TEXT("controlled") && Claim.UpdatedWorldTick<=WorldTick) Allowed=true;
        }
        if (!Allowed)
        {
            FOGProjectRecord Project;
            if (!Store.TryReadProject(SourceOwner,Found,Project,Error)) return false;
            Allowed=Found && Project.OwnerEntityId==Owner &&
                (Project.Status==EOGProjectStatus::Completed || Project.Status==EOGProjectStatus::Failed || Project.Status==EOGProjectStatus::Cancelled);
        }
        if (!Allowed && !FOGSovereigntyService(Store).CanCommandManifestation(Owner,SourceOwner,
            WorldTick,TEXT("resource_allocation"),Allowed,Error)) return false;
        if (!Allowed) { Error=TEXT("Resource shipment lacks actual control or delegated allocation of its source holding."); return false; }
    }
    return true;
}
bool ReadCargo(const TSharedPtr<FJsonObject>& State,TArray<FOGProjectResourceCost>& Out,FString& Error)
{
    Out.Reset(); const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!State->TryGetArrayField(TEXT("cargo"),Rows)) { Error=TEXT("Shipment cargo escrow is missing."); return false; }
    for (const auto& Row:*Rows)
    {
        const auto Object=Row->AsObject(); FOGProjectResourceCost Cargo;
        if (!Object.IsValid()) { Error=TEXT("Shipment cargo is malformed."); return false; }
        Cargo.ResourceId=FOGContentId(Object->GetStringField(TEXT("resource_id")));
        if (!Tick(Object,TEXT("amount"),Cargo.Amount,Error) || Cargo.Amount<0 || !Cargo.ResourceId.IsValid()) return false;
        Out.Add(Cargo);
    }
    return true;
}
bool PhysicalIds(const TSharedPtr<FJsonObject>& State,TArray<FOGEntityId>& Out,FString& Error)
{
    Out.Reset();
    return !State->HasField(TEXT("physical_item_ids")) || Ids(State,TEXT("physical_item_ids"),Out,Error);
}
bool PhysicalStockAt(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGEntityId& Location,
    int64 At,bool& Present,FString& Error)
{
    Present=false; bool Found=false;
    if (Owner==Location) { Present=true; return true; }
    FOGArmyRecord Army;
    if (!Store.TryReadArmy(Owner,Found,Army,Error)) return false;
    if (Found) { Present=Army.LocationId==Location && Army.State!=TEXT("destroyed"); return true; }
    FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Owner,Found,Presence,Error)) return false;
    if (Found) { Present=Presence.LocationId==Location && Presence.UpdatedWorldTick<=At; return true; }
    FOGTerritoryRecord Territory; FOGDomainCoreRecord Core;
    FOGProjectRecord Project;
    if (!Store.TryReadProject(Owner,Found,Project,Error)) return false;
    if (Found) { Present=Project.LocationId==Location && Project.StartWorldTick<=At; return true; }
    if (!Store.TryReadTerritory(Owner,Found,Territory,Error)) return false;
    if (Found) return StockpileAt(Store,Owner,Location,At,Present,Error);
    if (!Store.TryReadDomainCore(Owner,Found,Core,Error)) return false;
    if (Found) return StockpileAt(Store,Owner,Location,At,Present,Error);
    FName Kind; FString Json; int64 Revision=0;
    if (!Store.TryReadEntity(Owner,Found,Kind,Json,Revision,Error)) return false;
    if (Found && Kind==TEXT("production_facility"))
    {
        TSharedPtr<FJsonObject> Facility;
        if (!Parse(Json,Facility,Error)) return false;
        const auto* Physical=Facility->Values.Find(TEXT("physical_state"));
        const auto Body=Physical ? (*Physical)->AsObject() : nullptr;
        Present=Body.IsValid() && Id(Body,TEXT("location_id"))==Location;
        if (!Present) Present=Id(Facility,TEXT("location_id"))==Location;
    }
    return true;
}
bool ReadPhysicalCargo(IOGWorldStore& Store,const FOGEntityId& Shipment,
    const TSharedPtr<FJsonObject>& State,int64 At,TArray<FOGItemInstanceRecord>& Out,FString& Error)
{
    Out.Reset(); TArray<FOGEntityId> Items; TSet<FOGEntityId> Seen;
    if (!PhysicalIds(State,Items,Error)) return false;
    for (const auto& ItemId:Items)
    {
        bool Found=false,Available=false; FOGItemInstanceRecord Item;
        if (!Store.TryReadItemInstance(ItemId,Found,Item,Error) || !Found ||
            !FOGPhysicalItemStack::ReadAvailableAt(Item,At,Available,Error)) return false;
        if (!Available || Item.OwnerEntityId!=Shipment || Seen.Contains(ItemId))
        { Error=TEXT("The actual shipment no longer holds its exact physical cargo."); return false; }
        FOGContainerContentRecord Placement;
        if (!FOGPhysicalItemStack::Read(Store,Item,Placement,Error)) return false;
        if (Placement.Amount!=1) { Error=TEXT("Shipment physical cargo must retain one real identity per transported unit."); return false; }
        Seen.Add(ItemId); Out.Add(Item);
    }
    Out.Sort([](const auto& A,const auto& B){return A.ItemId.ToString()<B.ItemId.ToString();});
    return true;
}
bool ResolvePhysicalCargo(IOGWorldStore& Store,const FOGEntityId& Shipment,const TSharedPtr<FJsonObject>& State,
    const FOGTransportOutcomeRule& Outcome,const FOGEntityId& Receipt,int64 At,
    const TSharedPtr<FJsonObject>& Payload,bool& Changed,FString& Error)
{
    TArray<FOGItemInstanceRecord> Items;
    if (!ReadPhysicalCargo(Store,Shipment,State,At,Items,Error)) return false;
    TMap<FOGContentId,int64> Counts,Losses;
    for (const auto& Item:Items) ++Counts.FindOrAdd(Item.DefinitionId);
    for (const auto& Count:Counts) Losses.Add(Count.Key,Outcome.Outcome==TEXT("lost") ? Count.Value : Fraction(Count.Value,Outcome.CargoLossBps));
    TArray<FOGEntityId> Retained,Lost;
    for (const auto& Item:Items)
    {
        int64& RemainingLoss=Losses.FindChecked(Item.DefinitionId);
        if (RemainingLoss>0)
        {
            TArray<FOGEntityId> Ignored;
            if (!FOGPhysicalItemStack::Take(Store,Item,{},1,Receipt,At,Ignored,Error,TEXT("last_transport_loss"),{},Shipment)) return false;
            --RemainingLoss; Lost.Add(Item.ItemId); Changed=true;
        }
        else Retained.Add(Item.ItemId);
    }
    PutIds(State,TEXT("physical_item_ids"),Retained); PutIds(Payload,TEXT("lost_item_ids"),Lost);
    PutIds(Payload,TEXT("retained_item_ids"),Retained);
    return true;
}
bool DeliverPhysicalCargo(IOGWorldStore& Store,const FOGEntityId& Shipment,const TSharedPtr<FJsonObject>& State,
    const FOGEntityId& Recipient,const FOGEntityId& Receipt,int64 At,const TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    TArray<FOGItemInstanceRecord> Items;
    if (!ReadPhysicalCargo(Store,Shipment,State,At,Items,Error)) return false;
    TArray<FOGEntityId> Delivered;
    for (const auto& Item:Items)
    {
        TArray<FOGEntityId> Received;
        if (!FOGPhysicalItemStack::Take(Store,Item,Recipient,1,Receipt,At,Received,Error,TEXT("last_transport_arrival"),{},Shipment)) return false;
        Delivered.Append(Received);
    }
    PutIds(Payload,TEXT("delivered_item_ids"),Delivered); PutIds(State,TEXT("physical_item_ids"),{});
    return true;
}
void PutCargo(const TSharedPtr<FJsonObject>& State,const TArray<FOGProjectResourceCost>& Cargo)
{
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Item:Cargo)
    {
        auto Object=MakeShared<FJsonObject>(); Object->SetStringField(TEXT("resource_id"),Item.ResourceId.ToString());
        PutTick(Object,TEXT("amount"),Item.Amount); Rows.Add(MakeShared<FJsonValueObject>(Object));
    }
    State->SetArrayField(TEXT("cargo"),Rows);
}
bool ResolveTransport(const FOGLogisticsRouteRecord& Route,UOGTransportDefinition*& Out,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    Out=Library ? Cast<UOGTransportDefinition>(Library->Resolve(TEXT("world.transport"),Route.TransportCapabilityId)) : nullptr;
    if (!Out) { Error=TEXT("Logistics route's actual transport definition is unavailable."); return false; }
    return Out->ValidateDefinition(Error);
}
FOGStrategicRuleContext TransportContext(const FOGLogisticsRouteRecord& Route,const FOGEntityId& Owner,
    const FOGEntityId& Provider,const FOGEntityId& Shipment,int64 At)
{
    FOGStrategicRuleContext Context; Context.ActorId=Provider; Context.SubjectId=Shipment;
    Context.TargetId=Route.DestinationLocationId; Context.LocationId=Route.OriginLocationId; Context.WorldTick=At;
    Context.Bindings.Add(TEXT("owner"),Owner); Context.Bindings.Add(TEXT("route"),Route.RouteId);
    Context.Bindings.Add(TEXT("provider"),Provider); Context.Bindings.Add(TEXT("origin"),Route.OriginLocationId);
    Context.Bindings.Add(TEXT("destination"),Route.DestinationLocationId);
    Context.Bindings.Add(TEXT("origin_reality"),Route.OriginRealityId); Context.Bindings.Add(TEXT("destination_reality"),Route.DestinationRealityId);
    Context.Facts=MakeShared<FJsonObject>();
    Context.Facts->SetStringField(TEXT("route_status"),Route.Status.ToString());
    Context.Facts->SetBoolField(TEXT("cross_reality"),Route.OriginRealityId!=Route.DestinationRealityId);
    Context.Facts->SetBoolField(TEXT("route_owned"),Route.OwnerEntityId==Owner);
    return Context;
}
bool RouteGeometry(IOGWorldStore& Store,const FOGLogisticsRouteRecord& Route,const FOGTransportPlan& Plan,
    FOGStrategicRuleContext& Context,bool& Allowed,FString& Error)
{
    Allowed=false;
    if (Route.LatestKnownWorldTick>Context.WorldTick)
    { Error=TEXT("Transport route state is newer than the requested canonical observation."); return false; }
    bool Found=false; FOGLocationRecord Origin,Destination;
    if (!Store.TryReadLocation(Route.OriginLocationId,Found,Origin,Error)) return false;
    if (!Found || Origin.CreatedWorldTick>Context.WorldTick) return true;
    if (!Store.TryReadLocation(Route.DestinationLocationId,Found,Destination,Error)) return false;
    if (!Found || Destination.CreatedWorldTick>Context.WorldTick) return true;
    if (Origin.LatestGeometryWorldTick>Context.WorldTick || Destination.LatestGeometryWorldTick>Context.WorldTick)
    { Error=TEXT("Transport cannot use future endpoint geometry."); return false; }
    FOGWorldSiteGround Departure,Arrival;
    if (!FOGWorldSurfaceService::ReadSupportAt(Store,Route.OriginLocationId,Context.WorldTick,Departure,Error) ||
        !FOGWorldSurfaceService::ReadSupportAt(Store,Route.DestinationLocationId,Context.WorldTick,Arrival,Error)) return false;
    Context.TerritoryId=Origin.TerritoryId;
    if (!OGWorldCatchment::Attach(Store,Route.OriginLocationId,Context.WorldTick,Context.Facts,TEXT("origin_terrain"),Error) ||
        !OGWorldCatchment::Attach(Store,Route.DestinationLocationId,Context.WorldTick,Context.Facts,TEXT("destination_terrain"),Error)) return false;
    Context.Facts->SetBoolField(TEXT("origin_supported"),Departure.CanRealize());
    Context.Facts->SetBoolField(TEXT("destination_supported"),Arrival.CanRealize());
    if (Departure.Receipt.IsValid()) Context.Bindings.Add(TEXT("origin_ground_receipt"),Departure.Receipt);
    if (Arrival.Receipt.IsValid()) Context.Bindings.Add(TEXT("destination_ground_receipt"),Arrival.Receipt);
    Context.Facts->SetBoolField(TEXT("origin_accessible"),Origin.bPhysicallyAccessible);
    Context.Facts->SetBoolField(TEXT("destination_accessible"),Destination.bPhysicallyAccessible);
    FOGEntityId OriginReality,OriginTime,DestinationReality,DestinationTime;
    FOGRealityGraphService Reality(Store);
    if (!Reality.ResolveLocationRealityTime(Route.OriginLocationId,Context.WorldTick,OriginReality,OriginTime,Error) ||
        !Reality.ResolveLocationRealityTime(Route.DestinationLocationId,Context.WorldTick,DestinationReality,DestinationTime,Error)) return false;
    if (OriginReality!=Route.OriginRealityId || DestinationReality!=Route.DestinationRealityId) return true;
    TSharedPtr<FJsonObject> RouteState;
    if (!Parse(Route.StateJson,RouteState,Error)) return false;
    Context.Facts->SetObjectField(TEXT("route"),RouteState);
    if (Plan.bRequiresOpenJunction && Route.OriginRealityId!=Route.DestinationRealityId)
    {
        const auto JunctionId=Id(RouteState,TEXT("junction_id")); FOGJunctionRecord Junction;
        if (!Store.TryReadJunction(JunctionId,Found,Junction,Error)) return false;
        if (!Found || Junction.State!=TEXT("open") || Junction.FromRealityId!=Route.OriginRealityId || Junction.ToRealityId!=Route.DestinationRealityId) return true;
        Context.Bindings.Add(TEXT("junction"),JunctionId);
    }
    // Distinguish an exceptional travel mode able to reach a normally
    // inaccessible site from a site whose actual landing surface is gone.
    Allowed=Departure.CanRealize() && Arrival.CanRealize(); return true;
}
bool RouteRequirements(IOGWorldStore& Store,const FOGLogisticsRouteRecord& Route,const FOGTransportPlan& Plan,
    FOGStrategicRuleContext& Context,bool& Allowed,FString& Error)
{
    if (!RouteGeometry(Store,Route,Plan,Context,Allowed,Error)) return false;
    if (!Allowed) return true;
    return Condition(Store,Plan.RequirementsJson,Context,Allowed,Error);
}
bool CargoLoad(IOGWorldStore& Store,const FOGTransportPlan& Plan,const TArray<FOGProjectResourceCost>& Cargo,
    const TSharedPtr<FJsonObject>& State,int64 Headcount,
    FOGLargeNumber& Out,FString& Error)
{
    Out={};
    for (const auto& Item:Cargo)
    {
        const auto* Load=Plan.ResourceLoads.FindByPredicate([&](const auto& L){return L.ResourceId==Item.ResourceId;});
        if (!Load) { Error=TEXT("Transport definition lacks a load rule for a requested resource."); return false; }
        FOGLargeNumber Value,Sum;
        if (!FOGLargeNumber::TryMultiplyByInt64Exact(Load->LoadPerUnit,Item.Amount,Value) || !FOGLargeNumber::TryAccumulate(Out,Value,Sum))
        { Error=TEXT("Transport load cannot be represented exactly."); return false; }
        Out=MoveTemp(Sum);
    }
    TArray<FOGEntityId> Objects;
    if (!PhysicalIds(State,Objects,Error)) return false;
    for (const auto& Id:Objects)
    {
        bool Found=false; FOGItemInstanceRecord Item;
        if (!Store.TryReadItemInstance(Id,Found,Item,Error) || !Found) return false;
        const auto* Load=Plan.ObjectLoads.FindByPredicate([&](const auto& Row){return Row.ObjectId==Item.DefinitionId;});
        FOGLargeNumber Sum;
        if (!Load || !FOGLargeNumber::TryAccumulate(Out,Load->LoadPerUnit,Sum))
        { Error=TEXT("The authored mechanism cannot carry this physical object with an exact load."); return false; }
        Out=MoveTemp(Sum);
    }
    if (Headcount>0)
    {
        if (Plan.MilitaryUnitLoad.IsZero()) { Error=TEXT("This transport definition does not provide military carrying capability."); return false; }
        FOGLargeNumber Value,Sum;
        if (!FOGLargeNumber::TryMultiplyByInt64Exact(Plan.MilitaryUnitLoad,Headcount,Value) || !FOGLargeNumber::TryAccumulate(Out,Value,Sum))
        { Error=TEXT("Military transport load cannot be represented exactly."); return false; }
        Out=MoveTemp(Sum);
    }
    return true;
}
bool ProviderCapacity(IOGWorldStore& Store,const FOGTransportPlan& Plan,const FOGEntityId& Provider,
    int64 Tick,FOGLargeNumber& Capacity,FString& Error)
{
    bool Found=false; FName Kind; FString Json; int64 Revision=0;
    if (!Store.TryReadEntity(Provider,Found,Kind,Json,Revision,Error)) return false;
    if (!Found) { Error=TEXT("Transportation requires an actual capability provider at the departure boundary."); return false; }
    Capacity=Plan.FixedCapacity;
    if (Plan.ProviderCapacityCapability.IsValid())
    {
        Capacity={}; FOGArmyRecord Army;
        if (!Store.TryReadArmy(Provider,Found,Army,Error)) return false;
        if (!Found || Army.Headcount<=0 || Army.State==TEXT("destroyed") || Army.State==TEXT("captured")) return true;
        TArray<FOGArmyCapabilityRecord> Capabilities;
        if (!Store.ListArmyCapabilities(Provider,Capabilities,Error)) return false;
        if (const auto* Vector=Capabilities.FindByPredicate([&](const auto& C){return C.CapabilityId==Plan.ProviderCapacityCapability;}))
            Capacity=Vector->Magnitude;
    }
    return Capacity.HasValidExactEncoding() && Capacity.GetSign()>=0;
}
bool ReadCapacityCommitments(IOGWorldStore& Store,const FOGLogisticsRouteRecord& Route,const FOGTransportPlan& Plan,
    const FOGEntityId& Provider,const FOGEntityId& Shipment,int64 At,FOGLargeNumber& UsedRoute,
    FOGLargeNumber& UsedProvider,FOGLargeNumber& PhysicalCapacity,FString& Error)
{
    UsedRoute={}; UsedProvider={}; PhysicalCapacity={};
    if (!ProviderCapacity(Store,Plan,Provider,At,PhysicalCapacity,Error)) return false;
    FOGEntityId After;
    for (;;)
    {
        TArray<FOGEntityId> Shipments; FOGEntityId Next;
        // A storage work page is not a carrying or gameplay capacity limit.
        if (!Store.ListShipmentDependencyIdsPage(Route.RouteId,Provider,{},false,After,128,Shipments,Next,Error)) return false;
        for (const auto& Id:Shipments)
        {
        if (Id==Shipment) continue;
        TSharedPtr<FJsonObject> State; int64 Created=0;
        if (!Read(Store,Id,TEXT("logistics_shipment"),State,Created,Error)) return false;
        const auto Status=State->GetStringField(TEXT("status"));
        if (Status!=TEXT("active") && Status!=TEXT("interrupted") && Status!=TEXT("awaiting_outcome")) continue;
        FString Pool;
        State->TryGetStringField(TEXT("capacity_pool_id"),Pool);
        const bool SameRoute=OGMilitaryLogistics::Id(State,TEXT("current_route_id"))==Route.RouteId;
        const bool SameProvider=OGMilitaryLogistics::Id(State,TEXT("provider_id"))==Provider && Pool==Plan.CapacityPoolId.ToString();
        if (!SameRoute && !SameProvider) continue;
        FString Exact; FOGLargeNumber Reserved,Total;
        if (!State->TryGetStringField(TEXT("reserved_load"),Exact) || !FOGLargeNumber::TryParseExactString(Exact,Reserved) ||
            Reserved.GetSign()<0)
        { Error=TEXT("Shipment capacity reservation cannot be recovered exactly."); return false; }
        if (SameRoute)
        {
            if (!FOGLargeNumber::TryAccumulate(UsedRoute,Reserved,Total)) { Error=TEXT("Route reservations exceed exact capacity representation."); return false; }
            UsedRoute=MoveTemp(Total);
        }
        if (SameProvider)
        {
            if (!FOGLargeNumber::TryAccumulate(UsedProvider,Reserved,Total)) { Error=TEXT("Provider reservations exceed exact capacity representation."); return false; }
            UsedProvider=MoveTemp(Total);
        }
        }
        if (!Next.IsValid()) break;
        if (Next==After || Shipments.IsEmpty()) { Error=TEXT("Shipment capacity paging did not progress."); return false; }
        After=Next;
    }
    return true;
}
bool ReserveCapacity(IOGWorldStore& Store,const FOGLogisticsRouteRecord& Route,const FOGTransportPlan& Plan,
    const FOGEntityId& Provider,const FOGEntityId& Shipment,const FOGLargeNumber& Load,int64 At,bool& Available,FString& Error)
{
    Available=false;
    FOGLargeNumber UsedRoute,UsedProvider,PhysicalCapacity;
    if (!ReadCapacityCommitments(Store,Route,Plan,Provider,Shipment,At,UsedRoute,UsedProvider,PhysicalCapacity,Error)) return false;
    FOGLargeNumber Required;
    if (!FOGLargeNumber::TryAccumulate(UsedRoute,Load,Required)) { Error=TEXT("Transport capacity cannot be accumulated exactly."); return false; }
    Available=FOGLargeNumber::Compare(Required,Route.Capacity)<=0;
    if (!FOGLargeNumber::TryAccumulate(UsedProvider,Load,Required)) { Error=TEXT("Provider load cannot be accumulated exactly."); return false; }
    Available=Available && FOGLargeNumber::Compare(Required,PhysicalCapacity)<=0;
    return true;
}
bool EnterLeg(IOGWorldStore& Store,const FOGEntityId& Shipment,const TSharedPtr<FJsonObject>& State,
    int32 Leg,int64 At,int64& Due,FString& Error,bool bAllowWait=false)
{
    TArray<FOGEntityId> Routes;
    if (!Ids(State,TEXT("route_ids"),Routes,Error) || !Routes.IsValidIndex(Leg))
    { if (Error.IsEmpty()) Error=TEXT("Shipment route leg is missing."); return false; }
    bool Found=false; FOGLogisticsRouteRecord Route;
    if (!Store.TryReadLogisticsRoute(Routes[Leg],Found,Route,Error) || !Found) return false;
    UOGTransportDefinition* Definition=nullptr;
    if (!ResolveTransport(Route,Definition,Error)) return false;
    auto Context=TransportContext(Route,Id(State,TEXT("owner_id")),Id(State,TEXT("provider_id")),Shipment,At);
    Context.Bindings.Add(TEXT("army"),Id(State,TEXT("moving_army_id")));
    Context.Facts->SetBoolField(TEXT("provider_is_moving_army"),Id(State,TEXT("provider_id"))==Id(State,TEXT("moving_army_id")));
    Context.Bindings.Add(TEXT("source_owner"),Id(State,TEXT("source_owner_id")));
    Context.Bindings.Add(TEXT("destination_owner"),Id(State,TEXT("destination_owner_id")));
    bool Allowed=false;
    if (!RouteRequirements(Store,Route,Definition->Plan,Context,Allowed,Error)) return false;
    const auto Wait=[&](const FString& Reason,FName WaitCause=NAME_None)
    {
        if (!bAllowWait) { Error=Reason; return false; }
        State->SetStringField(TEXT("status"),TEXT("awaiting_route")); State->SetStringField(TEXT("waiting_reason"),Reason);
        State->SetStringField(TEXT("waiting_cause"),WaitCause.ToString());
        State->SetStringField(TEXT("capacity_pool_id"),Definition->Plan.CapacityPoolId.ToString());
        State->SetNumberField(TEXT("leg_index"),Leg); Put(State,TEXT("current_route_id"),Route.RouteId);
        Put(State,TEXT("location_id"),Route.OriginLocationId); Put(State,TEXT("leg_destination_id"),Route.DestinationLocationId);
        State->SetStringField(TEXT("reserved_load"),TEXT("0")); Due=INDEX_NONE;
        State->SetStringField(TEXT("timer_kind"),TEXT("wait")); PutTick(State,TEXT("wait_start_tick"),At);
        PutTick(State,TEXT("wait_duration_ticks"),Definition->Plan.AvailabilityRetryTicks);
        State->SetBoolField(TEXT("wait_local_duration"),Definition->Plan.bLocalDuration);
        if (Definition->Plan.AvailabilityRetryTicks>0 &&
            !Deadline(Store,Route.OriginLocationId,At,Definition->Plan.AvailabilityRetryTicks,Definition->Plan.bLocalDuration,Due,Error)) return false;
        PutTick(State,TEXT("next_due_tick"),Due); return true;
    };
    if (!Allowed)
    {
        bool Origin=true,Destination=true;
        Context.Facts->TryGetBoolField(TEXT("origin_supported"),Origin);
        Context.Facts->TryGetBoolField(TEXT("destination_supported"),Destination);
        if (!Origin || !Destination) return Wait(TEXT("A shipment endpoint has lost its physical support."),TEXT("ground"));
        return Wait(TEXT("Actual transport capability or route requirements are currently unsatisfied."));
    }
    TArray<FOGProjectResourceCost> Cargo;
    if (!ReadCargo(State,Cargo,Error)) return false;
    int64 Headcount=0; const FOGEntityId MovingArmy=Id(State,TEXT("moving_army_id"));
    if (MovingArmy.IsValid())
    {
        FOGArmyRecord Army;
        if (!Store.TryReadArmy(MovingArmy,Found,Army,Error) || !Found || Army.LocationId!=Route.OriginLocationId) return false;
        Headcount=Army.Headcount;
    }
    FOGLargeNumber Load;
    bool CapacityAvailable=false;
    if (!CargoLoad(Store,Definition->Plan,Cargo,State,Headcount,Load,Error) ||
        !ReserveCapacity(Store,Route,Definition->Plan,Id(State,TEXT("provider_id")),Shipment,Load,At,CapacityAvailable,Error)) return false;
    if (!CapacityAvailable) return Wait(TEXT("Route carrying capacity is committed to other journeys."),TEXT("capacity"));
    TMap<FOGContentId,int64> Costs;
    for (const auto& Cost:Definition->Plan.DepartureCosts)
    {
        int64& Total=Costs.FindOrAdd(Cost.ResourceId);
        if (Total>MAX_int64-Cost.Amount) { Error=TEXT("Transport departure cost cannot be represented."); return false; }
        Total+=Cost.Amount;
    }
    for (const auto& Cost:Costs)
    {
        int64 Amount=0;
        if (!Store.TryReadResourceBalance(Context.Bindings.FindRef(TEXT("owner")),Cost.Key,Found,Amount,Error,At)) return false;
        if (Amount<Cost.Value) return Wait(TEXT("Journey is waiting for its actual departure resources."));
    }
    if (!Consume(Store,Context.Bindings.FindRef(TEXT("owner")),Definition->Plan.DepartureCosts,At,Error) ||
        !Deadline(Store,Route.OriginLocationId,At,Definition->Plan.DurationTicks,Definition->Plan.bLocalDuration,Due,Error)) return false;
    FString PlanJson;
    if (!FJsonObjectConverter::UStructToJsonObjectString(Definition->Plan,PlanJson)) { Error=TEXT("Transport plan could not be retained."); return false; }
    State->SetStringField(TEXT("plan_json"),PlanJson); State->SetStringField(TEXT("definition_id"),Route.TransportCapabilityId.ToString());
    TSharedPtr<FJsonObject> DefinitionProvenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,nullptr,DefinitionProvenance,Error)) return false;
    State->SetObjectField(TEXT("definition_provenance"),DefinitionProvenance);
    State->SetNumberField(TEXT("leg_index"),Leg); Put(State,TEXT("current_route_id"),Route.RouteId);
    Put(State,TEXT("location_id"),Route.OriginLocationId); Put(State,TEXT("leg_destination_id"),Route.DestinationLocationId);
    PutTick(State,TEXT("leg_start_tick"),At); PutTick(State,TEXT("next_due_tick"),Due);
    State->SetStringField(TEXT("reserved_load"),Load.ToExactString());
    State->SetStringField(TEXT("capacity_pool_id"),Definition->Plan.CapacityPoolId.ToString());
    State->SetStringField(TEXT("status"),TEXT("active")); State->RemoveField(TEXT("waiting_reason"));
    State->RemoveField(TEXT("waiting_cause"));
    State->SetStringField(TEXT("timer_kind"),TEXT("leg"));
    State->SetNumberField(TEXT("requested_loss_bps"),Definition->Plan.RequestedIrreversibleLossBps);
    State->SetNumberField(TEXT("maximum_loss_bps"),Definition->Plan.MaximumOfflineNewLossBps);
    State->SetBoolField(TEXT("protected_collapse"),Definition->Plan.bProtectedCollapse);
    State->SetBoolField(TEXT("causally_locked"),false);
    return true;
}
bool ReconsiderShipmentWait(IOGWorldStore& Store,const FOGEntityId& Shipment,
    const TSharedPtr<FJsonObject>& State,int64 Created,const TCHAR* WakeKey,const FOGEntityId& Receipt,
    int64 At,FString& Error)
{
    int64 Updated=0,Due=-1,Sequence=0;
    if (!Tick(State,TEXT("updated_tick"),Updated,Error) ||
        !Tick(State,TEXT("next_due_tick"),Due,Error) || !Tick(State,TEXT("sequence"),Sequence,Error)) return false;
    if (Updated>At || (Due>=0 && Due<=At) || Id(State,WakeKey)==Receipt) return true;
    if (Sequence==MAX_int64) { Error=TEXT("Transport dependency cannot represent another phase."); return false; }
    State->SetStringField(TEXT("timer_kind"),TEXT("wait"));
    PutTick(State,TEXT("wait_start_tick"),At); PutTick(State,TEXT("wait_duration_ticks"),0);
    State->SetBoolField(TEXT("wait_local_duration"),false);
    PutTick(State,TEXT("next_due_tick"),At); PutTick(State,TEXT("sequence"),Sequence+1);
    Put(State,WakeKey,Receipt);
    return Write(Store,Shipment,TEXT("logistics_shipment"),State,Created,At,Error);
}

// A release is observed inside the same canonical transaction as the
// journey's resolution. It only schedules another existing wait; EnterLeg
// must re-evaluate all actual provider, geometry, stock and reservation facts.
bool WakeCapacityWaiters(IOGWorldStore& Store,const FOGEntityId& ReleasingShipment,
    const FOGEntityId& RouteId,const FOGEntityId& Provider,const FString& Pool,
    bool RouteReleased,bool ProviderReleased,const FOGEntityId& Receipt,int64 At,FString& Error)
{
    if (!RouteReleased && !ProviderReleased) return true;
    FOGEntityId After;
    for (;;)
    {
        TArray<FOGEntityId> Shipments; FOGEntityId Next;
        if (!Store.ListShipmentDependencyIdsPage(RouteReleased?RouteId:FOGEntityId(),
            ProviderReleased?Provider:FOGEntityId(),{},true,After,128,Shipments,Next,Error)) return false;
        for (const auto& Shipment:Shipments)
        {
            if (Shipment==ReleasingShipment) continue;
            TSharedPtr<FJsonObject> State; int64 Created=0;
            if (!Read(Store,Shipment,TEXT("logistics_shipment"),State,Created,Error)) return false;
            if (State->GetStringField(TEXT("status"))!=TEXT("awaiting_route")) continue;
            FString Cause,Reason;
            State->TryGetStringField(TEXT("waiting_cause"),Cause);
            State->TryGetStringField(TEXT("waiting_reason"),Reason);
            if (Cause!=TEXT("capacity") && !(Cause.IsEmpty() &&
                Reason==TEXT("Route carrying capacity is committed to other journeys."))) continue;
            const auto WaitingRouteId=Id(State,TEXT("current_route_id"));
            const bool SameRoute=RouteReleased && WaitingRouteId==RouteId;
            const bool SameProvider=ProviderReleased && Id(State,TEXT("provider_id"))==Provider;
            if (!SameRoute && !SameProvider) continue;
            bool Found=false; FOGLogisticsRouteRecord Route;
            if (!Store.TryReadLogisticsRoute(WaitingRouteId,Found,Route,Error)) return false;
            if (!Found || Route.OriginLocationId!=Id(State,TEXT("location_id"))) continue;
            UOGTransportDefinition* Definition=nullptr; FString Unavailable;
            if (!ResolveTransport(Route,Definition,Unavailable)) continue;
            if (!Definition->Plan.bWakeOnCapacityRelease ||
                (!SameRoute && Definition->Plan.CapacityPoolId.ToString()!=Pool)) continue;
            if (!ReconsiderShipmentWait(Store,Shipment,State,Created,TEXT("capacity_wake_receipt_id"),Receipt,At,Error)) return false;
        }
        if (!Next.IsValid()) break;
        if (Next==After || Shipments.IsEmpty()) { Error=TEXT("Shipment dependency paging did not progress."); return false; }
        After=Next;
    }
    return true;
}

bool TransferArmy(IOGWorldStore& Store,const FOGEntityId& MovingArmy,const FOGEntityId& Destination,
    const FOGEntityId& Reinforce,int64 At,FString& Error)
{
    if (!MovingArmy.IsValid()) return true;
    bool Found=false; FOGArmyRecord Army;
    if (!Store.TryReadArmy(MovingArmy,Found,Army,Error) || !Found) return false;
    const auto Origin=Army.LocationId;
    Army.LocationId=Destination;
    if (Army.Headcount>0) Army.State=TEXT("ready");
    for (const auto& Commander:Army.CommanderEntityIds)
    {
        FOGWorldPresenceRecord Presence;
        if (!Store.TryReadWorldPresence(Commander,Found,Presence,Error)) return false;
        if (Found && Presence.LocationId==Origin && Presence.UpdatedWorldTick<=At)
        {
            Presence.LocationId=Destination; Presence.LocalPosition=FVector::ZeroVector; Presence.UpdatedWorldTick=At;
            Presence.MovementContext=TEXT("strategic_transport");
            if (!Store.UpsertWorldPresence(Presence,Error)) return false;
        }
    }
    if (Reinforce.IsValid() && Army.Headcount>0)
    {
        FOGArmyRecord Recipient;
        if (!Store.TryReadArmy(Reinforce,Found,Recipient,Error) || !Found || Recipient.LocationId!=Destination || Recipient.FactionId!=Army.FactionId)
        { if (Error.IsEmpty()) Error=TEXT("Military reinforcement requires a same-faction recipient at the arrival location."); return false; }
        if (Recipient.Headcount>MAX_int64-Army.Headcount) { Error=TEXT("Military reinforcement exceeds aggregate counter representation."); return false; }
        Recipient.Headcount+=Army.Headcount;
        for (const auto& Commander:Army.CommanderEntityIds) Recipient.CommanderEntityIds.AddUnique(Commander);
        TArray<FOGArmyCapabilityRecord> Incoming,Existing;
        if (!Store.ListArmyCapabilities(Army.ArmyId,Incoming,Error) || !Store.ListArmyCapabilities(Recipient.ArmyId,Existing,Error)) return false;
        for (const auto& Contribution:Incoming)
        {
            FOGArmyCapabilityRecord Updated=Contribution; Updated.ArmyId=Recipient.ArmyId;
            const auto* Current=Existing.FindByPredicate([&](const auto& C){return C.CapabilityId==Contribution.CapabilityId;});
            if (Current)
            {
                TSharedPtr<FJsonObject> IncomingState,CurrentState;
                if (!Parse(Contribution.StateJson,IncomingState,Error) || !Parse(Current->StateJson,CurrentState,Error)) return false;
                FString IncomingMerge,CurrentMerge;
                if (!IncomingState->TryGetStringField(TEXT("reinforcement_aggregation"),IncomingMerge) ||
                    !CurrentState->TryGetStringField(TEXT("reinforcement_aggregation"),CurrentMerge) || IncomingMerge!=CurrentMerge)
                { Error=TEXT("Reinforcement capability axes require compatible authored combination rules."); return false; }
                Updated.StateJson=Current->StateJson;
                if (IncomingMerge==TEXT("sum"))
                {
                    if (!FOGLargeNumber::TryAccumulate(Current->Magnitude,Contribution.Magnitude,Updated.Magnitude)) return false;
                }
                else if (IncomingMerge==TEXT("max")) Updated.Magnitude=FOGLargeNumber::Compare(Current->Magnitude,Contribution.Magnitude)>=0 ? Current->Magnitude : Contribution.Magnitude;
                else { Error=TEXT("Reinforcement capability combination rule is unsupported."); return false; }
            }
            if (!Store.UpsertArmyCapability(Updated,Error)) return false;
        }
        Army.Headcount=0; Army.State=TEXT("reinforced"); Army.CommanderEntityIds.Reset();
        if (!Store.UpsertArmy(Recipient,At,Error)) return false;
    }
    return Store.UpsertArmy(Army,At,Error);
}
bool SelectTransportOutcome(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& State,const FOGTransportPlan& Plan,
    const FOGLogisticsRouteRecord& Route,const FOGEntityId& ShipmentId,int64 WorldTick,bool bOffline,
    FOGStrategicRuleContext& Context,bool& Accessible,const FOGTransportOutcomeRule*& Selected,FString& Error)
{
    bool Found=false;
    const auto Status=State->GetStringField(TEXT("status"));
    Context=TransportContext(Route,Id(State,TEXT("owner_id")),Id(State,TEXT("provider_id")),ShipmentId,WorldTick);
    Context.Bindings.Add(TEXT("army"),Id(State,TEXT("moving_army_id")));
    Context.Bindings.Add(TEXT("destination_owner"),Id(State,TEXT("destination_owner_id")));
    Context.Bindings.Add(TEXT("source_owner"),Id(State,TEXT("source_owner_id")));
    Context.Facts->SetBoolField(TEXT("provider_is_moving_army"),Id(State,TEXT("provider_id"))==Id(State,TEXT("moving_army_id")));
    Accessible=false;
    if (!RouteRequirements(Store,Route,Plan,Context,Accessible,Error)) return false;
    bool DestinationPresent=false;
    if (!StockpileAt(Store,Id(State,TEXT("destination_owner_id")),Id(State,TEXT("destination_id")),WorldTick,DestinationPresent,Error)) return false;
    TArray<FOGEntityId> PhysicalItems;
    if (!PhysicalIds(State,PhysicalItems,Error)) return false;
    if (!PhysicalItems.IsEmpty() && !PhysicalStockAt(Store,Id(State,TEXT("destination_owner_id")),
        Id(State,TEXT("destination_id")),WorldTick,DestinationPresent,Error)) return false;
    Accessible&=DestinationPresent;
    FOGLargeNumber PhysicalCapacity,Reserved;
    if (!ProviderCapacity(Store,Plan,Id(State,TEXT("provider_id")),WorldTick,PhysicalCapacity,Error) ||
        !FOGLargeNumber::TryParseExactString(State->GetStringField(TEXT("reserved_load")),Reserved)) return false;
    Accessible&=FOGLargeNumber::Compare(Reserved,PhysicalCapacity)<=0;
    Context.Facts->SetBoolField(TEXT("transport_available"),Accessible);
    Context.Facts->SetBoolField(TEXT("offline"),bOffline);
    Context.Facts->SetStringField(TEXT("shipment_status"),Status);
    TSharedPtr<FJsonObject> RouteState;
    if (!Parse(Route.StateJson,RouteState,Error)) return false;
    TArray<FOGEntityId> InterceptorIds;
    if (RouteState->HasField(TEXT("interceptor_army_ids")) && !Ids(RouteState,TEXT("interceptor_army_ids"),InterceptorIds,Error)) return false;
    TArray<FOGArmyRecord> Interceptors,Escort;
    if (!ReadArmies(Store,InterceptorIds,Interceptors,Error)) return false;
    // Interdiction facts refer to actual forces. A road blockade does not block flight or teleportation without authored counters.
    for (int32 Index=Interceptors.Num()-1;Index>=0;--Index)
    {
        const auto& Army=Interceptors[Index];
        bool CanIntercept=Army.Headcount>0 && Army.State!=TEXT("destroyed") && Army.State!=TEXT("captured");
        if (CanIntercept && !Plan.InterceptorRequirementsJson.IsEmpty())
        {
            auto InterceptorContext=Context; InterceptorContext.ActorId=Army.ArmyId;
            InterceptorContext.Bindings.Add(TEXT("interceptor"),Army.ArmyId);
            if (!Condition(Store,Plan.InterceptorRequirementsJson,InterceptorContext,CanIntercept,Error)) return false;
        }
        else if (CanIntercept) CanIntercept=Army.LocationId==Route.OriginLocationId || Army.LocationId==Route.DestinationLocationId;
        if (!CanIntercept) Interceptors.RemoveAt(Index);
    }
    if (!Interceptors.IsEmpty())
    {
        Context.Bindings.Add(TEXT("interceptor"),Interceptors[0].ArmyId);
        Context.Bindings.Add(TEXT("interceptor_faction"),Interceptors[0].FactionId);
        FOGFactionRecord Faction;
        if (!Store.TryReadFaction(Interceptors[0].FactionId,Found,Faction,Error)) return false;
        if (Found) Context.Bindings.Add(TEXT("interceptor_ruler"),Faction.LeaderRulerId);
    }
    const auto MovingArmy=Id(State,TEXT("moving_army_id"));
    if (MovingArmy.IsValid()) { if (!ReadArmies(Store,{MovingArmy},Escort,Error)) return false; }
    else
    {
        FOGArmyRecord Provider;
        if (!Store.TryReadArmy(Context.ActorId,Found,Provider,Error)) return false;
        if (Found) Escort.Add(Provider);
    }
    Context.Facts->SetNumberField(TEXT("interceptor_count"),Interceptors.Num());
    Selected=nullptr;
    for (const auto& Candidate:Plan.Outcomes)
    {
        bool Eligible=false;
        if (!Condition(Store,Candidate.RequirementsJson,Context,Eligible,Error)) return false;
        if (!Eligible) continue;
        if (Candidate.Outcome==TEXT("delivered") && !Accessible) continue;
        if (!CompareCapabilities(Store,Escort,Interceptors,{},Context,Candidate.InterceptionComparisons,Eligible,Error)) return false;
        if (Eligible) { Selected=&Candidate; break; }
    }
    return true;
}
}

bool FOGCivilizationLogisticsService::MerchantShipmentLimit(const FOGLogisticsRouteRecord& Route,
    const FOGTransportPlan& Plan,const FOGEntityId& Provider,const FOGLargeNumber& UnitLoad,
    int32 Requested,int64 At,int32& Units,FString& Error)
{
    Units=0;
    if (!Store.IsWriteTransactionActive() || Requested<=0 || At<0 || !Provider.IsValid() ||
        !UnitLoad.HasValidExactEncoding() || UnitLoad.GetSign()<=0 || !Route.Capacity.HasValidExactEncoding())
    { Error=TEXT("Merchant cargo requires an exact positive load in its restock transaction."); return false; }
    bool Found=false; FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Provider,Found,Kind,State,Revision,Error)) return false;
    if (!Found) return true;
    FOGLargeNumber OnRoute,InPool,Physical,RouteRoom,PoolRoom;
    if (!ReadCapacityCommitments(Store,Route,Plan,Provider,{},At,OnRoute,InPool,Physical,Error)) return false;
    // A reduced carrying capability can be below the outstanding commitments
    // of an interrupted journey. It cannot authorize another departure.
    if (FOGLargeNumber::Compare(Route.Capacity,OnRoute)<=0 || FOGLargeNumber::Compare(Physical,InPool)<=0) return true;
    if (!FOGLargeNumber::TrySubtract(Route.Capacity,OnRoute,RouteRoom) ||
        !FOGLargeNumber::TrySubtract(Physical,InPool,PoolRoom))
    { Error=TEXT("The remaining transport capacity cannot be represented exactly."); return false; }
    const auto& Room=FOGLargeNumber::Compare(RouteRoom,PoolRoom)<=0?RouteRoom:PoolRoom;
    int64 Low=0,High=Requested;
    while (Low<High)
    {
        const int64 Mid=Low+(High-Low+1)/2;
        int32 Comparison=0;
        if (!FOGLargeNumber::TryCompareIntegerScaled(UnitLoad,Mid,Room,1,Comparison))
        { Error=TEXT("Merchant stock cannot be compared to the exact route capacity."); return false; }
        if (Comparison<=0) Low=Mid;
        else High=Mid-1;
    }
    Units=static_cast<int32>(Low);
    return true;
}

bool FOGCivilizationLogisticsService::ObserveRestoredEndpoint(const FOGEntityId& Site,
    const FOGEntityId& Receipt,int64 At,FString& Error)
{
    FOGWorldSiteGround Ground;
    if (!Store.IsWriteTransactionActive() || !Receipt.IsValid() ||
        !FOGWorldSurfaceService::ReadSupportAt(Store,Site,At,Ground,Error) ||
        Ground.Receipt!=Receipt || Ground.SupportEpoch!=Receipt || Ground.WorldTick!=At || !Ground.CanRealize())
    { if (Error.IsEmpty()) Error=TEXT("Transport needs the actual restoration in its current World transaction."); return false; }
    FOGEntityId After;
    for (;;)
    {
        TArray<FOGEntityId> Shipments; FOGEntityId Next;
        if (!Store.ListShipmentDependencyIdsPage({},{},Site,true,After,128,Shipments,Next,Error)) return false;
        for (const auto& Shipment:Shipments)
        {
            TSharedPtr<FJsonObject> State; int64 Created=0;
            if (!Read(Store,Shipment,TEXT("logistics_shipment"),State,Created,Error)) return false;
            const auto Status=State->GetStringField(TEXT("status"));
            FString WaitCause;
            if ((Status!=TEXT("awaiting_route") && Status!=TEXT("awaiting_outcome")) ||
                !State->TryGetStringField(TEXT("waiting_cause"),WaitCause) || WaitCause!=TEXT("ground")) continue;
            int64 WaitDuration=0;
            if (!Tick(State,TEXT("wait_duration_ticks"),WaitDuration,Error)) return false;
            // A zero-retry plan reserves reconsideration for its owner. A
            // ground event is not the plan's explicit capacity-release grant.
            if (WaitDuration<=0) continue;
            const auto Origin=Id(State,TEXT("location_id"));
            const auto Destination=Id(State,TEXT("leg_destination_id"));
            if (Origin!=Site && Destination!=Site) continue;
            bool Found=false; FOGLogisticsRouteRecord Route;
            if (!Store.TryReadLogisticsRoute(Id(State,TEXT("current_route_id")),Found,Route,Error)) return false;
            if (!Found || Route.OriginLocationId!=Origin || Route.DestinationLocationId!=Destination ||
                !Id(State,TEXT("provider_id")).IsValid() || !Id(State,TEXT("owner_id")).IsValid()) continue;
            // Keep the reservation for a departed leg. An inbound wait must
            // re-evaluate the retained outcome; never re-charge departure.
            if (!ReconsiderShipmentWait(Store,Shipment,State,Created,TEXT("ground_wake_receipt_id"),Receipt,At,Error)) return false;
        }
        if (!Next.IsValid()) return true;
        if (Next==After || Shipments.IsEmpty()) { Error=TEXT("Restored endpoint discovery did not progress."); return false; }
        After=Next;
    }
}

bool FOGCivilizationLogisticsService::SaveAuthoredLogisticsRoute(const FOGLogisticsRouteRecord& Route,
    const FOGEntityId& Provider,int64 WorldTick,FString& Error)
{
    UOGTransportDefinition* Definition=nullptr;
    if (!Provider.IsValid() || !ResolveTransport(Route,Definition,Error)) return false;
    FOGLogisticsRouteRecord Published=Route;
    FOGEntityId OriginTime,DestinationTime;
    FOGRealityGraphService Reality(Store);
    if (!Reality.ResolveLocationRealityTime(Published.OriginLocationId,WorldTick,Published.OriginRealityId,OriginTime,Error) ||
        !Reality.ResolveLocationRealityTime(Published.DestinationLocationId,WorldTick,Published.DestinationRealityId,DestinationTime,Error)) return false;
    Published.RiskBps=Definition->Plan.KnownRiskBps;
    auto Context=TransportContext(Published,Published.OwnerEntityId,Provider,Published.RouteId,WorldTick);
    return SaveLogisticsRoute(Published,WorldTick,
        [&](const FOGEntityId&,const FOGContentId&,const FOGEntityId&,const FOGEntityId&,const FOGEntityId&,const FOGEntityId&,FString& OutError)
        {
            bool Allowed=false;
            FOGLargeNumber ActualCapacity;
            if (!ProviderCapacity(Store,Definition->Plan,Provider,WorldTick,ActualCapacity,OutError)) return false;
            bool Found=false; FOGLogisticsRouteRecord Existing;
            if (!Store.TryReadLogisticsRoute(Published.RouteId,Found,Existing,OutError)) return false;
            if (Found && (Existing.OwnerEntityId!=Published.OwnerEntityId || Existing.OriginLocationId!=Published.OriginLocationId ||
                Existing.DestinationLocationId!=Published.DestinationLocationId || Existing.TransportCapabilityId!=Published.TransportCapabilityId))
            { OutError=TEXT("A retained transport route preserves its owner, endpoints and mechanism; a different connection needs its own identity."); return false; }
            if (Published.Capacity.IsZero()) Published.Capacity=ActualCapacity;
            if (!Published.Capacity.HasValidExactEncoding() || Published.Capacity.GetSign()<0 ||
                FOGLargeNumber::Compare(Published.Capacity,ActualCapacity)>0)
            { OutError=TEXT("Route allocation exceeds its provider's actual authored carrying capability."); return false; }
            if (!RouteRequirements(Store,Published,Definition->Plan,Context,Allowed,OutError)) return false;
            if (!Allowed) OutError=TEXT("Canonical transport capability cannot establish this route.");
            return Allowed;
        },Error);
}

bool FOGCivilizationLogisticsService::StartShipment(const FOGShipmentRequest& Request,int64 WorldTick,
    FOGEntityId& OutShipmentId,int64& OutDueWorldTick,FString& Error)
{
    OutShipmentId={}; OutDueWorldTick=INDEX_NONE; Error.Reset();
    if (!Request.OwnerId.IsValid() || !Request.DestinationOwnerId.IsValid() || !Request.ProviderId.IsValid() ||
        Request.RouteIds.IsEmpty() || (Request.Cargo.IsEmpty() && Request.PhysicalCargo.IsEmpty() && !Request.MovingArmyId.IsValid()) || WorldTick<0 ||
        (Request.ReinforceArmyId.IsValid() && (!Request.MovingArmyId.IsValid() || Request.ReinforceArmyId==Request.MovingArmyId)))
    { Error=TEXT("Shipment requires actual endpoints, capability provider and cargo or military deployment."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString RollbackError; Store.RollbackTransaction(RollbackError); } };
    const FOGEntityId SourceOwner=Request.SourceOwnerId.IsValid() ? Request.SourceOwnerId : Request.OwnerId;
    if (!RequireSourceStockpile(Store,Request.OwnerId,SourceOwner,WorldTick,Error)) return false;
    FOGEntityId FirstOrigin,LastDestination; TSet<FOGEntityId> Used;
    for (const auto& RouteId:Request.RouteIds)
    {
        bool Found=false; FOGLogisticsRouteRecord Route;
        if (!Store.TryReadLogisticsRoute(RouteId,Found,Route,Error) || !Found) return false;
        if (Used.Contains(RouteId) || (LastDestination.IsValid() && LastDestination!=Route.OriginLocationId))
        { Error=TEXT("Shipment route sequence is not a continuous directed physical network."); return false; }
        if (!FirstOrigin.IsValid()) FirstOrigin=Route.OriginLocationId;
        LastDestination=Route.DestinationLocationId; Used.Add(RouteId);
    }
    bool SourcePresent=false,DestinationPresent=false;
    if (!StockpileAt(Store,SourceOwner,FirstOrigin,WorldTick,SourcePresent,Error) ||
        !StockpileAt(Store,Request.DestinationOwnerId,LastDestination,WorldTick,DestinationPresent,Error)) return false;
    if (!Request.PhysicalCargo.IsEmpty() &&
        (!PhysicalStockAt(Store,SourceOwner,FirstOrigin,WorldTick,SourcePresent,Error) ||
         !PhysicalStockAt(Store,Request.DestinationOwnerId,LastDestination,WorldTick,DestinationPresent,Error))) return false;
    if (!SourcePresent || !DestinationPresent)
    { Error=TEXT("The transport network must actually connect its Core or territorial resource stockpiles."); return false; }
    if (Request.MovingArmyId.IsValid())
    {
        bool Found=false; FOGArmyRecord Army;
        if (!Store.TryReadArmy(Request.MovingArmyId,Found,Army,Error) || !Found) return false;
        if (Army.LocationId!=FirstOrigin || Army.Headcount<=0 || Army.State==TEXT("in_transit") || Army.State==TEXT("deployed") || Army.State==TEXT("captured"))
        { Error=TEXT("Military transport requires an available Army at the actual departure location."); return false; }
        Army.State=TEXT("in_transit");
        if (!Store.UpsertArmy(Army,WorldTick,Error)) return false;
    }
    const auto Shipment=FOGEntityId::NewId(); auto State=MakeShared<FJsonObject>();
    State->SetStringField(TEXT("schema"),TEXT("logistics_shipment.v1")); State->SetStringField(TEXT("status"),TEXT("active"));
    Put(State,TEXT("owner_id"),Request.OwnerId); Put(State,TEXT("destination_owner_id"),Request.DestinationOwnerId);
    Put(State,TEXT("source_owner_id"),SourceOwner);
    Put(State,TEXT("provider_id"),Request.ProviderId); Put(State,TEXT("moving_army_id"),Request.MovingArmyId);
    Put(State,TEXT("reinforce_army_id"),Request.ReinforceArmyId); Put(State,TEXT("origin_id"),FirstOrigin);
    Put(State,TEXT("destination_id"),LastDestination); PutIds(State,TEXT("route_ids"),Request.RouteIds);
    PutTick(State,TEXT("created_tick"),WorldTick); PutTick(State,TEXT("sequence"),0);
    PutCargo(State,Request.Cargo);
    const FOGEntityId DepartureReceipt=FOGEntityId::NewId();
    Put(State,TEXT("departure_receipt_id"),DepartureReceipt);
    // The shipment is a real custody entity before a physical item can refer to it.
    if (!Write(Store,Shipment,TEXT("logistics_shipment"),State,WorldTick,WorldTick,Error)) return false;
    TArray<FOGEntityId> PhysicalItems;
    TArray<TSharedPtr<FJsonValue>> PhysicalOrigins;
    TSet<FOGEntityId> SelectedItems;
    for (const auto& Selected:Request.PhysicalCargo)
    {
        bool Found=false; FOGItemInstanceRecord Item;
        if (!Selected.ItemId.IsValid() || Selected.Units<=0 || SelectedItems.Contains(Selected.ItemId) ||
            !Store.TryReadItemInstance(Selected.ItemId,Found,Item,Error) || !Found || Item.OwnerEntityId!=SourceOwner)
        { if (Error.IsEmpty()) Error=TEXT("Physical shipment cargo requires distinct available goods belonging to its actual source."); return false; }
        SelectedItems.Add(Selected.ItemId);
        TArray<FOGEntityId> Received;
        if (!FOGPhysicalItemStack::Take(Store,Item,Shipment,Selected.Units,DepartureReceipt,WorldTick,Received,Error,
            TEXT("last_transport_departure"))) return false;
        PhysicalItems.Append(Received);
        auto Origin=MakeShared<FJsonObject>(); Put(Origin,TEXT("source_item_id"),Item.ItemId);
        Put(Origin,TEXT("legal_source_owner_id"),SourceOwner); PutTick(Origin,TEXT("units"),Selected.Units);
        PutIds(Origin,TEXT("escrow_item_ids"),Received); PhysicalOrigins.Add(MakeShared<FJsonValueObject>(Origin));
    }
    PutIds(State,TEXT("physical_item_ids"),PhysicalItems);
    State->SetArrayField(TEXT("physical_cargo_origins"),PhysicalOrigins);
    if (!Consume(Store,SourceOwner,Request.Cargo,WorldTick,Error) ||
        !EnterLeg(Store,Shipment,State,0,WorldTick,OutDueWorldTick,Error) ||
        !Write(Store,Shipment,TEXT("logistics_shipment"),State,WorldTick,WorldTick,Error)) return false;
    auto Payload=MakeShared<FJsonObject>(); Put(Payload,TEXT("shipment_id"),Shipment); PutCargo(Payload,Request.Cargo);
    Put(Payload,TEXT("owner_id"),Request.OwnerId); Put(Payload,TEXT("provider_id"),Request.ProviderId);
    Put(Payload,TEXT("origin_id"),FirstOrigin); Put(Payload,TEXT("destination_id"),LastDestination);
    Put(Payload,TEXT("moving_army_id"),Request.MovingArmyId);
    PutIds(Payload,TEXT("physical_item_ids"),PhysicalItems); Payload->SetArrayField(TEXT("physical_cargo_origins"),PhysicalOrigins);
    Put(Payload,TEXT("source_owner_id"),SourceOwner); Put(Payload,TEXT("destination_owner_id"),Request.DestinationOwnerId);
    FOGWorldEvent Departure; Departure.EventId=DepartureReceipt; Departure.EventType=TEXT("logistics.departed");
    Departure.PrimaryEntity=Shipment; Departure.WorldTick=WorldTick; Departure.bChronicleEligible=true;
    Departure.PayloadJson=Json(Payload); Departure.RelatedEntities={Request.OwnerId,SourceOwner,Request.DestinationOwnerId,FirstOrigin,LastDestination};
    for (const auto& Item:PhysicalItems) Departure.RelatedEntities.AddUnique(Item);
    if (!Store.AppendWorldEvent(Departure,Error) ||
        !Store.CommitTransaction(Error)) return false;
    Committed=true; OutShipmentId=Shipment; return true;
}

bool FOGCivilizationLogisticsService::RefreshShipmentDeadline(const FOGEntityId& ShipmentId,int64 WorldTick,FString& Error)
{
    TSharedPtr<FJsonObject> State; int64 Created=0,Due=-1,Start=0,Duration=0;
    if (!Read(Store,ShipmentId,TEXT("logistics_shipment"),State,Created,Error) || !Tick(State,TEXT("next_due_tick"),Due,Error)) return false;
    if (Due<0) return true;
    bool Local=false; FString Timer;
    State->TryGetStringField(TEXT("timer_kind"),Timer);
    if (Timer==TEXT("wait"))
    {
        if (!Tick(State,TEXT("wait_start_tick"),Start,Error) || !Tick(State,TEXT("wait_duration_ticks"),Duration,Error)) return false;
        State->TryGetBoolField(TEXT("wait_local_duration"),Local);
    }
    else
    {
        FOGTransportPlan Plan;
        if (!FJsonObjectConverter::JsonObjectStringToUStruct(State->GetStringField(TEXT("plan_json")),&Plan,0,0) ||
            !Tick(State,TEXT("leg_start_tick"),Start,Error)) return false;
        Duration=Plan.DurationTicks; Local=Plan.bLocalDuration;
    }
    if (!Local) return true;
    int64 Projected=0;
    if (WorldTick<Start) return true;
    if (!Deadline(Store,Id(State,TEXT("location_id")),Start,Duration,true,Projected,Error)) return false;
    if (Projected==Due) return true;
    PutTick(State,TEXT("next_due_tick"),Projected);
    return Store.UpsertEntity(ShipmentId,TEXT("logistics_shipment"),Created,Json(State),Error);
}

bool FOGCivilizationLogisticsService::DescribeShipmentConsequences(const FOGEntityId& ShipmentId,int64 WorldTick,bool bOffline,
    TSharedPtr<FJsonObject>& Out,FString& Error)
{
    Out=ConsequenceAssessment({},0,0,false);
    TSharedPtr<FJsonObject> State; int64 Created=0,Due=-1;
    if (!Read(Store,ShipmentId,TEXT("logistics_shipment"),State,Created,Error) || !Tick(State,TEXT("next_due_tick"),Due,Error)) return false;
    const auto Status=State->GetStringField(TEXT("status"));
    if (Due<0 || WorldTick<Due || (Status!=TEXT("active") && Status!=TEXT("interrupted") && Status!=TEXT("awaiting_route") && Status!=TEXT("awaiting_outcome"))) return true;
    bool Found=false; FOGLogisticsRouteRecord Route;
    if (!Store.TryReadLogisticsRoute(Id(State,TEXT("current_route_id")),Found,Route,Error) || !Found) return false;
    FOGTransportPlan Plan;
    TSet<FOGEntityId> Scopes;
    if (Status==TEXT("awaiting_route"))
    {
        UOGTransportDefinition* Definition=nullptr;
        if (!ResolveTransport(Route,Definition,Error)) return false;
        Plan=Definition->Plan;
        auto Context=TransportContext(Route,Id(State,TEXT("owner_id")),Id(State,TEXT("provider_id")),ShipmentId,WorldTick);
        Context.Bindings.Add(TEXT("army"),Id(State,TEXT("moving_army_id")));
        Context.Bindings.Add(TEXT("source_owner"),Id(State,TEXT("source_owner_id")));
        Context.Bindings.Add(TEXT("destination_owner"),Id(State,TEXT("destination_owner_id")));
        Context.Facts->SetBoolField(TEXT("provider_is_moving_army"),Id(State,TEXT("provider_id"))==Id(State,TEXT("moving_army_id")));
        bool Allowed=false,Resources=false,Capacity=false;
        if (!RouteRequirements(Store,Route,Plan,Context,Allowed,Error) ||
            !CanConsume(Store,Id(State,TEXT("owner_id")),Plan.DepartureCosts,WorldTick,Resources,Error)) return false;
        TArray<FOGProjectResourceCost> Cargo;
        if (!ReadCargo(State,Cargo,Error)) return false;
        int64 Headcount=0;
        const auto ArmyId=Id(State,TEXT("moving_army_id"));
        if (ArmyId.IsValid())
        { FOGArmyRecord Army; if (!Store.TryReadArmy(ArmyId,Found,Army,Error) || !Found) return false; Headcount=Army.Headcount; Allowed&=Army.LocationId==Route.OriginLocationId; }
        FOGLargeNumber Load;
        if (!CargoLoad(Store,Plan,Cargo,State,Headcount,Load,Error) ||
            !ReserveCapacity(Store,Route,Plan,Id(State,TEXT("provider_id")),ShipmentId,Load,WorldTick,Capacity,Error)) return false;
        if (Allowed && Resources && Capacity && Plan.DepartureCosts.ContainsByPredicate([](const auto& Cost){return Cost.Amount>0;}))
            Scopes.Add(Id(State,TEXT("owner_id")));
        Out=ConsequenceAssessment(Scopes,Plan.RequestedIrreversibleLossBps,Plan.MaximumOfflineNewLossBps,Plan.bProtectedCollapse);
        return true;
    }
    if (!FJsonObjectConverter::JsonObjectStringToUStruct(State->GetStringField(TEXT("plan_json")),&Plan,0,0)) return false;
    FOGStrategicRuleContext Context; bool Accessible=false; const FOGTransportOutcomeRule* Selected=nullptr;
    if (!SelectTransportOutcome(Store,State,Plan,Route,ShipmentId,WorldTick,bOffline,Context,Accessible,Selected,Error)) return false;
    if (!Selected) return true;
    TArray<FOGProjectResourceCost> Cargo;
    if (!ReadCargo(State,Cargo,Error)) return false;
    if (Cargo.ContainsByPredicate([&](const auto& Item)
        {return Fraction(Item.Amount,Selected->CargoLossBps)>0 || (Item.Amount>0 && (Selected->Outcome==TEXT("lost") || Selected->Outcome==TEXT("captured")));}))
        Scopes.Add(Id(State,TEXT("owner_id")));
    TArray<FOGItemInstanceRecord> Objects;
    if (!ReadPhysicalCargo(Store,ShipmentId,State,WorldTick,Objects,Error)) return false;
    TMap<FOGContentId,int64> ObjectCounts;
    for (const auto& Item:Objects) ++ObjectCounts.FindOrAdd(Item.DefinitionId);
    for (const auto& Count:ObjectCounts)
        if (Fraction(Count.Value,Selected->CargoLossBps)>0 || Selected->Outcome==TEXT("lost") || Selected->Outcome==TEXT("captured"))
            Scopes.Add(Id(State,TEXT("owner_id")));
    const auto ArmyId=Id(State,TEXT("moving_army_id"));
    if (ArmyId.IsValid())
    {
        FOGArmyRecord Army;
        if (!Store.TryReadArmy(ArmyId,Found,Army,Error) || !Found) return false;
        bool Loss=Fraction(Army.Headcount,Selected->MilitaryLossBps)>0 ||
            (Army.Headcount>0 && (Selected->Outcome==TEXT("lost") || Selected->Outcome==TEXT("captured")));
        TArray<FOGArmyCapabilityRecord> Capabilities;
        if (!Selected->MilitaryCapabilityChanges.IsEmpty() && !Store.ListArmyCapabilities(ArmyId,Capabilities,Error)) return false;
        for (const auto& Change:Selected->MilitaryCapabilityChanges)
            if (const auto* Current=Capabilities.FindByPredicate([&](const auto& C){return C.CapabilityId==Change.CapabilityId;}))
                Loss|=Change.RetainedBps<10000 && Current->Magnitude.GetSign()>0;
        if (Loss) { FOGEntityId Owner; if (!ArmyConsequenceOwner(Store,Army,Owner,Error)) return false; Scopes.Add(Owner); }
    }
    if (Selected->Outcome==TEXT("delivered"))
    {
        TArray<FOGEntityId> Routes;
        if (!Ids(State,TEXT("route_ids"),Routes,Error)) return false;
        const int32 Next=static_cast<int32>(State->GetNumberField(TEXT("leg_index")))+1;
        if (Routes.IsValidIndex(Next))
        {
            FOGLogisticsRouteRecord NextRoute; UOGTransportDefinition* Definition=nullptr;
            if (!Store.TryReadLogisticsRoute(Routes[Next],Found,NextRoute,Error) || !Found || !ResolveTransport(NextRoute,Definition,Error)) return false;
            if (Definition->Plan.DepartureCosts.ContainsByPredicate([](const auto& Cost){return Cost.Amount>0;})) Scopes.Add(Id(State,TEXT("owner_id")));
        }
    }
    Out=ConsequenceAssessment(Scopes,Plan.RequestedIrreversibleLossBps,Plan.MaximumOfflineNewLossBps,Plan.bProtectedCollapse);
    Out->SetStringField(TEXT("outcome"),Selected->Outcome.ToString()); return true;
}

bool FOGCivilizationLogisticsService::AdvanceShipment(const FOGEntityId& ShipmentId,int64 WorldTick,bool bOffline,
    int64& OutNextDueWorldTick,FString& OutOutcomeJson,FString& Error)
{
    OutNextDueWorldTick=INDEX_NONE; OutOutcomeJson=TEXT("{\"effects_applied\":false}"); Error.Reset();
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString RollbackError; Store.RollbackTransaction(RollbackError); } };
    TSharedPtr<FJsonObject> State; int64 Created=0,Updated=0,Due=0,Started=0,Sequence=0;
    if (!Read(Store,ShipmentId,TEXT("logistics_shipment"),State,Created,Error) || !Tick(State,TEXT("updated_tick"),Updated,Error) ||
        !Tick(State,TEXT("next_due_tick"),Due,Error) || !Tick(State,TEXT("leg_start_tick"),Started,Error) || !Tick(State,TEXT("sequence"),Sequence,Error)) return false;
    if (WorldTick<Updated) { Error=TEXT("Logistics execution cannot reverse retained chronology."); return false; }
    const auto Status=State->GetStringField(TEXT("status"));
    if (Status!=TEXT("active") && Status!=TEXT("interrupted") && Status!=TEXT("awaiting_route") && Status!=TEXT("awaiting_outcome"))
    {
        State->TryGetStringField(TEXT("last_outcome_json"),OutOutcomeJson);
        TSharedPtr<FJsonObject> Previous;
        if (!Parse(OutOutcomeJson,Previous,Error)) return false;
        Previous->SetBoolField(TEXT("effects_applied"),false); OutOutcomeJson=Json(Previous);
        if (!Store.CommitTransaction(Error)) return false; Committed=true; return true;
    }
    // A cancelled or superseded clock entry cannot bypass an explicit wait.
    if (Due<0 || WorldTick<Due) { OutNextDueWorldTick=Due; if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    if (Status==TEXT("awaiting_route"))
    {
        const int32 Leg=static_cast<int32>(State->GetNumberField(TEXT("leg_index")));
        if (Sequence==MAX_int64) { Error=TEXT("Transport historical sequence is exhausted."); return false; }
        if (!EnterLeg(Store,ShipmentId,State,Leg,WorldTick,OutNextDueWorldTick,Error,true)) return false;
        PutTick(State,TEXT("sequence"),Sequence+1);
        auto Payload=MakeShared<FJsonObject>(); Put(Payload,TEXT("shipment_id"),ShipmentId);
        Payload->SetStringField(TEXT("outcome"),State->GetStringField(TEXT("status"))==TEXT("active") ? TEXT("resumed") : TEXT("awaiting_route"));
        FOGTransportPlan CurrentPlan;
        bool EffectsApplied=false;
        if (State->GetStringField(TEXT("status"))==TEXT("active"))
        {
            if (!FJsonObjectConverter::JsonObjectStringToUStruct(State->GetStringField(TEXT("plan_json")),&CurrentPlan,0,0)) return false;
            EffectsApplied=CurrentPlan.DepartureCosts.ContainsByPredicate([](const auto& Cost){return Cost.Amount>0;});
        }
        Payload->SetBoolField(TEXT("effects_applied"),EffectsApplied);
        FOGEntityId EventId; OutOutcomeJson=Json(Payload);
        if (!Emit(Store,TEXT("logistics.route_wait"),ShipmentId,WorldTick,Payload,{Id(State,TEXT("owner_id"))},EventId,Error) ||
            !Write(Store,ShipmentId,TEXT("logistics_shipment"),State,Created,WorldTick,Error) || !Store.CommitTransaction(Error)) return false;
        Committed=true; return true;
    }
    FOGTransportPlan Plan;
    if (!FJsonObjectConverter::JsonObjectStringToUStruct(State->GetStringField(TEXT("plan_json")),&Plan,0,0))
    { Error=TEXT("Shipment transport plan cannot be recovered."); return false; }
    bool Found=false; FOGLogisticsRouteRecord Route;
    if (!Store.TryReadLogisticsRoute(Id(State,TEXT("current_route_id")),Found,Route,Error) || !Found) return false;
    // Route edits must not teleport an already departed shipment to a different endpoint.
    if (Route.OriginLocationId!=Id(State,TEXT("location_id")) || Route.DestinationLocationId!=Id(State,TEXT("leg_destination_id")))
    { Error=TEXT("Route endpoints changed while a shipment retained their physical journey."); return false; }
    if (Status==TEXT("active"))
    {
        int64 ReprojectedDue=0;
        if (!Deadline(Store,Route.OriginLocationId,Started,Plan.DurationTicks,Plan.bLocalDuration,ReprojectedDue,Error)) return false;
        if (WorldTick<ReprojectedDue)
        {
            OutNextDueWorldTick=ReprojectedDue; PutTick(State,TEXT("next_due_tick"),ReprojectedDue);
            if (!Write(Store,ShipmentId,TEXT("logistics_shipment"),State,Created,WorldTick,Error) || !Store.CommitTransaction(Error)) return false;
            Committed=true; return true;
        }
    }
    FOGStrategicRuleContext Context; bool Accessible=false;
    const FOGTransportOutcomeRule* Selected=nullptr;
    if (!SelectTransportOutcome(Store,State,Plan,Route,ShipmentId,WorldTick,bOffline,Context,Accessible,Selected,Error)) return false;
    const auto MovingArmy=Id(State,TEXT("moving_army_id"));
    const auto PreviousProvider=Id(State,TEXT("provider_id"));
    const FString PreviousPool=State->GetStringField(TEXT("capacity_pool_id"));
    FOGLargeNumber PreviousReservation;
    if (!FOGLargeNumber::TryParseExactString(State->GetStringField(TEXT("reserved_load")),PreviousReservation) ||
        PreviousReservation.GetSign()<0)
    { Error=TEXT("Transport cannot release an unproved reservation."); return false; }
    if (!Selected)
    {
        State->SetStringField(TEXT("status"),TEXT("awaiting_outcome"));
        bool Origin=true,Destination=true;
        Context.Facts->TryGetBoolField(TEXT("origin_supported"),Origin);
        Context.Facts->TryGetBoolField(TEXT("destination_supported"),Destination);
        State->SetStringField(TEXT("waiting_cause"),!Origin || !Destination?TEXT("ground"):TEXT("conditions"));
        State->SetStringField(TEXT("timer_kind"),TEXT("wait")); PutTick(State,TEXT("wait_start_tick"),WorldTick);
        PutTick(State,TEXT("wait_duration_ticks"),Plan.AvailabilityRetryTicks); State->SetBoolField(TEXT("wait_local_duration"),Plan.bLocalDuration);
        State->SetStringField(TEXT("waiting_reason"),TEXT("No authored transport outcome matches the actual route, capacity and interception state."));
        if (Plan.AvailabilityRetryTicks>0 && !Deadline(Store,Route.OriginLocationId,WorldTick,
            Plan.AvailabilityRetryTicks,Plan.bLocalDuration,OutNextDueWorldTick,Error)) return false;
        PutTick(State,TEXT("next_due_tick"),OutNextDueWorldTick);
        auto Payload=MakeShared<FJsonObject>(); Put(Payload,TEXT("shipment_id"),ShipmentId);
        Payload->SetStringField(TEXT("outcome"),TEXT("unresolved")); Payload->SetObjectField(TEXT("facts"),Context.Facts);
        Payload->SetBoolField(TEXT("effects_applied"),false);
        FOGEntityId EventId; OutOutcomeJson=Json(Payload); State->SetStringField(TEXT("last_outcome_json"),OutOutcomeJson);
        if (!Emit(Store,TEXT("logistics.unresolved"),ShipmentId,WorldTick,Payload,{Route.RouteId},EventId,Error) ||
            !Write(Store,ShipmentId,TEXT("logistics_shipment"),State,Created,WorldTick,Error) || !Store.CommitTransaction(Error)) return false;
        Committed=true; return true;
    }
    TArray<FOGProjectResourceCost> Cargo;
    if (!ReadCargo(State,Cargo,Error)) return false;
    State->RemoveField(TEXT("waiting_cause")); State->RemoveField(TEXT("waiting_reason"));
    auto Payload=MakeShared<FJsonObject>(); Put(Payload,TEXT("shipment_id"),ShipmentId); Put(Payload,TEXT("route_id"),Route.RouteId);
    PutTick(Payload,TEXT("sequence"),Sequence); Payload->SetStringField(TEXT("outcome"),Selected->Outcome.ToString());
    Payload->SetBoolField(TEXT("offline"),bOffline); PutCargo(Payload,Cargo);
    const FOGEntityId ResolutionReceipt=FOGEntityId::NewId();
    TArray<FOGEntityId> PhysicalBefore;
    if (!PhysicalIds(State,PhysicalBefore,Error)) return false;
    PutIds(Payload,TEXT("physical_item_ids_before"),PhysicalBefore);
    TArray<TSharedPtr<FJsonValue>> Losses;
    bool EffectsApplied=false;
    if (!ResolvePhysicalCargo(Store,ShipmentId,State,*Selected,ResolutionReceipt,WorldTick,Payload,EffectsApplied,Error)) return false;
    EffectsApplied|=!PhysicalBefore.IsEmpty() && Selected->Outcome==TEXT("captured");
    for (auto& Item:Cargo)
    {
        const int64 Lost=Fraction(Item.Amount,Selected->CargoLossBps); Item.Amount-=Lost;
        EffectsApplied|=Lost>0 || (Item.Amount>0 && (Selected->Outcome==TEXT("lost") || Selected->Outcome==TEXT("captured")));
        auto Loss=MakeShared<FJsonObject>(); Loss->SetStringField(TEXT("resource_id"),Item.ResourceId.ToString()); PutTick(Loss,TEXT("amount"),Lost);
        Losses.Add(MakeShared<FJsonValueObject>(Loss));
    }
    Payload->SetArrayField(TEXT("cargo_losses"),Losses);
    if (MovingArmy.IsValid())
    {
        FOGArmyRecord Army;
        if (!Store.TryReadArmy(MovingArmy,Found,Army,Error) || !Found) return false;
        const auto BeforeHeadcount=Army.Headcount; const auto BeforeState=Army.State;
        FOGMilitaryArmyConsequence Change; Change.CasualtyBps=Selected->MilitaryLossBps;
        Change.Capabilities=Selected->MilitaryCapabilityChanges;
        if (Selected->Outcome==TEXT("lost")) Change.State=TEXT("missing");
        if (Selected->Outcome==TEXT("captured")) Change.State=TEXT("captured");
        TSharedPtr<FJsonObject> Evidence;
        if (!ChangeArmy(Store,Army,Change,WorldTick,Evidence,Error)) return false;
        EffectsApplied|=Army.Headcount<BeforeHeadcount ||
            (Army.State!=BeforeState && (Army.State==TEXT("missing") || Army.State==TEXT("captured") || Army.State==TEXT("destroyed"))) ||
            Change.Capabilities.ContainsByPredicate([](const auto& C){return C.RetainedBps<10000;});
        Payload->SetObjectField(TEXT("military_consequence"),Evidence);
    }
    PutCargo(State,Cargo);
    int64 RemainingHeadcount=0;
    if (MovingArmy.IsValid())
    {
        FOGArmyRecord Remaining;
        if (!Store.TryReadArmy(MovingArmy,Found,Remaining,Error) || !Found) return false;
        RemainingHeadcount=Remaining.Headcount;
    }
    FOGLargeNumber RemainingLoad;
    if (!CargoLoad(Store,Plan,Cargo,State,RemainingHeadcount,RemainingLoad,Error)) return false;
    State->SetStringField(TEXT("reserved_load"),RemainingLoad.ToExactString());
    if (Selected->Outcome==TEXT("delayed") || Selected->Outcome==TEXT("interrupted"))
    {
        if (Selected->DelayTicks<=0) { Error=TEXT("Interrupted transport requires an authored re-evaluation duration."); return false; }
        if (!Deadline(Store,Route.OriginLocationId,WorldTick,Selected->DelayTicks,Plan.bLocalDuration,OutNextDueWorldTick,Error)) return false;
        State->SetStringField(TEXT("status"),TEXT("interrupted")); PutTick(State,TEXT("next_due_tick"),OutNextDueWorldTick);
        State->SetStringField(TEXT("timer_kind"),TEXT("wait")); PutTick(State,TEXT("wait_start_tick"),WorldTick);
        PutTick(State,TEXT("wait_duration_ticks"),Selected->DelayTicks); State->SetBoolField(TEXT("wait_local_duration"),Plan.bLocalDuration);
    }
    else if (Selected->Outcome==TEXT("delivered"))
    {
        if (!Accessible) { Error=TEXT("Shipment cannot arrive through a capability whose actual conditions no longer hold."); return false; }
        const int32 Leg=static_cast<int32>(State->GetNumberField(TEXT("leg_index")));
        TArray<FOGEntityId> Routes;
        if (!Ids(State,TEXT("route_ids"),Routes,Error)) return false;
        const bool Final=!Routes.IsValidIndex(Leg+1);
        if (!TransferArmy(Store,MovingArmy,Route.DestinationLocationId,Final ? Id(State,TEXT("reinforce_army_id")) : FOGEntityId(),WorldTick,Error)) return false;
        if (Final)
        {
            for (const auto& Item:Cargo) if (!Credit(Store,Id(State,TEXT("destination_owner_id")),Item.ResourceId,Item.Amount,WorldTick,Error)) return false;
            if (!DeliverPhysicalCargo(Store,ShipmentId,State,Id(State,TEXT("destination_owner_id")),ResolutionReceipt,WorldTick,Payload,Error)) return false;
            PutCargo(State,{});
            State->SetStringField(TEXT("status"),TEXT("delivered")); PutTick(State,TEXT("next_due_tick"),INDEX_NONE);
            State->SetStringField(TEXT("reserved_load"),TEXT("0")); Put(State,TEXT("location_id"),Route.DestinationLocationId);
        }
        else
        {
            if (MovingArmy.IsValid())
            {
                FOGArmyRecord Army;
                if (!Store.TryReadArmy(MovingArmy,Found,Army,Error) || !Found) return false;
                if (Army.Headcount>0) Army.State=TEXT("in_transit");
                if (!Store.UpsertArmy(Army,WorldTick,Error)) return false;
            }
            State->SetStringField(TEXT("status"),TEXT("active"));
            if (!EnterLeg(Store,ShipmentId,State,Leg+1,WorldTick,OutNextDueWorldTick,Error,true)) return false;
            if (State->GetStringField(TEXT("status"))==TEXT("active"))
            {
                FOGTransportPlan NextPlan;
                if (!FJsonObjectConverter::JsonObjectStringToUStruct(State->GetStringField(TEXT("plan_json")),&NextPlan,0,0)) return false;
                EffectsApplied|=NextPlan.DepartureCosts.ContainsByPredicate([](const auto& Cost){return Cost.Amount>0;});
            }
        }
    }
    else
    {
        FOGEntityId Recipient;
        bool ReturnedToOrigin=Selected->Outcome==TEXT("returned") && Route.OriginLocationId==Id(State,TEXT("origin_id"));
        TArray<FOGEntityId> PhysicalRemaining;
        if (!PhysicalIds(State,PhysicalRemaining,Error)) return false;
        if (ReturnedToOrigin && !PhysicalRemaining.IsEmpty())
        {
            bool Present=false;
            if (!PhysicalStockAt(Store,Id(State,TEXT("source_owner_id")),Route.OriginLocationId,WorldTick,Present,Error)) return false;
            ReturnedToOrigin=Present;
        }
        if (ReturnedToOrigin) Recipient=Id(State,TEXT("source_owner_id"));
        if (Selected->Outcome==TEXT("captured")) Recipient=FOGStrategicRuleExecution::ResolveEntity(Selected->CaptureOwnerBinding.ToString(),Context);
        if (Selected->Outcome==TEXT("captured") && !Recipient.IsValid())
        { Error=TEXT("Captured cargo has no actual canonical captor."); return false; }
        if (Recipient.IsValid()) for (const auto& Item:Cargo) if (!Credit(Store,Recipient,Item.ResourceId,Item.Amount,WorldTick,Error)) return false;
        if (Recipient.IsValid())
        {
            FOGEntityId PhysicalRecipient=Recipient;
            if (Selected->Outcome==TEXT("captured") && !PhysicalRemaining.IsEmpty())
            {
                bool Present=false;
                if (!PhysicalStockAt(Store,Recipient,Route.OriginLocationId,WorldTick,Present,Error)) return false;
                if (!Present && !PhysicalStockAt(Store,Recipient,Route.DestinationLocationId,WorldTick,Present,Error)) return false;
                if (!Present)
                {
                    // Property is held by the actual intercepting force, not teleported into its distant ruler's pocket.
                    PhysicalRecipient=Context.Bindings.FindRef(TEXT("interceptor"));
                    if (!PhysicalRecipient.IsValid())
                    { Error=TEXT("Captured physical goods require an actual intercepting custodian."); return false; }
                }
                Put(Payload,TEXT("physical_recipient_id"),PhysicalRecipient);
            }
            if (!DeliverPhysicalCargo(Store,ShipmentId,State,PhysicalRecipient,ResolutionReceipt,WorldTick,Payload,Error)) return false;
            PutCargo(State,{});
        }
        if (Selected->Outcome==TEXT("returned") && !TransferArmy(Store,MovingArmy,Route.OriginLocationId,{},WorldTick,Error)) return false;
        State->SetStringField(TEXT("status"),Selected->Outcome==TEXT("returned") && !ReturnedToOrigin ? TEXT("returned_to_waypoint") : Selected->Outcome.ToString());
        PutTick(State,TEXT("next_due_tick"),INDEX_NONE);
        State->SetStringField(TEXT("reserved_load"),TEXT("0"));
        if (Selected->Outcome==TEXT("returned")) Put(State,TEXT("location_id"),Route.OriginLocationId);
        if (Recipient.IsValid()) Put(Payload,TEXT("recipient_id"),Recipient);
    }
    if (Sequence==MAX_int64) { Error=TEXT("Transport historical sequence is exhausted."); return false; }
    PutTick(State,TEXT("sequence"),Sequence+1);
    Payload->SetBoolField(TEXT("effects_applied"),EffectsApplied);
    OutOutcomeJson=Json(Payload); State->SetStringField(TEXT("last_outcome_json"),OutOutcomeJson);
    TArray<FOGEntityId> Related={Route.RouteId,Id(State,TEXT("owner_id")),Route.OriginLocationId,Route.DestinationLocationId};
    if (MovingArmy.IsValid()) Related.Add(MovingArmy);
    for (const auto& Item:PhysicalBefore) Related.AddUnique(Item);
    FOGWorldEvent Event; Event.EventId=ResolutionReceipt; Event.EventType=TEXT("logistics.resolved");
    Event.PrimaryEntity=ShipmentId; Event.WorldTick=WorldTick; Event.bChronicleEligible=true;
    Event.RelatedEntities=MoveTemp(Related); Event.PayloadJson=OutOutcomeJson;
    if (!Store.AppendWorldEvent(Event,Error) ||
        !Write(Store,ShipmentId,TEXT("logistics_shipment"),State,Created,WorldTick,Error)) return false;
    if (PreviousReservation.GetSign()>0)
    {
        const auto CurrentStatus=State->GetStringField(TEXT("status"));
        const bool Holds=CurrentStatus==TEXT("active") || CurrentStatus==TEXT("interrupted") || CurrentStatus==TEXT("awaiting_outcome");
        FOGLargeNumber CurrentReservation;
        if (Holds && (!FOGLargeNumber::TryParseExactString(State->GetStringField(TEXT("reserved_load")),CurrentReservation) ||
            CurrentReservation.GetSign()<0)) return false;
        const bool Smaller=FOGLargeNumber::Compare(CurrentReservation,PreviousReservation)<0;
        const bool RouteReleased=!Holds || Id(State,TEXT("current_route_id"))!=Route.RouteId || Smaller;
        const bool PoolReleased=!Holds || State->GetStringField(TEXT("capacity_pool_id"))!=PreviousPool || Smaller;
        if (!WakeCapacityWaiters(Store,ShipmentId,Route.RouteId,PreviousProvider,PreviousPool,RouteReleased,PoolReleased,
            ResolutionReceipt,WorldTick,Error)) return false;
    }
    if (!Store.CommitTransaction(Error)) return false;
    Committed=true; return true;
}

bool FOGCivilizationLogisticsService::RerouteShipment(const FOGEntityId& ShipmentId,const FOGEntityId& Owner,
    const TArray<FOGEntityId>& Routes,const FOGEntityId& DestinationOwner,int64 WorldTick,
    int64& OutNextDueWorldTick,FString& Error)
{
    OutNextDueWorldTick=INDEX_NONE; Error.Reset();
    if (Routes.IsEmpty() || !DestinationOwner.IsValid() || WorldTick<0)
    { Error=TEXT("Rerouting requires an actual onward network and destination resource owner."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString RollbackError; Store.RollbackTransaction(RollbackError); } };
    TSharedPtr<FJsonObject> State; int64 Created=0,Updated=0;
    if (!Read(Store,ShipmentId,TEXT("logistics_shipment"),State,Created,Error) || !Tick(State,TEXT("updated_tick"),Updated,Error)) return false;
    const auto Status=State->GetStringField(TEXT("status"));
    if (Id(State,TEXT("owner_id"))!=Owner || WorldTick<Updated ||
        (Status!=TEXT("awaiting_route") && Status!=TEXT("returned_to_waypoint")))
    { Error=TEXT("Only its actual owner can reroute cargo retained at a resolved physical waypoint."); return false; }
    const auto Waypoint=Id(State,TEXT("location_id")); FOGEntityId Last=Waypoint;
    TSet<FOGEntityId> Unique;
    bool Found=false;
    for (const auto& RouteId:Routes)
    {
        FOGLogisticsRouteRecord Route;
        if (!Store.TryReadLogisticsRoute(RouteId,Found,Route,Error) || !Found) return false;
        if (Unique.Contains(RouteId) || Route.OriginLocationId!=Last)
        { Error=TEXT("An onward route must start at the actual waypoint and retain a continuous physical path."); return false; }
        Last=Route.DestinationLocationId; Unique.Add(RouteId);
    }
    bool DestinationPresent=false;
    if (!StockpileAt(Store,DestinationOwner,Last,WorldTick,DestinationPresent,Error)) return false;
    TArray<FOGEntityId> PhysicalItems;
    if (!PhysicalIds(State,PhysicalItems,Error)) return false;
    if (!PhysicalItems.IsEmpty() && !PhysicalStockAt(Store,DestinationOwner,Last,WorldTick,DestinationPresent,Error)) return false;
    if (!DestinationPresent) { Error=TEXT("The new destination stockpile is not reached by this network."); return false; }
    const auto ArmyId=Id(State,TEXT("moving_army_id"));
    if (ArmyId.IsValid())
    {
        FOGArmyRecord Army;
        if (!Store.TryReadArmy(ArmyId,Found,Army,Error) || !Found) return false;
        if (Army.LocationId!=Waypoint || Army.Headcount<=0 || Army.State==TEXT("captured") || Army.State==TEXT("destroyed") ||
            Army.State==TEXT("deployed") || (Status==TEXT("returned_to_waypoint") && Army.State==TEXT("in_transit")))
        { Error=TEXT("The military detachment is no longer available at the retained shipment waypoint."); return false; }
        Army.State=TEXT("in_transit"); if (!Store.UpsertArmy(Army,WorldTick,Error)) return false;
    }
    auto Payload=MakeShared<FJsonObject>(); Put(Payload,TEXT("shipment_id"),ShipmentId); Put(Payload,TEXT("waypoint_id"),Waypoint);
    Put(Payload,TEXT("previous_destination_id"),Id(State,TEXT("destination_id")));
    Put(Payload,TEXT("destination_id"),Last); PutIds(Payload,TEXT("route_ids"),Routes);
    PutIds(State,TEXT("route_ids"),Routes); Put(State,TEXT("destination_id"),Last); Put(State,TEXT("destination_owner_id"),DestinationOwner);
    // Existing cargo stays in the same escrow; it is neither credited nor charged again.
    int64 Sequence=0;
    if (!Tick(State,TEXT("sequence"),Sequence,Error) || Sequence<0 || Sequence==MAX_int64)
    { Error=TEXT("This shipment cannot retain another route phase."); return false; }
    if (!EnterLeg(Store,ShipmentId,State,0,WorldTick,OutNextDueWorldTick,Error,true)) return false;
    PutTick(State,TEXT("sequence"),Sequence+1);
    FOGEntityId EventId;
    if (!Write(Store,ShipmentId,TEXT("logistics_shipment"),State,Created,WorldTick,Error) ||
        !Emit(Store,TEXT("logistics.rerouted"),ShipmentId,WorldTick,Payload,{Owner,Waypoint,Last},EventId,Error) ||
        !Store.CommitTransaction(Error)) return false;
    Committed=true; return true;
}

bool FOGCivilizationLogisticsService::FindTransportPath(const FOGEntityId& Owner,const FOGEntityId& Provider,
    const FOGEntityId& Origin,const FOGEntityId& Destination,int64 WorldTick,TArray<FOGEntityId>& OutRouteIds,FString& Error)
{
    OutRouteIds.Reset(); Error.Reset();
    if (!Origin.IsValid() || !Destination.IsValid() || WorldTick<0) { Error=TEXT("Transport path endpoints are invalid."); return false; }
    if (Origin==Destination) return true;
    TArray<FOGLogisticsRouteRecord> Routes;
    if (!Store.ListLogisticsRoutesByOwner(Owner,Routes,Error)) return false;
    // Stable adjacency lists avoid visiting every unrelated route at every
    // settlement in a network. Keep the existing actual capability tests.
    Routes.Sort([](const FOGLogisticsRouteRecord& A,const FOGLogisticsRouteRecord& B)
    { return A.RouteId.ToString()<B.RouteId.ToString(); });
    TMap<FOGEntityId,TArray<int32>> Outgoing;
    for (int32 Index=0;Index<Routes.Num();++Index) Outgoing.FindOrAdd(Routes[Index].OriginLocationId).Add(Index);
    TMap<FOGEntityId,int64> Arrival; TMap<FOGEntityId,int32> Previous; TSet<FOGEntityId> Settled;
    Arrival.Add(Origin,WorldTick);
    for (;;)
    {
        FOGEntityId Current; int64 CurrentTick=MAX_int64;
        for (const auto& Candidate:Arrival)
            if (!Settled.Contains(Candidate.Key) && (!Current.IsValid() || Candidate.Value<CurrentTick ||
                (Candidate.Value==CurrentTick && Candidate.Key.ToString()<Current.ToString())))
            { Current=Candidate.Key; CurrentTick=Candidate.Value; }
        if (!Current.IsValid()) { Error=TEXT("No currently viable transport network connects the requested locations."); return false; }
        if (Current==Destination) break;
        Settled.Add(Current);
        const auto* Edges=Outgoing.Find(Current);
        if (!Edges) continue;
        for (const int32 Index:*Edges)
        {
            const auto& Route=Routes[Index];
            if (Settled.Contains(Route.DestinationLocationId)) continue;
            UOGTransportDefinition* Definition=nullptr; FString Unavailable;
            if (!ResolveTransport(Route,Definition,Unavailable)) continue;
            auto Context=TransportContext(Route,Owner,Provider,{},WorldTick); bool Allowed=false;
            if (!RouteRequirements(Store,Route,Definition->Plan,Context,Allowed,Error)) return false;
            if (!Allowed) continue;
            int64 CandidateArrival=0;
            if (!Deadline(Store,Route.OriginLocationId,CurrentTick,Definition->Plan.DurationTicks,Definition->Plan.bLocalDuration,CandidateArrival,Error)) return false;
            const int64* Existing=Arrival.Find(Route.DestinationLocationId);
            if (!Existing || CandidateArrival<*Existing)
            { Arrival.Add(Route.DestinationLocationId,CandidateArrival); Previous.Add(Route.DestinationLocationId,Index); }
        }
    }
    FOGEntityId Current=Destination;
    while (Current!=Origin)
    {
        const int32* Index=Previous.Find(Current);
        if (!Index) { Error=TEXT("Transport path predecessor was not retained."); return false; }
        OutRouteIds.Insert(Routes[*Index].RouteId,0); Current=Routes[*Index].OriginLocationId;
    }
    return true;
}

namespace
{
bool BeginLogisticsRead(IOGWorldStore& Store,int64 At,FOGCanonicalReadStamp& Stamp,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || At<0 || !Store.IsOpen() || Store.IsWriteTransactionActive() || !Store.TryGetCanonicalReadStamp(Stamp))
    { Error=TEXT("Logistics review requires stable current canonical state."); return false; }
    return true;
}
bool FinishLogisticsRead(IOGWorldStore& Store,const FOGCanonicalReadStamp& Before,FString& Error)
{
    FOGCanonicalReadStamp After;
    if (!Store.TryGetCanonicalReadStamp(After) || Before!=After)
    { Error=TEXT("The World changed during logistics review."); return false; }
    return true;
}
bool AggregateLogisticsResources(const TArray<FOGProjectResourceCost>& In,TArray<FOGProjectResourceCost>& Out,FString& Error)
{
    Out.Reset(); TMap<FOGContentId,int64> Totals;
    for (const auto& Cost:In)
    {
        int64& Amount=Totals.FindOrAdd(Cost.ResourceId);
        if (!Cost.ResourceId.IsValid() || Cost.Amount<0 || Amount>MAX_int64-Cost.Amount)
        { Error=TEXT("Shipment resource amounts cannot be represented exactly."); return false; }
        Amount+=Cost.Amount;
    }
    TArray<FOGContentId> Keys; Totals.GetKeys(Keys); Keys.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Key:Keys)
        if (Totals.FindChecked(Key)>0) { FOGProjectResourceCost Cost; Cost.ResourceId=Key; Cost.Amount=Totals.FindChecked(Key); Out.Add(Cost); }
    return true;
}
}

bool FOGLogisticsManagement::ReviewResourceShipment(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGShipmentRequest& Request,int64 At,FOGLogisticsDepartureReview& Out,FString& Error)
{
    if (!Request.PhysicalCargo.IsEmpty() || Request.MovingArmyId.IsValid() || Request.ReinforceArmyId.IsValid())
    { Out={}; Error=TEXT("This review is for resource-only cargo."); return false; }
    return ReviewShipment(Store,Host,Request,At,Out,Error);
}

bool FOGLogisticsManagement::ReviewShipment(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGShipmentRequest& Request,int64 At,FOGLogisticsDepartureReview& Out,FString& Error)
{
    Out=FOGLogisticsDepartureReview(); FOGCanonicalReadStamp Stamp;
    if (!BeginLogisticsRead(Store,At,Stamp,Error)) return false;
    if (!Request.OwnerId.IsValid() || !Request.ProviderId.IsValid() || !Request.DestinationOwnerId.IsValid() ||
        Request.RouteIds.IsEmpty() || (Request.ReinforceArmyId.IsValid() &&
            (!Request.MovingArmyId.IsValid() || Request.ReinforceArmyId==Request.MovingArmyId)))
    { Error=TEXT("A shipment requires distinct, valid participants and a route."); return false; }
    const FOGEntityId Source=Request.SourceOwnerId.IsValid()?Request.SourceOwnerId:Request.OwnerId;
    if (!RequireSourceStockpile(Store,Request.OwnerId,Source,At,Error)) return false;
    FOGLogisticsDepartureReview Candidate; Candidate.OwnerId=Request.OwnerId; Candidate.ProviderId=Request.ProviderId;
    Candidate.SourceOwnerId=Source; Candidate.DestinationOwnerId=Request.DestinationOwnerId; Candidate.bMayRequest=true;
    const auto Block=[&](FName Reason)
    { if (Candidate.bMayRequest) Candidate.BlockedReason=Reason; Candidate.bMayRequest=false; };
    auto Witness=MakeShared<FJsonObject>(); Put(Witness,TEXT("owner"),Request.OwnerId); Put(Witness,TEXT("provider"),Request.ProviderId);
    Put(Witness,TEXT("source_owner"),Source); Put(Witness,TEXT("destination_owner"),Request.DestinationOwnerId);
    Witness->SetStringField(TEXT("epoch"),LexToString(Stamp.DatabaseEpoch));
    // Measure the reviewed entities, balances, capacity and route facts.
    // Generic revisions also change for unrelated updates to these entities.
    for (const auto& Id:{Request.ProviderId,Source,Request.DestinationOwnerId})
    {
        bool Found=false; FName Kind; FString State; int64 Revision=0;
        if (!Store.TryReadEntity(Id,Found,Kind,State,Revision,Error)) return false;
        if (!Found) { Error=TEXT("A shipment participant is no longer available."); return false; }
        Witness->SetStringField(Id.ToString(),Kind.ToString());
    }
    TArray<FOGProjectResourceCost> Cargo;
    if (!AggregateLogisticsResources(Request.Cargo,Cargo,Error) ||
        (Cargo.IsEmpty() && Request.PhysicalCargo.IsEmpty() && !Request.MovingArmyId.IsValid()))
    { if (Error.IsEmpty()) Error=TEXT("Choose a positive amount of actual cargo."); return false; }
    TMap<FOGContentId,int64> CargoAmounts;
    TArray<TSharedPtr<FJsonValue>> CargoEvidence,LegEvidence;
    for (const auto& Item:Cargo)
    {
        FOGLogisticsResourceReview Row; Row.Id=Item.ResourceId; Row.Amount=Item.Amount; bool Found=false;
        if (!Store.TryReadResourceBalance(Source,Row.Id,Found,Row.Balance,Error,At)) return false;
        Row.AvailableAfterCargo=Row.Balance>=Row.Amount?Row.Balance-Row.Amount:0;
        if (Row.Balance<Row.Amount) Block(TEXT("cargo"));
        CargoAmounts.Add(Row.Id,Row.Amount); Candidate.Cargo.Add(Row);
        auto Value=MakeShared<FJsonObject>(); Value->SetStringField(TEXT("resource"),Row.Id.ToString());
        PutTick(Value,TEXT("amount"),Row.Amount); PutTick(Value,TEXT("balance"),Row.Balance);
        CargoEvidence.Add(MakeShared<FJsonValueObject>(Value));
    }
    Witness->SetArrayField(TEXT("cargo"),CargoEvidence);
    TSet<FOGEntityId> Seen; FOGEntityId Last;
    auto EmptyPhysicalState=MakeShared<FJsonObject>();
    TArray<TSharedPtr<FJsonValue>> Items;
    TSet<FOGEntityId> Selected;
    for (const auto& Entry:Request.PhysicalCargo)
    {
        bool Found=false,Available=false; FString Reason; FOGItemInstanceRecord Item;
        FOGEquipmentBindingRecord Worn; FOGContainerContentRecord Placement;
        if (!Entry.ItemId.IsValid() || Entry.Units<=0 || Selected.Contains(Entry.ItemId) ||
            !Store.TryReadItemInstance(Entry.ItemId,Found,Item,Error) || !Found || Item.OwnerEntityId!=Source ||
            !FOGPhysicalItemStack::ReadAvailableAt(Item,At,Available,Error) || !Available ||
            !FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,Available,Reason,Error) || !Available ||
            !Store.TryReadEquipmentBindingByItem(Item.ItemId,Found,Worn,Error) || Found ||
            !FOGPhysicalItemStack::Read(Store,Item,Placement,Error))
        { if (Error.IsEmpty()) Error=TEXT("Selected physical cargo is unavailable."); return false; }
        Selected.Add(Entry.ItemId);
        if (Placement.Amount<Entry.Units) Block(TEXT("cargo"));
        Candidate.Items.Add(FOGLogisticsItemReview{Entry.ItemId,Item.DefinitionId,Placement.Amount,Entry.Units});
        auto Value=MakeShared<FJsonObject>(); Put(Value,TEXT("item"),Entry.ItemId); Put(Value,TEXT("container"),Placement.ContainerId);
        PutTick(Value,TEXT("units"),Entry.Units); PutTick(Value,TEXT("available"),Placement.Amount);
        FString Instance;
        if (!FJsonObjectConverter::UStructToJsonObjectString(Item,Instance)) return false;
        Value->SetStringField(TEXT("instance"),Instance); Items.Add(MakeShared<FJsonValueObject>(Value));
    }
    Witness->SetArrayField(TEXT("physical_cargo"),Items);
    FOGArmyRecord Army,Recipient;
    if (Request.MovingArmyId.IsValid())
    {
        bool Found=false;
        if (!Store.TryReadArmy(Request.MovingArmyId,Found,Army,Error) || !Found) return false;
        Candidate.Headcount=Army.Headcount; Candidate.MovingArmyId=Army.ArmyId;
        if (Army.Headcount<=0 || Army.State==TEXT("destroyed") || Army.State==TEXT("in_transit") ||
            Army.State==TEXT("deployed") || Army.State==TEXT("captured")) Block(TEXT("army"));
        if (Request.ReinforceArmyId.IsValid())
        {
            if (!Store.TryReadArmy(Request.ReinforceArmyId,Found,Recipient,Error) || !Found) return false;
            Candidate.ReinforceArmyId=Recipient.ArmyId;
            if (Recipient.FactionId!=Army.FactionId || Recipient.Headcount<=0 || (Army.Headcount>0 && Recipient.Headcount>MAX_int64-Army.Headcount) ||
                Recipient.State==TEXT("destroyed") || Recipient.State==TEXT("captured") || Recipient.State==TEXT("in_transit")) Block(TEXT("army"));
        }
        for (const auto* Unit:{&Army,&Recipient})
        {
            if (!Unit->ArmyId.IsValid()) continue;
            auto Evidence=MakeShared<FJsonObject>(); Put(Evidence,TEXT("army"),Unit->ArmyId);
            Put(Evidence,TEXT("faction"),Unit->FactionId); Put(Evidence,TEXT("location"),Unit->LocationId);
            PutIds(Evidence,TEXT("commanders"),Unit->CommanderEntityIds); PutTick(Evidence,TEXT("headcount"),Unit->Headcount);
            Evidence->SetStringField(TEXT("state"),Unit->State.ToString());
            Witness->SetObjectField(Unit==&Army?TEXT("moving"):TEXT("reinforcement"),Evidence);
        }
    }
    for (int32 I=0;I<Request.RouteIds.Num();++I)
    {
        const auto RouteId=Request.RouteIds[I]; bool Found=false; FOGLogisticsRouteRecord Route;
        if (!Store.TryReadLogisticsRoute(RouteId,Found,Route,Error)) return false;
        if (!Found || Seen.Contains(RouteId) || (Last.IsValid() && Last!=Route.OriginLocationId))
        { Error=TEXT("The shipment needs an existing continuous directed route sequence."); return false; }
        Seen.Add(RouteId); Last=Route.DestinationLocationId;
        if (I==0) Candidate.OriginLocationId=Route.OriginLocationId;
        Candidate.DestinationLocationId=Route.DestinationLocationId;
        UOGTransportDefinition* Definition=nullptr;
        if (!ResolveTransport(Route,Definition,Error)) return false;
        TSharedPtr<FJsonObject> Provenance;
        if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,Host,Provenance,Error)) return false;
        FOGLogisticsLegReview Leg; Leg.RouteId=RouteId; Leg.OriginLocationId=Route.OriginLocationId;
        Leg.DestinationLocationId=Route.DestinationLocationId; Leg.MechanismId=Route.TransportCapabilityId;
        Leg.Status=Route.Status; Leg.RouteCapacity=Route.Capacity; Leg.AuthoredDuration=Definition->Plan.DurationTicks;
        Leg.bLocalDuration=Definition->Plan.bLocalDuration; Leg.KnownRiskBps=Definition->Plan.KnownRiskBps;
        if (!AggregateLogisticsResources(Definition->Plan.DepartureCosts,Leg.DepartureCosts,Error) ||
            !CargoLoad(Store,Definition->Plan,Cargo,EmptyPhysicalState,Candidate.Headcount,Leg.Load,Error) ||
            !ProviderCapacity(Store,Definition->Plan,Request.ProviderId,At,Leg.ProviderCapacity,Error)) return false;
        // Preview exact units without creating escrow identities. Actual transport
        // splits to one retained identity per unit in the departure transaction.
        for (const auto& Item:Candidate.Items)
        {
            const auto* Rule=Definition->Plan.ObjectLoads.FindByPredicate([&](const auto& Row){return Row.ObjectId==Item.DefinitionId;});
            FOGLargeNumber Mass,Total;
            if (!Rule || !FOGLargeNumber::TryMultiplyByInt64Exact(Rule->LoadPerUnit,Item.Units,Mass) ||
                !FOGLargeNumber::TryAccumulate(Leg.Load,Mass,Total))
            { Error=TEXT("This leg cannot carry the selected physical cargo."); return false; }
            Leg.Load=MoveTemp(Total);
        }
        auto Context=TransportContext(Route,Request.OwnerId,Request.ProviderId,{},At);
        if (!RouteGeometry(Store,Route,Definition->Plan,Context,Leg.bCurrentlyConnected,Error)) return false;
        auto LegSource=MakeShared<FJsonObject>(); Put(LegSource,TEXT("route"),RouteId); Put(LegSource,TEXT("origin"),Route.OriginLocationId);
        Put(LegSource,TEXT("destination"),Route.DestinationLocationId); Put(LegSource,TEXT("route_owner"),Route.OwnerEntityId);
        Put(LegSource,TEXT("origin_reality"),Route.OriginRealityId); Put(LegSource,TEXT("destination_reality"),Route.DestinationRealityId);
        LegSource->SetObjectField(TEXT("definition"),Provenance); LegSource->SetStringField(TEXT("route_state"),Route.StateJson);
        LegSource->SetStringField(TEXT("status"),Route.Status.ToString());
        PutTick(LegSource,TEXT("duration"),Leg.AuthoredDuration); LegSource->SetBoolField(TEXT("local_duration"),Leg.bLocalDuration);
        LegSource->SetNumberField(TEXT("risk_bps"),Leg.KnownRiskBps);
        TArray<TSharedPtr<FJsonValue>> AuthoredCharges;
        for (const auto& Cost:Leg.DepartureCosts)
        {
            auto Charge=MakeShared<FJsonObject>(); Charge->SetStringField(TEXT("resource"),Cost.ResourceId.ToString());
            PutTick(Charge,TEXT("amount"),Cost.Amount); AuthoredCharges.Add(MakeShared<FJsonValueObject>(Charge));
        }
        LegSource->SetArrayField(TEXT("charge_terms"),AuthoredCharges);
        LegSource->SetStringField(TEXT("load"),Leg.Load.ToExactString()); LegSource->SetStringField(TEXT("route_capacity"),Leg.RouteCapacity.ToExactString());
        LegSource->SetStringField(TEXT("provider_capacity"),Leg.ProviderCapacity.ToExactString()); LegSource->SetBoolField(TEXT("connected"),Leg.bCurrentlyConnected);
        if (I==0)
        {
            if (!Leg.bCurrentlyConnected) Block(TEXT("route"));
            bool Available=false;
            if (!ReserveCapacity(Store,Route,Definition->Plan,Request.ProviderId,{},Leg.Load,At,Available,Error)) return false;
            if (!Available) Block(TEXT("capacity")); LegSource->SetBoolField(TEXT("capacity_available"),Available);
            TArray<TSharedPtr<FJsonValue>> Charges;
            for (const auto& Cost:Leg.DepartureCosts)
            {
                FOGLogisticsResourceReview Row; Row.Id=Cost.ResourceId; Row.Amount=Cost.Amount;
                if (!Store.TryReadResourceBalance(Request.OwnerId,Row.Id,Found,Row.Balance,Error,At)) return false;
                const int64 CargoDebit=Source==Request.OwnerId?CargoAmounts.FindRef(Row.Id):0;
                Row.AvailableAfterCargo=Row.Balance>=CargoDebit?Row.Balance-CargoDebit:0;
                if (Row.AvailableAfterCargo<Row.Amount) Block(TEXT("departure_cost"));
                Candidate.DepartureCosts.Add(Row); auto Value=MakeShared<FJsonObject>();
                Value->SetStringField(TEXT("resource"),Row.Id.ToString()); PutTick(Value,TEXT("amount"),Row.Amount);
                PutTick(Value,TEXT("balance"),Row.Balance); PutTick(Value,TEXT("after_cargo"),Row.AvailableAfterCargo);
                Charges.Add(MakeShared<FJsonValueObject>(Value));
            }
            LegSource->SetArrayField(TEXT("departure_charges"),Charges);
        }
        LegEvidence.Add(MakeShared<FJsonValueObject>(LegSource)); Candidate.Legs.Add(MoveTemp(Leg));
    }
    bool SourcePresent=false,DestinationPresent=false;
    if (!StockpileAt(Store,Candidate.SourceOwnerId,Candidate.OriginLocationId,At,SourcePresent,Error) ||
        !StockpileAt(Store,Candidate.DestinationOwnerId,Candidate.DestinationLocationId,At,DestinationPresent,Error)) return false;
    if (!Candidate.Items.IsEmpty() &&
        (!PhysicalStockAt(Store,Source,Candidate.OriginLocationId,At,SourcePresent,Error) ||
         !PhysicalStockAt(Store,Candidate.DestinationOwnerId,Candidate.DestinationLocationId,At,DestinationPresent,Error))) return false;
    if ((Candidate.MovingArmyId.IsValid() && Army.LocationId!=Candidate.OriginLocationId) ||
        (Candidate.ReinforceArmyId.IsValid() && Recipient.LocationId!=Candidate.DestinationLocationId)) Block(TEXT("army"));
    if (!SourcePresent || !DestinationPresent) Block(TEXT("stockpile"));
    Witness->SetArrayField(TEXT("legs"),LegEvidence); Witness->SetBoolField(TEXT("source_present"),SourcePresent);
    Witness->SetBoolField(TEXT("destination_present"),DestinationPresent); Witness->SetBoolField(TEXT("available"),Candidate.bMayRequest);
    Witness->SetStringField(TEXT("blocked"),Candidate.BlockedReason.ToString());
    if (!FinishLogisticsRead(Store,Stamp,Error)) return false;
    Candidate.Witness=FMD5::HashAnsiString(*Json(Witness)); Out=MoveTemp(Candidate); return true;
}

namespace
{
bool ManualShipmentWait(const TSharedPtr<FJsonObject>& State,const FString& Status)
{
    FString Timer,Due,Duration;
    return (Status==TEXT("awaiting_route") || Status==TEXT("awaiting_outcome")) &&
        State->TryGetStringField(TEXT("timer_kind"),Timer) && Timer==TEXT("wait") &&
        State->TryGetStringField(TEXT("next_due_tick"),Due) && Due==TEXT("-1") &&
        State->TryGetStringField(TEXT("wait_duration_ticks"),Duration) && Duration==TEXT("0");
}

bool JoinShipmentDeparture(IOGWorldStore& Store,const FOGEntityId& Shipment,const FOGEntityId& Owner,
    const TSharedPtr<FJsonObject>& State,int64 Created,FOGEntityId& DepartureId,FString& Error)
{
    FOGWorldEvent Event;
    if (State->HasField(TEXT("departure_receipt_id")))
    {
        bool Found=false;
        const auto Receipt=Id(State,TEXT("departure_receipt_id"));
        if (!Receipt.IsValid() || !Store.TryReadWorldEvent(Receipt,Found,Event,Error) || !Found || Event.EventId!=Receipt)
        { if (Error.IsEmpty()) Error=TEXT("The original shipment receipt is unavailable."); return false; }
    }
    else
    {
        // Pre-link saves: the first related entity was the issuer, not
        // necessarily the owner of the source store or of its destination.
        FOGWorldEventCursor Cursor;
        do
        {
            TArray<FOGWorldEvent> Page; FOGWorldEventCursor Next;
            if (!Store.ListWorldEventsPage(Shipment,TEXT("logistics.departed"),true,32,Cursor,Page,Next,Error)) return false;
            for (const auto& Row:Page)
                if (Row.PrimaryEntity==Shipment)
                {
                    if (Event.EventId.IsValid()) { Error=TEXT("This shipment has conflicting departures."); return false; }
                    Event=Row;
                }
            if (Next.EventId.IsValid() && (Next.EventId==Cursor.EventId || Page.IsEmpty()))
            { Error=TEXT("Departure history did not progress."); return false; }
            Cursor=Next;
        } while (Cursor.EventId.IsValid());
    }
    TSharedPtr<FJsonObject> Source;
    if (!Event.EventId.IsValid() || !Event.bChronicleEligible || Event.EventType!=TEXT("logistics.departed") ||
        Event.PrimaryEntity!=Shipment || Event.WorldTick!=Created || Event.RelatedEntities.IsEmpty() || Event.RelatedEntities[0]!=Owner ||
        !Parse(Event.PayloadJson,Source,Error) || Id(Source,TEXT("shipment_id"))!=Shipment ||
        Id(Source,TEXT("origin_id"))!=Id(State,TEXT("origin_id")) ||
        Id(Source,TEXT("source_owner_id"))!=Id(State,TEXT("source_owner_id")) ||
        Id(Source,TEXT("moving_army_id"))!=Id(State,TEXT("moving_army_id")) ||
        (Source->HasField(TEXT("owner_id")) && Id(Source,TEXT("owner_id"))!=Owner) ||
        (Source->HasField(TEXT("provider_id")) && Id(Source,TEXT("provider_id"))!=Id(State,TEXT("provider_id"))))
    { if (Error.IsEmpty()) Error=TEXT("The held goods do not match an issued journey for this Ruler."); return false; }
    DepartureId=Event.EventId; return true;
}

bool ReviewRetainedWait(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGEntityId& Owner,
    const FOGEntityId& Shipment,int64 At,uint64 Epoch,FOGLogisticsResumeReview& Candidate,
    TSharedPtr<FJsonObject>& State,int64& Created,FOGEntityId& Departure,FString& Error)
{
    bool Found=false; FName Kind; FString Saved,Schema,Status; int64 Revision=0,Updated=0,WaitStarted=0,Sequence=0;
    if (!Owner.IsValid() || !Shipment.IsValid() || At<0 ||
        !Store.TryReadEntity(Shipment,Found,Kind,Saved,Revision,Error) || !Found || Kind!=TEXT("logistics_shipment") ||
        !Parse(Saved,State,Error) || Id(State,TEXT("owner_id"))!=Owner || !Id(State,TEXT("provider_id")).IsValid() ||
        !State->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("logistics_shipment.v1") ||
        !State->TryGetStringField(TEXT("status"),Status) || !ManualShipmentWait(State,Status) ||
        !Tick(State,TEXT("created_tick"),Created,Error) || !Tick(State,TEXT("updated_tick"),Updated,Error) ||
        !Tick(State,TEXT("sequence"),Sequence,Error) || !Tick(State,TEXT("wait_start_tick"),WaitStarted,Error) ||
        Created<0 || WaitStarted<Created || Updated<WaitStarted || Updated>At || Sequence<0 || Sequence>=MAX_int64-1 ||
        !JoinShipmentDeparture(Store,Shipment,Owner,State,Created,Departure,Error))
    { if (Error.IsEmpty()) Error=TEXT("There is no unscheduled wait for this Ruler to resume."); return false; }
    TArray<FOGEntityId> Routes; double LegNumber=0;
    if (!Ids(State,TEXT("route_ids"),Routes,Error) || !State->TryGetNumberField(TEXT("leg_index"),LegNumber) ||
        !FMath::IsFinite(LegNumber) || LegNumber<0 || LegNumber>=Routes.Num() || LegNumber!=static_cast<int32>(LegNumber))
    { Error=TEXT("The retained journey has no exact leg."); return false; }
    const int32 Leg=static_cast<int32>(LegNumber);
    FOGLogisticsRouteRecord Route;
    if (Routes[Leg]!=Id(State,TEXT("current_route_id")) ||
        !Store.TryReadLogisticsRoute(Routes[Leg],Found,Route,Error) || !Found || Route.LatestKnownWorldTick>At ||
        Route.OriginLocationId!=Id(State,TEXT("location_id")) || Route.DestinationLocationId!=Id(State,TEXT("leg_destination_id")))
    { if (Error.IsEmpty()) Error=TEXT("The held journey no longer matches its route."); return false; }
    Candidate.ShipmentId=Shipment; Candidate.ProviderId=Id(State,TEXT("provider_id"));
    Candidate.MovingArmyId=Id(State,TEXT("moving_army_id")); Candidate.ReinforceArmyId=Id(State,TEXT("reinforce_army_id"));
    Candidate.bInTransit=Status==TEXT("awaiting_outcome"); Candidate.bCanAsk=true;
    auto Proof=MakeShared<FJsonObject>(); Put(Proof,TEXT("shipment"),Shipment); Put(Proof,TEXT("departure"),Departure);
    Proof->SetStringField(TEXT("epoch"),LexToString(Epoch)); PutTick(Proof,TEXT("revision"),Revision);
    Proof->SetStringField(TEXT("retained"),Saved);
    FString RouteJson;
    if (!FJsonObjectConverter::UStructToJsonObjectString(Route,RouteJson)) return false;
    Proof->SetStringField(TEXT("route"),RouteJson); PutTick(Proof,TEXT("route_tick"),Route.LatestKnownWorldTick);
    TArray<FOGItemInstanceRecord> Items;
    if (!ReadCargo(State,Candidate.HeldCargo,Error) || !ReadPhysicalCargo(Store,Shipment,State,At,Items,Error)) return false;
    TArray<TSharedPtr<FJsonValue>> ItemEvidence;
    for (const auto& Item:Items)
    {
        FString ItemJson;
        if (!FJsonObjectConverter::UStructToJsonObjectString(Item,ItemJson)) return false;
        ItemEvidence.Add(MakeShared<FJsonValueString>(ItemJson));
        FOGLogisticsItemReview Row; Row.ItemId=Item.ItemId; Row.DefinitionId=Item.DefinitionId;
        Row.Units=1; Row.Available=1; Candidate.HeldItems.Add(Row);
    }
    Proof->SetArrayField(TEXT("items"),ItemEvidence);
    if (Candidate.MovingArmyId.IsValid())
    {
        FOGArmyRecord Army;
        if (!Store.TryReadArmy(Candidate.MovingArmyId,Found,Army,Error) || !Found ||
            Army.LocationId!=Route.OriginLocationId || Army.State!=TEXT("in_transit") || Army.Headcount<=0)
        { if (Error.IsEmpty()) Error=TEXT("The accompanying group is no longer with this journey."); return false; }
        Candidate.Headcount=Army.Headcount; PutTick(Proof,TEXT("headcount"),Army.Headcount);
        Put(Proof,TEXT("faction"),Army.FactionId); PutIds(Proof,TEXT("commanders"),Army.CommanderEntityIds);
    }

    // The leg already travelled retains the terms that were paid for. Do
    // not re-charge it, preselect its outcome, or disclose hidden contacts.
    // Only the next possible unpaid departure uses current published terms.
    if (Candidate.bInTransit)
    {
        FString Terms,Mechanism,Reserved; FOGTransportPlan Plan; FOGLargeNumber Reservation;
        if (!State->TryGetStringField(TEXT("plan_json"),Terms) ||
            !FJsonObjectConverter::JsonObjectStringToUStruct(Terms,&Plan,0,0) || Plan.AvailabilityRetryTicks!=0 ||
            !State->TryGetStringField(TEXT("definition_id"),Mechanism) || Mechanism!=Route.TransportCapabilityId.ToString() ||
            !State->TryGetStringField(TEXT("reserved_load"),Reserved) ||
            !FOGLargeNumber::TryParseExactString(Reserved,Reservation) || Reservation.GetSign()<0)
        { Error=TEXT("The original journey terms cannot be recovered."); return false; }
        Candidate.KnownRiskBps=Plan.KnownRiskBps;
        // Check the inputs needed by the due consumer without predicting
        // a public outcome. A closed connection may still cause a lawful
        // return; the waiting owner cannot force it to be a delivery.
        FOGLargeNumber ProviderLoad; bool Connected=false;
        auto Context=TransportContext(Route,Owner,Candidate.ProviderId,Shipment,At);
        if (!ProviderCapacity(Store,Plan,Candidate.ProviderId,At,ProviderLoad,Error) ||
            !RouteGeometry(Store,Route,Plan,Context,Connected,Error)) return false;
        Proof->SetStringField(TEXT("physical_capacity"),ProviderLoad.ToExactString());
        Proof->SetBoolField(TEXT("connected"),Connected);
    }
    const int32 Unpaid=Candidate.bInTransit ? Leg+1 : Leg;
    if (Routes.IsValidIndex(Unpaid))
    {
        FOGLogisticsRouteRecord Next=Route;
        if (Candidate.bInTransit && (!Store.TryReadLogisticsRoute(Routes[Unpaid],Found,Next,Error) || !Found ||
            Next.LatestKnownWorldTick>At || Next.OriginLocationId!=Route.DestinationLocationId))
        { if (Error.IsEmpty()) Error=TEXT("The onward leg no longer meets this journey."); return false; }
        UOGTransportDefinition* Definition=nullptr; TSharedPtr<FJsonObject> Source; FString NextJson;
        if (!ResolveTransport(Next,Definition,Error) ||
            !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,Host,Source,Error) ||
            !FJsonObjectConverter::UStructToJsonObjectString(Next,NextJson)) return false;
        const auto& Plan=Definition->Plan;
        Proof->SetObjectField(TEXT("source"),Source); Proof->SetStringField(TEXT("unpaid_route"),NextJson);
        PutTick(Proof,TEXT("unpaid_route_tick"),Next.LatestKnownWorldTick);
        FString Terms;
        if (!FJsonObjectConverter::UStructToJsonObjectString(Plan,Terms)) return false;
        Proof->SetStringField(TEXT("terms"),Terms);
        if (!Candidate.bInTransit)
        {
            Candidate.KnownRiskBps=Plan.KnownRiskBps;
            auto Context=TransportContext(Route,Owner,Candidate.ProviderId,Shipment,At);
            Context.Bindings.Add(TEXT("army"),Candidate.MovingArmyId);
            Context.Bindings.Add(TEXT("source_owner"),Id(State,TEXT("source_owner_id")));
            Context.Bindings.Add(TEXT("destination_owner"),Id(State,TEXT("destination_owner_id")));
            Context.Facts->SetBoolField(TEXT("provider_is_moving_army"),Candidate.ProviderId==Candidate.MovingArmyId);
            bool Allowed=false,Capacity=false; FOGLargeNumber Load;
            if (!RouteRequirements(Store,Route,Plan,Context,Allowed,Error) ||
                !CargoLoad(Store,Plan,Candidate.HeldCargo,State,Candidate.Headcount,Load,Error) ||
                !ReserveCapacity(Store,Route,Plan,Candidate.ProviderId,Shipment,Load,At,Capacity,Error)) return false;
            Candidate.bCanAsk=Allowed && Capacity;
            if (!Allowed) Candidate.BlockedReason=TEXT("connection");
            else if (!Capacity) Candidate.BlockedReason=TEXT("capacity");
            Proof->SetBoolField(TEXT("allowed"),Allowed); Proof->SetBoolField(TEXT("capacity"),Capacity);
            Proof->SetStringField(TEXT("load"),Load.ToExactString());
        }
        TArray<FOGProjectResourceCost> Costs;
        if (!AggregateLogisticsResources(Plan.DepartureCosts,Costs,Error)) return false;
        auto Balances=MakeShared<FJsonObject>(); auto Charges=MakeShared<FJsonObject>();
        for (const auto& Cost:Costs)
        {
            FOGLogisticsResourceReview Row; Row.Id=Cost.ResourceId; Row.Amount=Cost.Amount;
            if (!Store.TryReadResourceBalance(Owner,Row.Id,Found,Row.Balance,Error,At)) return false;
            Row.AvailableAfterCargo=Row.Balance; Candidate.PossibleDepartureCosts.Add(Row);
            PutTick(Balances,*Row.Id.ToString(),Row.Balance);
            PutTick(Charges,*Row.Id.ToString(),Row.Amount);
            if (!Candidate.bInTransit && Row.Balance<Row.Amount)
            { Candidate.bCanAsk=false; Candidate.BlockedReason=TEXT("cost"); }
        }
        Proof->SetObjectField(TEXT("balances"),Balances); Proof->SetObjectField(TEXT("charges"),Charges);
    }
    Proof->SetBoolField(TEXT("requestable"),Candidate.bCanAsk);
    const FString Exact=Json(Proof); FTCHARToUTF8 Bytes(*Exact); FMD5 Digest; uint8 Value[16];
    Digest.Update(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length()); Digest.Final(Value);
    Candidate.Witness=BytesToHex(Value,UE_ARRAY_COUNT(Value)); return true;
}
}

bool FOGLogisticsManagement::ReviewResume(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGEntityId& Owner,
    const FOGEntityId& Shipment,int64 At,FOGLogisticsResumeReview& Out,FString& Error)
{
    Out={}; FOGCanonicalReadStamp Stamp;
    if (!BeginLogisticsRead(Store,At,Stamp,Error)) return false;
    FOGStrategicDefinitionScope Scope(Store,Host);
    FOGLogisticsResumeReview Candidate; TSharedPtr<FJsonObject> State; int64 Created=0; FOGEntityId Departure;
    if (!ReviewRetainedWait(Store,Host,Owner,Shipment,At,Stamp.DatabaseEpoch,Candidate,State,Created,Departure,Error) ||
        !FinishLogisticsRead(Store,Stamp,Error)) return false;
    Out=MoveTemp(Candidate); return true;
}

bool FOGCivilizationLogisticsService::ResumeShipment(const FOGEntityId& ShipmentId,const FOGEntityId& Owner,
    const FOGEntityId& ReceiptId,const FString& Witness,int64 At,FOGOptionalPackageHost* Host,
    FOGLogisticsResumeReview& Current,int64& OutNextDueWorldTick,FString& Error)
{
    Current={}; OutNextDueWorldTick=INDEX_NONE; FOGCanonicalReadStamp Stamp;
    TSharedPtr<FJsonObject> State; int64 Created=0; FOGEntityId Departure;
    if (!ReceiptId.IsValid() || Witness.IsEmpty() || !Store.TryGetActiveTransactionReadStamp(Stamp) ||
        !ReviewRetainedWait(Store,Host,Owner,ShipmentId,At,Stamp.DatabaseEpoch,Current,State,Created,Departure,Error) ||
        !Current.bCanAsk || Current.Witness!=Witness || Id(State,TEXT("owner_resume_receipt_id"))==ReceiptId)
    { if (Error.IsEmpty()) Error=TEXT("The waiting shipment or its terms changed. Review it again."); return false; }
    Put(State,TEXT("departure_receipt_id"),Departure);
    if (!ReconsiderShipmentWait(Store,ShipmentId,State,Created,TEXT("owner_resume_receipt_id"),ReceiptId,At,Error)) return false;
    OutNextDueWorldTick=At; return true;
}

bool FOGLogisticsManagement::ReadOwnedShipment(IOGWorldStore& Store,const FOGEntityId& Owner,
    const FOGEntityId& Shipment,int64 At,FOGLogisticsShipmentView& Out,FString& Error)
{
    Out=FOGLogisticsShipmentView(); FOGCanonicalReadStamp Stamp;
    if (!Owner.IsValid() || !Shipment.IsValid() || !BeginLogisticsRead(Store,At,Stamp,Error)) return false;
    TSharedPtr<FJsonObject> State; int64 Created=0,Updated=0;
    if (!Read(Store,Shipment,TEXT("logistics_shipment"),State,Created,Error) || !Tick(State,TEXT("updated_tick"),Updated,Error)) return false;
    if (Id(State,TEXT("owner_id"))!=Owner || Created<0 || Created>At || Updated<Created || Updated>At)
    { Error=TEXT("This shipment is outside the current Ruler's known management history."); return false; }
    FOGLogisticsShipmentView Candidate; Candidate.ShipmentId=Shipment; Candidate.OwnerId=Owner;
    Candidate.CreatedWorldTick=Created; Candidate.UpdatedWorldTick=Updated;
    Candidate.ProviderId=Id(State,TEXT("provider_id")); Candidate.SourceOwnerId=Id(State,TEXT("source_owner_id"));
    Candidate.DestinationOwnerId=Id(State,TEXT("destination_owner_id")); Candidate.OriginLocationId=Id(State,TEXT("origin_id"));
    Candidate.DestinationLocationId=Id(State,TEXT("destination_id")); Candidate.CurrentLocationId=Id(State,TEXT("location_id"));
    FString Status;
    if (!State->TryGetStringField(TEXT("status"),Status) || !ReadCargo(State,Candidate.Cargo,Error) ||
        !Ids(State,TEXT("route_ids"),Candidate.RouteIds,Error)) return false;
    Candidate.Status=FName(*Status);
    Candidate.bManualWait=ManualShipmentWait(State,Status);
    if (!FinishLogisticsRead(Store,Stamp,Error)) return false;
    Out=MoveTemp(Candidate); return true;
}

bool FOGLogisticsManagement::ReviewNewRoute(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGEntityId& Owner,
    const FOGEntityId& Provider,const FOGEntityId& RequestId,const FOGEntityId& Origin,const FOGEntityId& Destination,
    const FOGContentId& Mechanism,int64 At,FOGLogisticsRouteReview& Out,FString& Error)
{
    Out={}; FOGCanonicalReadStamp Stamp;
    if (!BeginLogisticsRead(Store,At,Stamp,Error)) return false;
    if (!RequestId.IsValid() || !Owner.IsValid() || !Provider.IsValid() || !Origin.IsValid() ||
        !Destination.IsValid() || Origin==Destination || !Mechanism.IsValid()) return false;
    for (const auto& Endpoint:{Origin,Destination})
    {
        bool Secured=false;
        if (!FOGTerritoryControlService(Store).HasSecuredControlAtLocation(Endpoint,Owner,{},At,Secured,Error)) return false;
        if (Secured) continue;
        bool Known=false; EOGLocationKnowledgeLevel Level=EOGLocationKnowledgeLevel::Unknown;
        if (!FOGSharedWorldStateService(Store).TryReadLocationKnowledge(Owner,Endpoint,Known,Level,Error,At) ||
            !Known || Level<EOGLocationKnowledgeLevel::Located) return false;
    }
    FOGLogisticsRouteReview Candidate; Candidate.ProviderId=Provider;
    auto& Route=Candidate.Route;
    const auto Key=TEXT("world_strategic_route:")+Owner.ToString()+RequestId.ToString();
    if (!FGuid::ParseExact(FMD5::HashAnsiString(*Key),EGuidFormats::Digits,Route.RouteId.Value)) return false;
    bool Found=false; FOGLogisticsRouteRecord Existing;
    if (!Store.TryReadLogisticsRoute(Route.RouteId,Found,Existing,Error) || Found) return false;
    Route.OwnerEntityId=Owner; Route.OriginLocationId=Origin; Route.DestinationLocationId=Destination;
    Route.TransportCapabilityId=Mechanism; Route.LatestKnownWorldTick=At;
    FOGRealityGraphService Reality(Store); FOGEntityId OriginTime,DestinationTime;
    UOGTransportDefinition* Definition=nullptr;
    if (!ResolveTransport(Route,Definition,Error) ||
        !Reality.ResolveLocationRealityTime(Origin,At,Route.OriginRealityId,OriginTime,Error) ||
        !Reality.ResolveLocationRealityTime(Destination,At,Route.DestinationRealityId,DestinationTime,Error) ||
        !ProviderCapacity(Store,Definition->Plan,Provider,At,Route.Capacity,Error) || Route.Capacity.GetSign()<=0) return false;
    Route.RiskBps=Definition->Plan.KnownRiskBps; Candidate.Duration=Definition->Plan.DurationTicks;
    Candidate.bLocalDuration=Definition->Plan.bLocalDuration;
    // Do not infer hidden Junctions from Reality connectivity.
    if (Definition->Plan.bRequiresOpenJunction && Route.OriginRealityId!=Route.DestinationRealityId) return false;
    bool Allowed=false;
    auto Context=TransportContext(Route,Owner,Provider,Route.RouteId,At);
    TSharedPtr<FJsonObject> Source;
    if (!RouteRequirements(Store,Route,Definition->Plan,Context,Allowed,Error) || !Allowed ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,Host,Source,Error) ||
        !AggregateLogisticsResources(Definition->Plan.DepartureCosts,Candidate.Costs,Error)) return false;
    auto Proof=MakeShared<FJsonObject>(); Proof->SetObjectField(TEXT("source"),Source);
    Proof->SetStringField(TEXT("epoch"),LexToString(Stamp.DatabaseEpoch));
    Put(Proof,TEXT("route"),Route.RouteId); Put(Proof,TEXT("owner"),Owner); Put(Proof,TEXT("provider"),Provider);
    Put(Proof,TEXT("origin"),Origin); Put(Proof,TEXT("destination"),Destination);
    Put(Proof,TEXT("from"),Route.OriginRealityId); Put(Proof,TEXT("to"),Route.DestinationRealityId);
    Put(Proof,TEXT("origin_time"),OriginTime); Put(Proof,TEXT("destination_time"),DestinationTime);
    Proof->SetStringField(TEXT("mechanism"),Mechanism.ToString());
    Proof->SetStringField(TEXT("capacity"),Route.Capacity.ToExactString());
    FString Terms;
    if (!FJsonObjectConverter::UStructToJsonObjectString(Definition->Plan,Terms) || !FinishLogisticsRead(Store,Stamp,Error)) return false;
    Proof->SetStringField(TEXT("terms"),Terms);
    Candidate.Witness=FMD5::HashAnsiString(*Json(Proof)); Out=MoveTemp(Candidate); return true;
}
