#include "OGWorldCatchment.h"
#include "OGSovereigntyJson.h"

namespace OGWorldCatchment
{
using namespace OGSovereigntyJson;

namespace
{
FOGEntityId EnvironmentId(const FOGEntityId& Location)
{ return StableId(TEXT("constructed_site_environment"),Location.ToString()); }
FOGEntityId ObservationId(const FOGEntityId& Cause,const FOGEntityId& Location)
{ return StableId(TEXT("world_site_environment_receipt"),Cause.ToString()+TEXT(":")+Location.ToString()); }

bool Decode(const FString& Observation,FOGSiteEnvironment& Out,FString& Error)
{
    FOGEntityId Terrain;
    if (!OGSovereigntyJson::Read(Observation,Out.Facts,Error) ||
        !Id(Out.Facts,TEXT("terrain_location_id"),Terrain) || Terrain!=Out.Parent ||
        !Out.Facts->TryGetBoolField(TEXT("suitable"),Out.Suitable))
    { Error=TEXT("A terrain observation has lost its source parent or suitability."); return false; }
    Out.Observation=Observation;
    if (Out.Facts->HasField(TEXT("current_root_x_cm_s")) || Out.Facts->HasField(TEXT("current_root_y_cm_s")))
    {
        const auto Axis=[&](const TCHAR* Key,double& Value)
        {
            FString Text;
            return Out.Facts->TryGetStringField(Key,Text) && LexTryParseString(Value,*Text) &&
                FMath::IsFinite(Value) && FString::Printf(TEXT("%.17g"),Value)==Text;
        };
        if (!Axis(TEXT("current_root_x_cm_s"),Out.CurrentRoot.X) || !Axis(TEXT("current_root_y_cm_s"),Out.CurrentRoot.Y))
        { Error=TEXT("A drainage current is not the committed finite physical vector."); return false; }
    }
    return true;
}

bool Publish(IOGWorldStore& Store,const FOGEntityId& Construction,const FOGEntityId& Cause,
    const FOGConstructedWorldNode& Node,const FOGSiteEnvironment& Before,const FString& Observation,
    int64 Tick,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || !Construction.IsValid() || !Cause.IsValid() || Tick<0 ||
        Before.Tick>Tick || !Node.LocationId.IsValid() || !Node.ParentLocationId.IsValid())
    { Error=TEXT("Landscape observations require the current construction or alteration transaction."); return false; }
    FOGSiteEnvironment Current; Current.Parent=Node.ParentLocationId;
    if (!Decode(Observation,Current,Error)) return false;
    const bool Initial=!Before.Receipt.IsValid();
    const auto Base=StableId(TEXT("world_construction_receipt"),Construction.ToString());
    if (Initial?(Cause!=Base || !Current.Suitable):(Cause==Base || Before.Construction!=Construction || Before.Parent!=Current.Parent))
    { Error=TEXT("An environmental update cannot change its actual construction or parent."); return false; }
    const auto Receipt=ObservationId(Cause,Node.LocationId);
    const auto Epoch=Initial || Before.Suitable!=Current.Suitable?Receipt:Before.Epoch;
    auto State=MakeShared<FJsonObject>();
    State->SetStringField(TEXT("receipt_id"),Receipt.ToString());
    State->SetStringField(TEXT("source_event_id"),Cause.ToString());
    State->SetStringField(TEXT("base_receipt_id"),Base.ToString());
    State->SetStringField(TEXT("previous_receipt_id"),Initial?FString():Before.Receipt.ToString());
    State->SetStringField(TEXT("construction_id"),Construction.ToString());
    State->SetStringField(TEXT("location_id"),Node.LocationId.ToString());
    State->SetStringField(TEXT("parent_location_id"),Current.Parent.ToString());
    State->SetStringField(TEXT("suitability_epoch_id"),Epoch.ToString());
    State->SetBoolField(TEXT("suitable"),Current.Suitable);
    PutInteger(State,TEXT("world_tick"),Tick);
    State->SetStringField(TEXT("terrain_observation_json"),Observation);
    // Compact site witnesses avoid reopening the entire regional publication
    // per ecology/transport query. They never confer player map knowledge.
    FOGWorldEvent Event;
    Event.EventId=Receipt; Event.PrimaryEntity=Node.LocationId; Event.WorldTick=Tick;
    Event.EventType=Initial?FName(TEXT("world.site_environment_initialized")):FName(TEXT("world.site_environment_changed"));
    Event.RelatedEntities={Cause,Construction,Current.Parent};
    Event.bChronicleEligible=false; Event.PayloadJson=Write(State);
    return Save(Store,EnvironmentId(Node.LocationId),TEXT("constructed_site_environment"),Tick,State,Error) &&
        Store.AppendWorldEvent(Event,Error);
}
}

