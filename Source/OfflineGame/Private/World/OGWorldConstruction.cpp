#include "World/OGWorldConstruction.h"
#include "World/OGRealityGraphService.h"
#include "OGSovereigntyJson.h"

using namespace OGSovereigntyJson;
namespace
{
TSharedPtr<FJsonObject> Intent(const FOGWorldConstructionRequest& Request)
{
    auto Data=MakeShared<FJsonObject>(); Data->SetStringField(TEXT("request_id"),Request.RequestId.ToString());
    Data->SetStringField(TEXT("definition_id"),Request.DefinitionId.ToString());
    Data->SetStringField(TEXT("parent_location_id"),Request.ParentLocationId.ToString());
    Data->SetStringField(TEXT("reality_id"),Request.RealityId.ToString());
    Data->SetStringField(TEXT("time_domain_id"),Request.TimeDomainId.ToString());
    Data->SetStringField(TEXT("cause_event_id"),Request.CauseEventId.ToString()); PutInteger(Data,TEXT("seed"),Request.Seed);
    return Data;
}
bool ParseRequest(const TSharedPtr<FJsonObject>& Data,FOGWorldConstructionRequest& Out,FString& Error)
{
    FString Definition;
    if (!Data || !Id(Data,TEXT("request_id"),Out.RequestId) || !Id(Data,TEXT("parent_location_id"),Out.ParentLocationId) ||
        !Id(Data,TEXT("reality_id"),Out.RealityId) || !Id(Data,TEXT("time_domain_id"),Out.TimeDomainId) ||
        !Id(Data,TEXT("cause_event_id"),Out.CauseEventId) || !Data->TryGetStringField(TEXT("definition_id"),Definition) ||
        !(Out.DefinitionId=FOGContentId(Definition)).IsValid() || !Data->HasField(TEXT("seed")) ||
        !Integer(Data,TEXT("seed"),Out.Seed) || Out.Seed<0)
    { Error=TEXT("Geographic construction lost its exact request, source, seed or canonical context."); return false; }
    return true;
}

FString ExactCoordinate(double Value) { return FString::Printf(TEXT("%.17g"),Value); }

TSharedPtr<FJsonObject> NodeEvidence(const FOGConstructedWorldNode& Node)
{
    auto Data=MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("location_id"),Node.LocationId.ToString());
    Data->SetStringField(TEXT("parent_location_id"),Node.ParentLocationId.ToString());
    Data->SetStringField(TEXT("layer"),Node.Layer.ToString());
    Data->SetStringField(TEXT("archetype"),Node.Archetype.ToString());
    const FVector Position=Node.RootLocalTransform.GetTranslation(), Scale=Node.RootLocalTransform.GetScale3D();
    const FQuat Rotation=Node.RootLocalTransform.GetRotation();
    const double Coordinates[]{Position.X,Position.Y,Position.Z,Rotation.X,Rotation.Y,Rotation.Z,Rotation.W,Scale.X,Scale.Y,Scale.Z};
    TArray<TSharedPtr<FJsonValue>> Transform;
    for (double Coordinate:Coordinates) Transform.Add(MakeShared<FJsonValueString>(ExactCoordinate(Coordinate)));
    Data->SetArrayField(TEXT("root_local_transform"),Transform);
    return Data;
}

bool ParseNode(const TSharedPtr<FJsonObject>& Data,FOGConstructedWorldNode& Out)
{
    FString Layer,Archetype;
    const TArray<TSharedPtr<FJsonValue>>* Transform=nullptr;
    double Coordinates[10];
    if (!Data || !Id(Data,TEXT("location_id"),Out.LocationId) || !Id(Data,TEXT("parent_location_id"),Out.ParentLocationId) ||
        !Data->TryGetStringField(TEXT("layer"),Layer) || !Data->TryGetStringField(TEXT("archetype"),Archetype) ||
        !Data->TryGetArrayField(TEXT("root_local_transform"),Transform) || !Transform || Transform->Num()!=UE_ARRAY_COUNT(Coordinates))
        return false;
    for (int32 Index=0;Index<Transform->Num();++Index)
    {
        const auto& Coordinate=(*Transform)[Index]; FString Value;
        if (!Coordinate || !Coordinate->TryGetString(Value) || !LexTryParseString(Coordinates[Index],*Value) ||
            !FMath::IsFinite(Coordinates[Index]) || ExactCoordinate(Coordinates[Index])!=Value) return false;
    }
    Out.Layer=FName(*Layer); Out.Archetype=FName(*Archetype);
    Out.RootLocalTransform=FTransform(FQuat(Coordinates[3],Coordinates[4],Coordinates[5],Coordinates[6]),
        FVector(Coordinates[0],Coordinates[1],Coordinates[2]),FVector(Coordinates[7],Coordinates[8],Coordinates[9]));
    return !Out.Layer.IsNone() && !Out.Archetype.IsNone() && Out.RootLocalTransform.IsValid() &&
        Out.RootLocalTransform.GetScale3D().GetMin()>0;
}
}

