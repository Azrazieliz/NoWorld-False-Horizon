#include "World/OGWorldSurface.h"
#include "World/OGWorldConstruction.h"
#include "OGSovereigntyJson.h"

using namespace OGSovereigntyJson;
namespace
{
FOGEntityId StateId(const FOGEntityId& Construction,const FOGEntityId& Location)
{ return StableId(TEXT("constructed_surface_state"),Construction.ToString()+TEXT(":")+Location.ToString()); }
FOGEntityId ReceiptId(const FOGEntityId& Request)
{ return StableId(TEXT("world_surface_alteration_receipt"),Request.ToString()); }
FString Coordinate(double V) { return FString::Printf(TEXT("%.17g"),V); }
void Vector(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,const FVector& Value)
{
    TArray<TSharedPtr<FJsonValue>> Values;
    Values.Add(MakeShared<FJsonValueString>(Coordinate(Value.X)));
    Values.Add(MakeShared<FJsonValueString>(Coordinate(Value.Y)));
    Values.Add(MakeShared<FJsonValueString>(Coordinate(Value.Z)));
    Object->SetArrayField(Key,Values);
}
bool Vector(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,FVector& Out)
{
    const TArray<TSharedPtr<FJsonValue>>* Values=nullptr; double V[3];
    if (!Object->TryGetArrayField(Key,Values) || !Values || Values->Num()!=3) return false;
    for (int32 I=0;I<3;++I)
    {
        FString Text;
        if (!(*Values)[I] || !(*Values)[I]->TryGetString(Text) || !LexTryParseString(V[I],*Text) ||
            !FMath::IsFinite(V[I]) || Coordinate(V[I])!=Text) return false;
    }
    Out=FVector(V[0],V[1],V[2]); return true;
}
TArray<TSharedPtr<FJsonValue>> Patches(const TArray<FOGWorldSurfacePatch>& Input)
{
    TArray<TSharedPtr<FJsonValue>> Result;
    for (const auto& P:Input)
    {
        auto Row=MakeShared<FJsonObject>(); PutInteger(Row,TEXT("operation"),static_cast<int64>(P.Operation));
        Vector(Row,TEXT("center"),P.Center); Vector(Row,TEXT("extent"),P.Extent); Vector(Row,TEXT("displacement"),P.Displacement);
        Row->SetBoolField(TEXT("smooth_boundary"),P.bSmoothBoundary); Result.Add(MakeShared<FJsonValueObject>(Row));
    }
    return Result;
}
bool Patches(const TSharedPtr<FJsonObject>& Data,TArray<FOGWorldSurfacePatch>& Out,FString& Error)
{
    Out.Reset(); const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Data->TryGetArrayField(TEXT("patches"),Rows) || !Rows || Rows->IsEmpty()) return false;
    for (const auto& Value:*Rows)
    {
        const TSharedPtr<FJsonObject>* Row=nullptr; FOGWorldSurfacePatch P; int64 Operation=-1;
        if (!Value || !Value->TryGetObject(Row) || !Row || !*Row || !(*Row)->HasField(TEXT("operation")) ||
            !Integer(*Row,TEXT("operation"),Operation) || Operation<0 || Operation>static_cast<int64>(EOGWorldSurfaceChange::RestoreFaces) ||
            !Vector(*Row,TEXT("center"),P.Center) || !Vector(*Row,TEXT("extent"),P.Extent) ||
            !Vector(*Row,TEXT("displacement"),P.Displacement) || !(*Row)->TryGetBoolField(TEXT("smooth_boundary"),P.bSmoothBoundary)) return false;
        P.Operation=static_cast<EOGWorldSurfaceChange>(Operation);
        if (!FOGWorldSurfaceBuilder::ValidatePatch(P,Error)) return false;
        Out.Add(P);
    }
    return true;
}
TSharedPtr<FJsonObject> Intent(const FOGWorldSurfaceAlterationRequest& R,const FOGEntityId& Actor)
{
    auto Data=MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("request_id"),R.RequestId.ToString());
    Data->SetStringField(TEXT("construction_id"),R.ConstructionId.ToString());
    Data->SetStringField(TEXT("location_id"),R.LocationId.ToString());
    Data->SetStringField(TEXT("cause_event_id"),R.CauseEventId.ToString());
    Data->SetStringField(TEXT("actor_id"),Actor.ToString());
    Data->SetStringField(TEXT("definition_id"),R.DefinitionId.ToString());
    return Data;
}
}