bool Initialize(IOGWorldStore& Store,const FOGEntityId& Construction,const FOGEntityId& Receipt,
    const FOGConstructedWorldNode& Node,int64 Tick,FString& Error)
{
    bool Found=false; TSharedPtr<FJsonObject> State;
    if (!Load(Store,EnvironmentId(Node.LocationId),TEXT("constructed_site_environment"),Found,State,Error)) return false;
    if (Found) { Error=TEXT("The new environmental site would replace established terrain evidence."); return false; }
    return Publish(Store,Construction,Receipt,Node,{},Node.TerrainObservationJson,Tick,Error);
}

bool ReadSite(IOGWorldStore& Store,const FOGEntityId& Location,int64 Tick,FOGSiteEnvironment& Out,FString& Error)
{
    Out={};
    if (!Location.IsValid() || Tick<0) { Error=TEXT("A local environment needs its actual Location and observation time."); return false; }
    bool Found=false; TSharedPtr<FJsonObject> State;
    if (!Load(Store,EnvironmentId(Location),TEXT("constructed_site_environment"),Found,State,Error)) return false;
    if (!Found) return true; // No jurisdiction or suitability constraint is invented for other sources.
    FOGLocationRecord Place;
    if (!Store.TryReadLocation(Location,Found,Place,Error) || !Found || Place.CreatedWorldTick>Tick)
    { Error=TEXT("A catchment cannot be observed before its site exists."); return false; }
    TSet<FOGEntityId> Seen;
    FOGEntityId Expected,Construction;
    int64 Upper=MAX_int64;
    for (;;)
    {
        FOGEntityId Site,Cause,Base,Previous;
        bool Suitable=false;
        if (!Id(State,TEXT("receipt_id"),Out.Receipt) || (Expected.IsValid() && Expected!=Out.Receipt) ||
            Seen.Contains(Out.Receipt) || !Id(State,TEXT("source_event_id"),Cause) ||
            Out.Receipt!=ObservationId(Cause,Location) || !Id(State,TEXT("location_id"),Site) || Site!=Location ||
            !Id(State,TEXT("parent_location_id"),Out.Parent) || Out.Parent!=Place.ParentLocationId ||
            !Id(State,TEXT("construction_id"),Out.Construction) || (Construction.IsValid() && Construction!=Out.Construction) ||
            !Id(State,TEXT("base_receipt_id"),Base) || Base!=StableId(TEXT("world_construction_receipt"),Out.Construction.ToString()) ||
            !State->HasField(TEXT("previous_receipt_id")) || !Id(State,TEXT("previous_receipt_id"),Previous,false) ||
            !Id(State,TEXT("suitability_epoch_id"),Out.Epoch) || !State->TryGetBoolField(TEXT("suitable"),Suitable) ||
            !Integer(State,TEXT("world_tick"),Out.Tick,-1) || Out.Tick<Place.CreatedWorldTick || Out.Tick>Upper)
        { Error=TEXT("The saved landscape observation lost its exact source, epoch or chronology."); return false; }
        const bool Initial=Cause==Base;
        FOGWorldEvent Event;
        if (Initial==Previous.IsValid() || (Initial && (Out.Tick!=Place.CreatedWorldTick || !Suitable || Out.Epoch!=Out.Receipt)) ||
            !Store.TryReadWorldEvent(Out.Receipt,Found,Event,Error) || !Found || Event.PrimaryEntity!=Location ||
            Event.EventType!=(Initial?FName(TEXT("world.site_environment_initialized")):FName(TEXT("world.site_environment_changed"))) ||
            !Event.RelatedEntities.Contains(Cause) || !Event.RelatedEntities.Contains(Out.Construction) ||
            Event.WorldTick!=Out.Tick || Event.PayloadJson!=Write(State))
        { Error=TEXT("Environmental state differs from its immutable site receipt."); return false; }
        if (!Initial)
        {
            FOGWorldEvent Source;
            if (!Store.TryReadWorldEvent(Cause,Found,Source,Error) || !Found || Source.EventType!=TEXT("world.surface_altered") ||
                Source.WorldTick!=Out.Tick || !Source.RelatedEntities.Contains(Out.Construction))
            { Error=TEXT("An environmental change lost its actual surface alteration."); return false; }
        }
        if (Out.Tick<=Tick)
        {
            FString Observation;
            if (!State->TryGetStringField(TEXT("terrain_observation_json"),Observation) ||
                !Decode(Observation,Out,Error) || Out.Suitable!=Suitable)
            { Error=TEXT("The selected environment observation has inconsistent suitability."); return false; }
            return true;
        }
        Construction=Out.Construction; Upper=Out.Tick; Expected=Previous; Seen.Add(Out.Receipt);
        FOGWorldEvent Prior;
        if (!Previous.IsValid() || !Store.TryReadWorldEvent(Previous,Found,Prior,Error) || !Found ||
            !OGSovereigntyJson::Read(Prior.PayloadJson,State,Error))
        { Error=TEXT("A required historical environment observation is unavailable."); return false; }
    }
}