bool FOGWorldConstructionService::Read(IOGWorldStore& Store,const FOGEntityId& Request,int64 Tick,
    bool& Found,FOGWorldConstructionSnapshot& Out,FString& Error)
{
    Out={}; Found=false; TSharedPtr<FJsonObject> Data; FName Kind; FString State; int64 Revision=0;
    if (!Request.IsValid() || Tick<0 || !Store.TryReadEntity(Request,Found,Kind,State,Revision,Error)) return false;
    if (!Found) return true;
    if (Kind!=TEXT("world_construction") || !OGSovereigntyJson::Read(State,Data,Error))
    { if (Error.IsEmpty()) Error=TEXT("The construction identity belongs to a different canonical entity."); return false; }
    const TSharedPtr<FJsonObject>* RequestData=nullptr; const TSharedPtr<FJsonObject>* Provenance=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Nodes=nullptr;
    if (!Data->TryGetObjectField(TEXT("request"),RequestData) || !RequestData || !ParseRequest(*RequestData,Out.Request,Error) ||
        Out.Request.RequestId!=Request || !Id(Data,TEXT("receipt_id"),Out.ReceiptId) ||
        Out.ReceiptId!=StableId(TEXT("world_construction_receipt"),Request.ToString()) ||
        !Data->HasField(TEXT("created_world_tick")) || !Integer(Data,TEXT("created_world_tick"),Out.CreatedWorldTick) ||
        Out.CreatedWorldTick<0 || Out.CreatedWorldTick>Tick ||
        !Data->TryGetObjectField(TEXT("definition_provenance"),Provenance) || !Provenance || !*Provenance ||
        !Data->TryGetArrayField(TEXT("nodes"),Nodes) || !Nodes)
    { if (Error.IsEmpty()) Error=TEXT("Generated geography has no complete immutable construction record."); return false; }
    bool HasReceipt=false; FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(Out.ReceiptId,HasReceipt,Receipt,Error)) return false;
    if (!HasReceipt || Receipt.EventType!=TEXT("world.construction_completed") || Receipt.PrimaryEntity!=Request ||
        Receipt.WorldTick!=Out.CreatedWorldTick || Receipt.PayloadJson!=State ||
        !Receipt.RelatedEntities.Contains(Out.Request.CauseEventId) || !Receipt.RelatedEntities.Contains(Out.Request.ParentLocationId))
    { Error=TEXT("Generated geography differs from its original canonical publication."); return false; }
    Out.DefinitionProvenanceJson=Write(*Provenance); TSet<FOGEntityId> Seen;
    Seen.Add(Out.Request.ParentLocationId);
    for (const auto& Value:*Nodes)
    {
        const TSharedPtr<FJsonObject>* Row=nullptr; FOGConstructedWorldNode Node;
        if (!Value || !Value->TryGetObject(Row) || !Row || !ParseNode(*Row,Node) ||
            !Seen.Contains(Node.ParentLocationId) || Seen.Contains(Node.LocationId))
        { Error=TEXT("Generated location graph has an invalid identity, parent or actual spatial representation."); return false; }
        Seen.Add(Node.LocationId); Out.Nodes.Add(MoveTemp(Node));
    }
    return true;
}