bool FOGWorldSurfaceService::Read(IOGWorldStore& Store,const FOGEntityId& Construction,const FOGEntityId& Location,
    int64 Tick,FOGWorldSurfaceState& Out,FString& Error)
{
    Out={};
    if (!Construction.IsValid() || !Location.IsValid() || Tick<0)
    { Error=TEXT("Surface recovery requires actual construction, Location and canonical time."); return false; }
    bool Found=false; TSharedPtr<FJsonObject> State;
    if (!Load(Store,StateId(Construction,Location),TEXT("constructed_surface_state"),Found,State,Error)) return false;
    if (!Found) return true;
    FOGEntityId StoredConstruction,StoredLocation;
    if (!Id(State,TEXT("construction_id"),StoredConstruction) || StoredConstruction!=Construction ||
        !Id(State,TEXT("location_id"),StoredLocation) || StoredLocation!=Location || !Id(State,TEXT("last_receipt_id"),Out.LastReceiptId) ||
        !State->HasField(TEXT("revision")) || !Integer(State,TEXT("revision"),Out.Revision) || Out.Revision<=0 ||
        !State->HasField(TEXT("world_tick")) || !Integer(State,TEXT("world_tick"),Out.UpdatedWorldTick) || Out.UpdatedWorldTick<0 || Out.UpdatedWorldTick>Tick)
    { Error=TEXT("Surface state lost its exact original geography or canonical revision."); return false; }
    const FOGEntityId OriginalReceipt=StableId(TEXT("world_construction_receipt"),Construction.ToString());
    FOGWorldEvent Original;
    if (!Store.TryReadWorldEvent(OriginalReceipt,Found,Original,Error)) return false;
    if (!Found || Original.EventType!=TEXT("world.construction_completed") || Original.PrimaryEntity!=Construction ||
        Original.WorldTick<0 || Original.WorldTick>Out.UpdatedWorldTick)
    { Error=TEXT("Surface history is missing its original canonical geographic construction."); return false; }
    TArray<TArray<FOGWorldSurfacePatch>> History; FOGEntityId Next=Out.LastReceiptId;
    int64 ExpectedRevision=Out.Revision,PreviousTick=Out.UpdatedWorldTick;
    while (Next.IsValid())
    {
        FOGWorldEvent Event; TSharedPtr<FJsonObject> Data; int64 Revision=0,WorldTick=0;
        const TSharedPtr<FJsonObject>* Request=nullptr; const TSharedPtr<FJsonObject>* Provenance=nullptr;
        FOGEntityId C,L,RequestId,CauseId,Actor,Previous,BaseReceipt; FString Definition;
        TArray<FOGWorldSurfacePatch> Batch;
        if (!Store.TryReadWorldEvent(Next,Found,Event,Error)) return false;
        if (!Found || Event.EventType!=TEXT("world.surface_altered") || Event.PrimaryEntity!=Location ||
            !Event.RelatedEntities.Contains(Construction) || !OGSovereigntyJson::Read(Event.PayloadJson,Data,Error) ||
            !Data->HasField(TEXT("revision")) || !Integer(Data,TEXT("revision"),Revision) || Revision!=ExpectedRevision ||
            !Data->HasField(TEXT("world_tick")) || !Integer(Data,TEXT("world_tick"),WorldTick) || WorldTick!=Event.WorldTick || WorldTick>PreviousTick || WorldTick<Original.WorldTick ||
            !Id(Data,TEXT("base_receipt_id"),BaseReceipt) || BaseReceipt!=OriginalReceipt ||
            !Data->HasField(TEXT("previous_receipt_id")) || !Id(Data,TEXT("previous_receipt_id"),Previous,ExpectedRevision>1) || (ExpectedRevision==1 && Previous.IsValid()) ||
            !Data->TryGetObjectField(TEXT("request"),Request) || !Request || !*Request ||
            !Id(*Request,TEXT("construction_id"),C) || C!=Construction || !Id(*Request,TEXT("location_id"),L) || L!=Location ||
            !Id(*Request,TEXT("request_id"),RequestId) || ReceiptId(RequestId)!=Next ||
            !Id(*Request,TEXT("cause_event_id"),CauseId) || !Event.RelatedEntities.Contains(CauseId) ||
            !Id(*Request,TEXT("actor_id"),Actor) || !Event.RelatedEntities.Contains(Actor) ||
            !(*Request)->TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid() ||
            !Data->TryGetObjectField(TEXT("definition_provenance"),Provenance) || !Provenance || !*Provenance ||
            !Patches(Data,Batch,Error))
        { if (Error.IsEmpty()) Error=TEXT("Surface recovery is missing exact causality, source or ordered geometric history."); return false; }
        if (ExpectedRevision==Out.Revision && WorldTick!=Out.UpdatedWorldTick)
        { Error=TEXT("Surface state does not match its most recent immutable receipt."); return false; }
        FOGWorldEvent Cause;
        if (!Store.TryReadWorldEvent(CauseId,Found,Cause,Error)) return false;
        if (!Found || Cause.WorldTick!=WorldTick)
        { Error=TEXT("Surface history is missing its original causal event."); return false; }
        History.Add(MoveTemp(Batch)); PreviousTick=WorldTick; Next=Previous; --ExpectedRevision;
        if (ExpectedRevision<0) { Error=TEXT("Surface history contains an invalid cyclic predecessor."); return false; }
    }
    if (ExpectedRevision!=0) { Error=TEXT("Surface history has a missing predecessor."); return false; }
    for (int32 I=History.Num()-1;I>=0;--I) Out.Patches.Append(History[I]);
    return true;
}