bool Attach(IOGWorldStore& Store,const FOGEntityId& Location,int64 Tick,const TSharedPtr<FJsonObject>& Facts,
    const TCHAR* Key,FString& Error)
{
    FOGSiteEnvironment State;
    if (!ReadSite(Store,Location,Tick,State,Error)) return false;
    if (State.Facts)
    {
        State.Facts->SetStringField(TEXT("environment_receipt_id"),State.Receipt.ToString());
        Facts->SetObjectField(Key,State.Facts);
    }
    else Facts->RemoveField(Key);
    return true;
}

bool Reflow(IOGWorldStore& Store,const UOGWorldConstructionDefinition& Definition,
    const FOGWorldConstructionSnapshot& Construction,const TMap<FOGEntityId,FOGWorldSiteGround>& Changes,
    const FOGEntityId& Cause,int64 Tick,FString& Error)
{
    TMap<FName,TSharedPtr<const FOGWorldTerrainProfile>> Profiles;
    for (const auto& Type:Definition.Archetypes)
    {
        TSharedPtr<const FOGWorldTerrainProfile> P;
        if (!Capture(Type,P,Error)) return false;
        if (P) Profiles.Add(Type.Key,P);
    }
    if (Profiles.IsEmpty()) return true;
    TMap<FName,TSet<FString>> Affected;
    for (const auto& Node:Construction.Nodes) if (Changes.Contains(Node.LocationId))
    {
        const auto P=Profiles.FindRef(Node.Archetype);
        if (P && P->IsSurface()) Affected.FindOrAdd(Node.Layer).Add(P->Network);
    }
    if (Affected.IsEmpty()) return true;
    for (const auto& Layer:Definition.Layers)
    {
        const auto* Networks=Affected.Find(Layer.Key);
        if (!Networks) continue;
        FOGWorldConstructionPlanInput Input; Input.Request=Construction.Request;
        for (const auto& Type:Definition.Archetypes)
        {
            const auto P=Profiles.FindRef(Type.Key);
            if (!P || !Networks->Contains(P->Network)) continue;
            FOGWorldConstructionPlanningArchetype Terrain;
            Terrain.Key=Type.Key; Terrain.Terrain=P; Terrain.Surface=Type.Surface;
            Input.Archetypes.Add(MoveTemp(Terrain));
        }
        TMap<FOGEntityId,FOGWorldTerrainRevision> Revisions;
        for (const auto& Node:Construction.Nodes) if (Node.Layer==Layer.Key)
        {
            const auto P=Profiles.FindRef(Node.Archetype);
            if (!P || !Networks->Contains(P->Network)) continue;
            FOGWorldSiteGround Ground; FOGWorldSurfaceState Surface;
            if (!FOGWorldSurfaceService::ReadGround(Store,Input.Request.RequestId,Node.LocationId,Tick,Ground,Error) ||
                !FOGWorldSurfaceService::Read(Store,Input.Request.RequestId,Node.LocationId,Tick,Surface,Error)) return false;
            auto& Revision=Revisions.Add(Node.LocationId);
            Revision.RootOffset=Ground.RootOffset; Revision.Supported=Ground.CanRealize();
            Revision.Patches=MoveTemp(Surface.Patches);
        }
        TSharedPtr<const FOGWorldDrainageGraph> Graph;
        if (!Solve(Input,Construction.Nodes,Layer.Key,&Revisions,Graph,Error)) return false;
        for (const auto& Node:Construction.Nodes)
        {
            if (!Revisions.Contains(Node.ParentLocationId) || Node.TerrainObservationJson.IsEmpty()) continue;
            const auto Type=Profiles.FindRef(Node.Archetype);
            if (!Type || Type->IsSurface() || !Node.AcceptedParentXY.IsSet())
            { Error=TEXT("Drainage reflow cannot resample a site without its original accepted source attachment."); return false; }
            FOGSiteEnvironment Before;
            if (!ReadSite(Store,Node.LocationId,Tick,Before,Error) || !Before.Receipt.IsValid() ||
                Before.Parent!=Node.ParentLocationId || Before.Construction!=Input.Request.RequestId)
            { if (Error.IsEmpty()) Error=TEXT("The dependent site lost its original environmental observation."); return false; }
            FString Observation; bool Suitable=false;
            if (!Sample(*Graph,Node.ParentLocationId,Node.AcceptedParentXY.GetValue(),*Type,Observation,Suitable,Error)) return false;
            if (Observation!=Before.Observation &&
                !Publish(Store,Input.Request.RequestId,Cause,Node,Before,Observation,Tick,Error)) return false;
        }
    }
    return true;
}
}