bool FOGWorldConstructionService::Construct(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGWorldConstructionRequest& Request,const FOGStrategicRuleContext& Context,
    TArray<FOGEntityId>& Created,FString& Error)
{
    Created.Reset();
    if (!Store.IsWriteTransactionActive() || Context.WorldTick<0 || !Context.ActorId.IsValid() ||
        !Request.RequestId.IsValid() || !Request.ParentLocationId.IsValid() || !Request.RealityId.IsValid() ||
        !Request.TimeDomainId.IsValid() || !Request.CauseEventId.IsValid() || !Request.DefinitionId.IsValid() || Request.Seed<0)
    { Error=TEXT("Geography publication requires the current canonical gameplay transaction and exact causal request."); return false; }
    bool Found=false; FOGWorldConstructionSnapshot Previous;
    if (!Read(Store,Request.RequestId,Context.WorldTick,Found,Previous,Error)) return false;
    if (Found)
    {
        if (Write(Intent(Previous.Request))!=Write(Intent(Request)))
        { Error=TEXT("This construction identity already belongs to different canonical geography; existing locations cannot reroll."); return false; }
        for (const auto& Node:Previous.Nodes) Created.Add(Node.LocationId);
        return true;
    }
    auto* Library=UOGDefinitionLibrary::Get(); auto* Definition=Library?Cast<UOGWorldConstructionDefinition>(
        Library->Resolve(UOGWorldConstructionDefinition::SystemId(),Request.DefinitionId)):nullptr;
    if (!Definition || !Definition->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The actual operational World-construction source is unavailable."); return false; }
    FOGWorldEvent Cause; FOGLocationRecord Parent; FOGRealityNodeRecord Reality; FOGTimeDomainRecord Time;
    if (!Store.TryReadWorldEvent(Request.CauseEventId,Found,Cause,Error) || !Found ||
        !Definition->AllowedCauseEventTypes.Contains(Cause.EventType) || Cause.WorldTick!=Context.WorldTick ||
        (Cause.PrimaryEntity!=Context.ActorId && Cause.PrimaryEntity!=Context.SubjectId &&
         !Cause.RelatedEntities.Contains(Context.ActorId) && !Cause.RelatedEntities.Contains(Request.ParentLocationId)) ||
        !Store.TryReadLocation(Request.ParentLocationId,Found,Parent,Error) || !Found || Parent.LatestGeometryWorldTick>Context.WorldTick ||
        !Store.TryReadRealityNode(Request.RealityId,Found,Reality,Error) || !Found ||
        !Store.TryReadTimeDomain(Request.TimeDomainId,Found,Time,Error) || !Found || Reality.TimeDomainId!=Request.TimeDomainId)
    { if (Error.IsEmpty()) Error=TEXT("World construction lacks its actual permitted cause, parent geography, Reality or local clock."); return false; }
    FOGEntityId ParentReality,ParentTime;
    if (!FOGRealityGraphService(Store).ResolveLocationRealityTime(Request.ParentLocationId,Context.WorldTick,ParentReality,ParentTime,Error)) return false;
    if (ParentReality!=Request.RealityId || ParentTime!=Request.TimeDomainId)
    { Error=TEXT("Contained geographic construction must retain its actual parent's Reality and temporal domain."); return false; }
    FOGStrategicRuleContext C=Context; C.LocationId=Request.ParentLocationId;
    C.Bindings.Add(TEXT("construction"),Request.RequestId); C.Bindings.Add(TEXT("reality"),Request.RealityId);
    C.Bindings.Add(TEXT("time_domain"),Request.TimeDomainId); C.PackageHost=Host;
    bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Definition->EligibilityJson,C,Eligible,Error)) return false;
    if (!Eligible) { Error=TEXT("The current World circumstances do not admit this construction."); return false; }
    TUniquePtr<FOGDefinitionConsumerLease> Lease; TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,Host,Provenance,Error,&Lease)) return false;
    TArray<FOGConstructedWorldNode> Nodes;
    if (!Build(*Definition,Request,Nodes,Error)) return false;
    FTransaction Transaction(Store,Error); if (!Transaction) return false;
    const auto ReceiptId=StableId(TEXT("world_construction_receipt"),Request.RequestId.ToString());
    auto Payload=MakeShared<FJsonObject>(); Payload->SetObjectField(TEXT("request"),Intent(Request));
    Payload->SetObjectField(TEXT("definition_provenance"),Provenance);
    Payload->SetStringField(TEXT("receipt_id"),ReceiptId.ToString()); PutInteger(Payload,TEXT("created_world_tick"),Context.WorldTick);
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Node:Nodes) Rows.Add(MakeShared<FJsonValueObject>(NodeEvidence(Node)));
    Payload->SetArrayField(TEXT("nodes"),Rows);
    if (!Emit(Store,ReceiptId,TEXT("world.construction_completed"),Request.RequestId,Context.WorldTick,Payload,
        {Request.CauseEventId,Request.ParentLocationId},Error)) return false;
    for (const auto& Node:Nodes)
    {
        const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node.Archetype;});
        FOGLocationRecord Existing;
        if (!Archetype || !Store.TryReadLocation(Node.LocationId,Found,Existing,Error)) return false;
        if (Found) { Error=TEXT("Generated location identity collides with existing canonical geography."); return false; }
        FOGLocationRecord Location; Location.LocationId=Node.LocationId; Location.ParentLocationId=Node.ParentLocationId;
        Location.Kind=Archetype->LocationKind; Location.bPhysicallyAccessible=Archetype->bPhysicallyAccessible;
        if (!Store.UpsertLocation(Location,Context.WorldTick,Error) ||
            !FOGRealityGraphService(Store).BindLocationRealityTime(Node.LocationId,Request.RealityId,Request.TimeDomainId,
                ReceiptId,Context.WorldTick,Error)) return false;
        auto Site=MakeShared<FJsonObject>(); Site->SetStringField(TEXT("location_id"),Node.LocationId.ToString());
        Site->SetStringField(TEXT("construction_id"),Request.RequestId.ToString()); Site->SetStringField(TEXT("archetype"),Node.Archetype.ToString());
        Site->SetStringField(TEXT("receipt_id"),ReceiptId.ToString());
        TSharedPtr<FJsonObject> Properties; if (!OGSovereigntyJson::Read(Archetype->PropertiesJson,Properties,Error)) return false;
        Site->SetObjectField(TEXT("properties"),Properties);
        TArray<TSharedPtr<FJsonValue>> Tags; for (const auto Tag:Archetype->Tags) Tags.Add(MakeShared<FJsonValueString>(Tag.ToString()));
        Site->SetArrayField(TEXT("tags"),Tags);
        if (!Save(Store,StableId(TEXT("constructed_site"),Node.LocationId.ToString()),TEXT("constructed_site"),Context.WorldTick,Site,Error)) return false;
    }
    if (!Save(Store,Request.RequestId,TEXT("world_construction"),Context.WorldTick,Payload,Error) || !Transaction.Commit())
    { Created.Reset(); return false; }
    for (const auto& Node:Nodes) Created.Add(Node.LocationId);
    return true;
}