bool FOGWorldSurfaceService::Alter(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGWorldSurfaceAlterationRequest& R,const FOGStrategicRuleContext& Context,FOGEntityId& Receipt,FString& Error)
{
    Receipt={};
    if (!Store.IsWriteTransactionActive() || Context.WorldTick<0 || !Context.ActorId.IsValid() ||
        !R.RequestId.IsValid() || !R.ConstructionId.IsValid() || !R.LocationId.IsValid() || !R.CauseEventId.IsValid() || !R.DefinitionId.IsValid())
    { Error=TEXT("Surface alteration needs its existing canonical transaction, actual actor and exact sourced intent."); return false; }
    bool Found=false; TSharedPtr<FJsonObject> Previous;
    if (!Load(Store,R.RequestId,TEXT("world_surface_alteration"),Found,Previous,Error)) return false;
    if (Found)
    {
        const TSharedPtr<FJsonObject>* Saved=nullptr; FOGWorldEvent Event; bool EventFound=false;
        if (!Previous->TryGetObjectField(TEXT("request"),Saved) || !Saved || Write(*Saved)!=Write(Intent(R,Context.ActorId)) ||
            !Store.TryReadWorldEvent(ReceiptId(R.RequestId),EventFound,Event,Error) || !EventFound ||
            Event.EventType!=TEXT("world.surface_altered") || Event.PrimaryEntity!=R.LocationId || Event.PayloadJson!=Write(Previous))
        { if (Error.IsEmpty()) Error=TEXT("Surface request identity already belongs to different canonical work."); return false; }
        FOGWorldSurfaceState Current;
        if (!Read(Store,R.ConstructionId,R.LocationId,Context.WorldTick,Current,Error)) return false;
        Receipt=Event.EventId; return true;
    }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Rule=Library?Cast<UOGWorldSurfaceAlterationDefinition>(Library->Resolve(UOGWorldSurfaceAlterationDefinition::SystemId(),R.DefinitionId)):nullptr;
    if (!Rule || !Rule->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The actual installed terrain alteration source is unavailable."); return false; }
    FOGWorldConstructionSnapshot Construction;
    if (!FOGWorldConstructionService::Read(Store,R.ConstructionId,Context.WorldTick,Found,Construction,Error)) return false;
    if (!Found || Construction.Request.DefinitionId!=Rule->ConstructionDefinitionId)
    { Error=TEXT("The alteration does not belong to this canonical geographic construction."); return false; }
    auto* Base=Cast<UOGWorldConstructionDefinition>(Library->Resolve(UOGWorldConstructionDefinition::SystemId(),Rule->ConstructionDefinitionId));
    const auto* Node=Construction.Nodes.FindByPredicate([&](const auto& N){return N.LocationId==R.LocationId;});
    const auto* Archetype=Base && Node?Base->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Node->Archetype;}):nullptr;
    if (!Base || !Node || !Archetype || !Base->ValidateDefinition(Error) || !Rule->Archetypes.Contains(Node->Archetype) ||
        Archetype->Surface.Topology==EOGWorldSurfaceTopology::None)
    { if (Error.IsEmpty()) Error=TEXT("This geographic constituent has no compatible source topology for the requested alteration."); return false; }
    FOGWorldEvent Cause; FOGLocationRecord Location; FOGWorldSurfaceState Before;
    if (!Store.TryReadWorldEvent(R.CauseEventId,Found,Cause,Error) || !Found ||
        Cause.WorldTick!=Context.WorldTick || !Rule->AllowedCauseEventTypes.Contains(Cause.EventType) ||
        (Cause.PrimaryEntity!=Context.ActorId && Cause.PrimaryEntity!=Context.SubjectId &&
         !Cause.RelatedEntities.Contains(Context.ActorId) && !Cause.RelatedEntities.Contains(R.LocationId)) ||
        !Store.TryReadLocation(R.LocationId,Found,Location,Error) || !Found ||
        !Read(Store,R.ConstructionId,R.LocationId,Context.WorldTick,Before,Error))
    { if (Error.IsEmpty()) Error=TEXT("Surface alteration lacks its permitted canonical cause or current geography."); return false; }
    const int64 ExpectedTick=Before.Revision?Before.UpdatedWorldTick:Construction.CreatedWorldTick;
    if (Location.ParentLocationId!=Node->ParentLocationId || Location.Kind!=Archetype->LocationKind ||
        Location.bPhysicallyAccessible!=Archetype->bPhysicallyAccessible || Location.CreatedWorldTick!=Construction.CreatedWorldTick ||
        Location.LatestGeometryWorldTick!=ExpectedTick || Before.Revision==MAX_int64)
    { Error=TEXT("The actual Location has an incompatible geometry revision; alteration cannot overwrite it."); return false; }
    FOGStrategicRuleContext C=Context; C.LocationId=R.LocationId; C.PackageHost=Host;
    C.Bindings.Add(TEXT("construction"),R.ConstructionId); C.Bindings.Add(TEXT("surface_location"),R.LocationId);
    bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Rule->EligibilityJson,C,Eligible,Error)) return false;
    if (!Eligible) { Error=TEXT("The actual World circumstances do not admit this terrain change."); return false; }
    TSharedPtr<FJsonObject> Provenance,BaseProvenance; TUniquePtr<FOGDefinitionConsumerLease> Lease,BaseLease;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,Error,&Lease) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Base,Host,BaseProvenance,Error,&BaseLease)) return false;
    if (Write(BaseProvenance)!=Construction.DefinitionProvenanceJson)
    { Error=TEXT("Terrain alteration cannot replace the original construction source with a newer revision."); return false; }
    FOGWorldSurfaceGeometry Geometry;
    if (!FOGWorldSurfaceBuilder::Build(Archetype->Surface,Construction.Request.Seed,Node->RootLocalTransform,Geometry,Error) ||
        !FOGWorldSurfaceBuilder::Apply(Before.Patches,Geometry,Error)) return false;
    const auto OldVertices=Geometry.Vertices; const auto OldFaces=Geometry.FacePresent;
    if (!FOGWorldSurfaceBuilder::Apply(Rule->Patches,Geometry,Error)) return false;
    if (OldVertices==Geometry.Vertices && OldFaces==Geometry.FacePresent)
    { Error=TEXT("The sourced terrain operation has no actual geometric consequence in this Location."); return false; }
    auto Payload=MakeShared<FJsonObject>(); Payload->SetObjectField(TEXT("request"),Intent(R,Context.ActorId));
    Payload->SetObjectField(TEXT("definition_provenance"),Provenance);
    Payload->SetStringField(TEXT("base_receipt_id"),Construction.ReceiptId.ToString());
    Payload->SetStringField(TEXT("previous_receipt_id"),Before.LastReceiptId.IsValid()?Before.LastReceiptId.ToString():FString());
    PutInteger(Payload,TEXT("revision"),Before.Revision+1); PutInteger(Payload,TEXT("world_tick"),Context.WorldTick);
    Payload->SetArrayField(TEXT("patches"),Patches(Rule->Patches));
    const auto Result=ReceiptId(R.RequestId);
    auto State=MakeShared<FJsonObject>(); State->SetStringField(TEXT("construction_id"),R.ConstructionId.ToString());
    State->SetStringField(TEXT("location_id"),R.LocationId.ToString()); State->SetStringField(TEXT("last_receipt_id"),Result.ToString());
    PutInteger(State,TEXT("revision"),Before.Revision+1); PutInteger(State,TEXT("world_tick"),Context.WorldTick);
    FTransaction Transaction(Store,Error); if (!Transaction) return false;
    if (!Emit(Store,Result,TEXT("world.surface_altered"),R.LocationId,Context.WorldTick,Payload,
            {R.ConstructionId,R.CauseEventId,R.RequestId,Context.ActorId},Error) ||
        !Save(Store,R.RequestId,TEXT("world_surface_alteration"),Context.WorldTick,Payload,Error) ||
        !Save(Store,StateId(R.ConstructionId,R.LocationId),TEXT("constructed_surface_state"),Context.WorldTick,State,Error) ||
        !Store.UpsertLocation(Location,Context.WorldTick,Error) || !Transaction.Commit()) return false;
    Receipt=Result; return true;
}
