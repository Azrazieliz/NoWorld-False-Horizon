#include "World/OGWorldConstruction.h"
#include "World/OGSettlementCharter.h"
#include "OGWorldLandmark.h"
#include "OGWorldCatchment.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGEcologySourceState.h"
#include "World/OGEcologyPopulation.h"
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
    if (!Node.TerrainObservationJson.IsEmpty())
        Data->SetStringField(TEXT("terrain_observation_json"),Node.TerrainObservationJson);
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
    if (Data->HasField(TEXT("terrain_observation_json")) &&
        (!Data->TryGetStringField(TEXT("terrain_observation_json"),Out.TerrainObservationJson) || Out.TerrainObservationJson.IsEmpty())) return false;
    if (Data->HasField(TEXT("parent_local_position")))
    {
        const TArray<TSharedPtr<FJsonValue>>* Local=nullptr;
        if (!Data->TryGetArrayField(TEXT("parent_local_position"),Local) || !Local || Local->Num()!=3) return false;
        double Axis[3];
        for (int32 I=0;I<3;++I)
        {
            FString Text;
            if (!(*Local)[I] || !(*Local)[I]->TryGetString(Text) || !LexTryParseString(Axis[I],*Text) ||
                !FMath::IsFinite(Axis[I]) || ExactCoordinate(Axis[I])!=Text) return false;
        }
        Out.AcceptedParentXY=FVector2D(Axis[0],Axis[1]);
    }
    Out.RootLocalTransform=FTransform(FQuat(Coordinates[3],Coordinates[4],Coordinates[5],Coordinates[6]),
        FVector(Coordinates[0],Coordinates[1],Coordinates[2]),FVector(Coordinates[7],Coordinates[8],Coordinates[9]));
    return !Out.Layer.IsNone() && !Out.Archetype.IsNone() && Out.RootLocalTransform.IsValid() &&
        Out.RootLocalTransform.GetScale3D().GetMin()>0;
}
FOGEntityId WorkIdFor(const FOGEntityId& Request)
{ return StableId(TEXT("world_construction_work"),Request.ToString()); }
FOGEntityId AdmissionIdFor(const FOGEntityId& Request)
{ return StableId(TEXT("world_construction_admission"),Request.ToString()); }
FOGEntityId PageIdFor(const FOGEntityId& Work,int64 Page)
{ return StableId(TEXT("world_construction_page"),Work.ToString()+TEXT(":")+LexToString(Page)); }

TSharedPtr<FJsonObject> ContextEvidence(const FOGStrategicRuleContext& Context)
{
    auto Out=MakeShared<FJsonObject>();
    const auto Put=[&](const TCHAR* Key,const FOGEntityId& Id){if (Id.IsValid()) Out->SetStringField(Key,Id.ToString());};
    Put(TEXT("actor"),Context.ActorId); Put(TEXT("subject"),Context.SubjectId); Put(TEXT("target"),Context.TargetId);
    Put(TEXT("location"),Context.LocationId); Put(TEXT("territory"),Context.TerritoryId);
    PutInteger(Out,TEXT("world_tick"),Context.WorldTick);
    auto Bindings=MakeShared<FJsonObject>(); TArray<FName> Keys; Context.Bindings.GetKeys(Keys);
    Keys.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto Key:Keys) if (Context.Bindings[Key].IsValid()) Bindings->SetStringField(Key.ToString(),Context.Bindings[Key].ToString());
    Out->SetObjectField(TEXT("bindings"),Bindings);
    if (Context.Facts) Out->SetObjectField(TEXT("facts"),Context.Facts);
    if (Context.Evidence) Out->SetObjectField(TEXT("evidence"),Context.Evidence);
    return Out;
}
bool ParseContext(const TSharedPtr<FJsonObject>& Data,FOGStrategicRuleContext& Out,FString& Error)
{
    Out={}; const TSharedPtr<FJsonObject>* Bindings=nullptr;
    if (!Data || !Id(Data,TEXT("actor"),Out.ActorId) || !Id(Data,TEXT("subject"),Out.SubjectId,false) ||
        !Id(Data,TEXT("target"),Out.TargetId,false) || !Id(Data,TEXT("location"),Out.LocationId,false) ||
        !Id(Data,TEXT("territory"),Out.TerritoryId,false) || !Integer(Data,TEXT("world_tick"),Out.WorldTick) || Out.WorldTick<0 ||
        !Data->TryGetObjectField(TEXT("bindings"),Bindings) || !Bindings || !*Bindings)
    { Error=TEXT("Geographic work lost its original canonical actor, scope or bindings."); return false; }
    for (const auto& Pair:(*Bindings)->Values)
    {
        FString Value; FGuid Identity;
        if (!Pair.Value || !Pair.Value->TryGetString(Value) || !FGuid::Parse(Value,Identity) || !Identity.IsValid())
        { Error=TEXT("Geographic work contains an invalid retained entity binding."); return false; }
        Out.Bindings.Add(FName(*Pair.Key),FOGEntityId(Identity));
    }
    const TSharedPtr<FJsonObject>* Object=nullptr;
    if (Data->TryGetObjectField(TEXT("facts"),Object) && Object) Out.Facts=*Object;
    if (Data->TryGetObjectField(TEXT("evidence"),Object) && Object && *Object)
    {
        // Predicates record actual observations into Context.Evidence.
        // Never let these writes replace the immutable admission's fields.
        Out.Evidence=MakeShared<FJsonObject>();
        Out.Evidence->Values=(*Object)->Values;
    }
    return true;
}

bool GeographyWitness(IOGWorldStore& Store,const FOGWorldConstructionRequest& Request,int64 Tick,
    TSharedPtr<FJsonObject>& Out,FString& Error)
{
    Out=MakeShared<FJsonObject>(); bool Found=false;
    FOGEntityId RealityId,TimeId;
    if (!FOGRealityGraphService(Store).ResolveLocationRealityTime(Request.ParentLocationId,Tick,RealityId,TimeId,Error)) return false;
    if (RealityId!=Request.RealityId || TimeId!=Request.TimeDomainId)
    { Error=TEXT("Geographic work no longer belongs to its original Reality and local clock."); return false; }
    TArray<TSharedPtr<FJsonValue>> Locations,Realities,Times;
    TSet<FOGEntityId> Seen; auto Current=Request.ParentLocationId;
    while (Current.IsValid())
    {
        FOGLocationRecord L;
        if (Seen.Contains(Current) || !Store.TryReadLocation(Current,Found,L,Error) || !Found ||
            L.CreatedWorldTick>Tick || L.LatestGeometryWorldTick>Tick)
        { if (Error.IsEmpty()) Error=TEXT("Geographic planning requires an actual noncyclic parent geography."); return false; }
        Seen.Add(Current); auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("id"),Current.ToString()); Row->SetStringField(TEXT("parent"),L.ParentLocationId.ToString());
        Row->SetStringField(TEXT("kind"),L.Kind.ToString()); Row->SetStringField(TEXT("territory"),L.TerritoryId.ToString());
        Row->SetBoolField(TEXT("accessible"),L.bPhysicallyAccessible);
        PutInteger(Row,TEXT("created"),L.CreatedWorldTick); PutInteger(Row,TEXT("geometry"),L.LatestGeometryWorldTick);
        Locations.Add(MakeShared<FJsonValueObject>(Row)); Current=L.ParentLocationId;
    }
    Seen.Reset(); Current=Request.RealityId;
    while (Current.IsValid())
    {
        FOGRealityNodeRecord R;
        if (Seen.Contains(Current) || !Store.TryReadRealityNode(Current,Found,R,Error) || !Found)
        { if (Error.IsEmpty()) Error=TEXT("Geographic planning requires its actual noncyclic Reality lineage."); return false; }
        Seen.Add(Current); auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("id"),Current.ToString()); Row->SetStringField(TEXT("parent"),R.ParentRealityId.ToString());
        Row->SetStringField(TEXT("kind"),R.Kind.ToString()); Row->SetStringField(TEXT("rank"),R.WorldRankId.ToString());
        Row->SetStringField(TEXT("time"),R.TimeDomainId.ToString()); Row->SetStringField(TEXT("law"),R.LawProfileId.ToString());
        Row->SetStringField(TEXT("state"),R.StateJson); Realities.Add(MakeShared<FJsonValueObject>(Row)); Current=R.ParentRealityId;
    }
    Seen.Reset(); Current=Request.TimeDomainId;
    while (Current.IsValid())
    {
        FOGTimeDomainRecord T;
        if (Seen.Contains(Current) || !Store.TryReadTimeDomain(Current,Found,T,Error) || !Found || T.CreatedWorldTick>Tick)
        { if (Error.IsEmpty()) Error=TEXT("Geographic planning requires its actual noncyclic local clock lineage."); return false; }
        Seen.Add(Current); auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("id"),Current.ToString()); Row->SetStringField(TEXT("parent"),T.ParentTimeDomainId.ToString());
        Row->SetStringField(TEXT("calendar"),T.CalendarId.ToString()); Row->SetStringField(TEXT("state"),T.StateJson);
        PutInteger(Row,TEXT("rate_numerator"),T.RateNumerator); PutInteger(Row,TEXT("rate_denominator"),T.RateDenominator);
        PutInteger(Row,TEXT("parent_epoch"),T.ParentEpochTick); PutInteger(Row,TEXT("local_epoch"),T.LocalEpochTick);
        PutInteger(Row,TEXT("created"),T.CreatedWorldTick); Times.Add(MakeShared<FJsonValueObject>(Row)); Current=T.ParentTimeDomainId;
    }
    Out->SetArrayField(TEXT("locations"),Locations); Out->SetArrayField(TEXT("realities"),Realities); Out->SetArrayField(TEXT("time_domains"),Times);
    return true;
}
bool ReadAdmission(IOGWorldStore& Store,const FOGEntityId& WorkId,const TSharedPtr<FJsonObject>& State,
    TSharedPtr<FJsonObject>& Admission,FOGWorldConstructionRequest& Request,FOGStrategicRuleContext& Context,FString& Error)
{
    const TSharedPtr<FJsonObject>* Saved=nullptr; const TSharedPtr<FJsonObject>* RequestData=nullptr; const TSharedPtr<FJsonObject>* ContextData=nullptr;
    if (!State || !State->TryGetObjectField(TEXT("admission"),Saved) || !Saved || !*Saved ||
        !(*Saved)->TryGetObjectField(TEXT("request"),RequestData) || !RequestData || !ParseRequest(*RequestData,Request,Error) ||
        WorkIdFor(Request.RequestId)!=WorkId || !(*Saved)->TryGetObjectField(TEXT("context"),ContextData) || !ContextData ||
        !ParseContext(*ContextData,Context,Error)) return false;
    bool Found=false; FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(AdmissionIdFor(Request.RequestId),Found,Receipt,Error)) return false;
    if (!Found || Receipt.EventType!=TEXT("world.construction_requested") || Receipt.PrimaryEntity!=Request.RequestId ||
        Receipt.WorldTick!=Context.WorldTick ||
        !Receipt.RelatedEntities.Contains(Request.CauseEventId) || !Receipt.RelatedEntities.Contains(WorkId))
    { Error=TEXT("Geographic work no longer matches its immutable canonical admission."); return false; }
    if (Receipt.PayloadJson!=Write(*Saved))
    {
        // Older completed-but-deferred work could save the LAST predicate
        // observations over the original evidence object. The immutable
        // request is authoritative. Only that one field may be restored,
        // and only if the resulting full admission is byte-identical.
        TSharedPtr<FJsonObject> Original;
        const TSharedPtr<FJsonObject> *OriginalContext=nullptr,*OriginalEvidence=nullptr,*Progress=nullptr;
        FString Status; bool Complete=false; int64 Checkpoint=-1;
        if (Receipt.EventId!=AdmissionIdFor(Request.RequestId) || !Receipt.RelatedEntities.Contains(Request.ParentLocationId) ||
            !State->TryGetStringField(TEXT("status"),Status) || Status!=TEXT("deferred") ||
            !State->TryGetObjectField(TEXT("progress"),Progress) || !Progress || !*Progress ||
            !Integer(*Progress,TEXT("checkpoint"),Checkpoint,-1) || Checkpoint<=0 ||
            !(*Progress)->TryGetBoolField(TEXT("complete"),Complete) || !Complete ||
            !(*ContextData)->HasTypedField<EJson::Object>(TEXT("evidence")) ||
            !OGSovereigntyJson::Read(Receipt.PayloadJson,Original,Error) ||
            !Original->TryGetObjectField(TEXT("context"),OriginalContext) || !OriginalContext || !*OriginalContext ||
            !(*OriginalContext)->TryGetObjectField(TEXT("evidence"),OriginalEvidence) || !OriginalEvidence || !*OriginalEvidence)
        { Error=TEXT("The saved construction admission changed outside its immutable request."); return false; }
        (*ContextData)->SetObjectField(TEXT("evidence"),*OriginalEvidence);
        if (Receipt.PayloadJson!=Write(*Saved) || !ParseContext(*ContextData,Context,Error))
        { Error=TEXT("Construction cannot use a different actor, source or request than the original admission."); return false; }
    }
    Admission=*Saved; return true;
}
bool ContextWitness(IOGWorldStore& Store,const FOGStrategicRuleContext& Context,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    Out=MakeShared<FJsonObject>(); TArray<FOGEntityId> Identities;
    for (const auto& Id:{Context.ActorId,Context.SubjectId,Context.TargetId,Context.LocationId,Context.TerritoryId})
        if (Id.IsValid()) Identities.AddUnique(Id);
    for (const auto& Pair:Context.Bindings) if (Pair.Value.IsValid()) Identities.AddUnique(Pair.Value);
    Identities.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Id:Identities)
    {
        bool Found=false; FName Kind; FString State; int64 Revision=0;
        if (!Store.TryReadEntity(Id,Found,Kind,State,Revision,Error)) return false;
        // Missing request/effect identities are deliberate unmaterialized
        // operands, not a fabricated canonical entity.
        if (!Found) continue;
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("kind"),Kind.ToString());
        PutInteger(Row,TEXT("revision"),Revision); Out->SetObjectField(Id.ToString(),Row);
    }
    return true;
}
TSharedPtr<FJsonObject> ProgressEvidence(const FOGWorldConstructionPlanProgress& Progress,int64 Checkpoint)
{
    auto Out=MakeShared<FJsonObject>(); PutInteger(Out,TEXT("layer"),Progress.Layer); PutInteger(Out,TEXT("parent"),Progress.Parent);
    PutInteger(Out,TEXT("ordinal"),Progress.Ordinal); PutInteger(Out,TEXT("parent_start"),Progress.ParentStart);
    PutInteger(Out,TEXT("node_count"),Progress.Nodes.Num()); PutInteger(Out,TEXT("checkpoint"),Checkpoint);
    Out->SetBoolField(TEXT("complete"),Progress.bComplete); return Out;
}

// A deferred plan has already completed all geometric calculation. Check
// the same live witnesses cheaply before reopening the immutable page chain.
// This only routes retries; final authorization is still transactional.
bool CanReopenDeferred(IOGWorldStore& Store,FOGOptionalPackageHost* Host,int64 Tick,
    const TSharedPtr<FJsonObject>& Admission,const FOGWorldConstructionRequest& Request,
    const UOGWorldConstructionDefinition& Definition,FOGStrategicRuleContext Context,
    TSet<FOGEntityId>& WaitFor,bool& ClockDependent,FString& Error)
{
    const TSharedPtr<FJsonObject> *OriginalGeography=nullptr,*OriginalAuthority=nullptr;
    TSharedPtr<FJsonObject> Actual;
    if (!Admission->TryGetObjectField(TEXT("geography_witness"),OriginalGeography) || !OriginalGeography ||
        !Admission->TryGetObjectField(TEXT("authority_witness"),OriginalAuthority) || !OriginalAuthority) return false;
    if (!GeographyWitness(Store,Request,Tick,Actual,Error) || Write(Actual)!=Write(*OriginalGeography))
    {
        WaitFor.Add(Request.ParentLocationId); WaitFor.Add(Request.RealityId); WaitFor.Add(Request.TimeDomainId);
        for (const auto& Witness:{*OriginalGeography,Actual})
            if (Witness) for (const auto* Name:{TEXT("locations"),TEXT("realities"),TEXT("time_domains")})
            {
                const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
                if (!Witness->TryGetArrayField(Name,Rows)) continue;
                for (const auto& Value:*Rows)
                {
                    const TSharedPtr<FJsonObject>* Row=nullptr; FOGEntityId Scope;
                    if (Value && Value->TryGetObject(Row) && Row && *Row && Id(*Row,TEXT("id"),Scope)) WaitFor.Add(Scope);
                }
            }
        return false;
    }
    if (!ContextWitness(Store,Context,Actual,Error) || Write(Actual)!=Write(*OriginalAuthority))
    {
        for (const auto& Id:{Context.ActorId,Context.SubjectId,Context.TargetId,Context.LocationId,Context.TerritoryId})
            if (Id.IsValid()) WaitFor.Add(Id);
        for (const auto& Pair:Context.Bindings) if (Pair.Value.IsValid()) WaitFor.Add(Pair.Value);
        return false;
    }
    Context.WorldTick=Tick; Context.LocationId=Request.ParentLocationId; Context.PackageHost=Host;
    Context.Bindings.Add(TEXT("construction"),Request.RequestId); Context.Bindings.Add(TEXT("reality"),Request.RealityId);
    Context.Bindings.Add(TEXT("time_domain"),Request.TimeDomainId);
    bool Eligible=false; TSharedPtr<FJsonObject> Predicate;
    if (!OGSovereigntyJson::Read(Definition.EligibilityJson,Predicate,Error)) return false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Predicate,Context,Eligible,Error) || !Eligible)
    {
        // An arbitrary authored predicate need not be local to the
        // geography. A wildcard wake must never imply predicate success.
        TArray<TSharedPtr<FJsonObject>> Remaining{Predicate};
        while (!Remaining.IsEmpty() && !ClockDependent)
        {
            const auto Node=Remaining.Pop(EAllowShrinking::No);
            if (!Node) continue;
            FString Source;
            if (Node->TryGetStringField(TEXT("source"),Source))
                ClockDependent=Source==TEXT("tick") || Source==TEXT("control") || Source==TEXT("rank") ||
                    Source==TEXT("resource") || Source==TEXT("capability");
            const TSharedPtr<FJsonObject>* Child=nullptr;
            if (Node->TryGetObjectField(TEXT("not"),Child) && Child) Remaining.Add(*Child);
            for (const auto* Name:{TEXT("any"),TEXT("all")})
            {
                const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
                if (Node->TryGetArrayField(Name,Items))
                    for (const auto& Value:*Items)
                        if (Value && Value->TryGetObject(Child) && Child) Remaining.Add(*Child);
            }
        }
        WaitFor.Add(FOGEntityId()); return false;
    }
    return true;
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
    TSharedPtr<FJsonObject> Witness,Authority;
    if (!GeographyWitness(Store,Request,Context.WorldTick,Witness,Error) || !ContextWitness(Store,Context,Authority,Error)) return false;
    const auto WorkId=WorkIdFor(Request.RequestId);
    TSharedPtr<FJsonObject> Existing;
    if (!Load(Store,WorkId,TEXT("world_construction_work"),Found,Existing,Error)) return false;
    if (Found)
    {
        TSharedPtr<FJsonObject> Admission; FOGWorldConstructionRequest Original; FOGStrategicRuleContext OriginalContext;
        if (!ReadAdmission(Store,WorkId,Existing,Admission,Original,OriginalContext,Error)) return false;
        if (Write(Intent(Original))!=Write(Intent(Request)) || OriginalContext.ActorId!=Context.ActorId)
        { Error=TEXT("This geographic work identity already belongs to a different admitted request."); return false; }
        Created.Add(WorkId); return true;
    }
    auto Admission=MakeShared<FJsonObject>(); Admission->SetObjectField(TEXT("request"),Intent(Request));
    Admission->SetObjectField(TEXT("context"),ContextEvidence(Context)); Admission->SetObjectField(TEXT("definition_provenance"),Provenance);
    Admission->SetObjectField(TEXT("geography_witness"),Witness); Admission->SetObjectField(TEXT("authority_witness"),Authority);
    Admission->SetStringField(TEXT("cause_payload"),Cause.PayloadJson);
    Admission->SetStringField(TEXT("cause_type"),Cause.EventType.ToString());
    auto Work=MakeShared<FJsonObject>(); Work->SetObjectField(TEXT("admission"),Admission);
    Work->SetObjectField(TEXT("progress"),ProgressEvidence({},0)); Work->SetStringField(TEXT("status"),TEXT("pending"));
    FOGWorldEvent AdmissionReceipt; AdmissionReceipt.EventId=AdmissionIdFor(Request.RequestId);
    AdmissionReceipt.EventType=TEXT("world.construction_requested"); AdmissionReceipt.PrimaryEntity=Request.RequestId;
    AdmissionReceipt.WorldTick=Context.WorldTick; AdmissionReceipt.PayloadJson=Write(Admission);
    AdmissionReceipt.RelatedEntities={Request.CauseEventId,Request.ParentLocationId,WorkId};
    // Planning evidence contains technical source/context witnesses, not a
    // player-facing accomplishment. Only actual completed geography is public.
    AdmissionReceipt.bChronicleEligible=false;
    FTransaction Transaction(Store,Error); if (!Transaction) return false;
    if (!Save(Store,WorkId,TEXT("world_construction_work"),Context.WorldTick,Work,Error) ||
        !Store.AppendWorldEvent(AdmissionReceipt,Error) || !Transaction.Commit()) return false;
    Created.Add(WorkId); return true;
}

struct FOGWorldConstructionReadCursor
{
    TSet<FOGEntityId> Seen;
    FString ProgressProof;
    int64 ReadPages=0;
};

FOGEntityId FOGWorldConstructionService::RequestedWork(const FOGWorldEvent& Event)
{
    if (Event.EventType!=TEXT("world.construction_requested") || !Event.PrimaryEntity.IsValid() ||
        Event.EventId!=AdmissionIdFor(Event.PrimaryEntity)) return {};
    const auto Work=WorkIdFor(Event.PrimaryEntity);
    return Event.RelatedEntities.Contains(Work)?Work:FOGEntityId();
}

bool FOGWorldConstructionService::PrepareWork(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGEntityId& WorkId,int64 Tick,FOGWorldConstructionPreparedWork& Out,FString& Error)
{
    if (!OpenWork(Store,Host,WorkId,Tick,Out,Error,nullptr)) return false;
    while (Out.Reopening) if (!RestorePage(Store,Tick,Out,Error)) return false;
    return true;
}

bool FOGWorldConstructionService::OpenWork(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGEntityId& WorkId,int64 Tick,FOGWorldConstructionPreparedWork& Out,FString& Error,
    FOGWorldConstructionPreparedWork* Warm,TSet<FOGEntityId>* WaitFor)
{
    Out={}; Error.Reset(); bool Found=false; FName Kind; FString Text; int64 Revision=0;
    if (!IsInGameThread() || Store.IsWriteTransactionActive() || Tick<0 ||
        !Store.TryReadEntity(WorkId,Found,Kind,Text,Revision,Error) || !Found || Kind!=TEXT("world_construction_work")) return false;
    TSharedPtr<FJsonObject> State,Admission; FOGWorldConstructionRequest Request; FOGStrategicRuleContext Context;
    if (!OGSovereigntyJson::Read(Text,State,Error) || !ReadAdmission(Store,WorkId,State,Admission,Request,Context,Error)) return false;
    FString Status;
    if (!State->TryGetStringField(TEXT("status"),Status) || (Status!=TEXT("pending") && Status!=TEXT("planning") && Status!=TEXT("deferred")))
    { Error=TEXT("This geographic work has no pending planning responsibility."); return false; }
    auto* Library=UOGDefinitionLibrary::Get(); auto* Definition=Library?Cast<UOGWorldConstructionDefinition>(
        Library->Resolve(UOGWorldConstructionDefinition::SystemId(),Request.DefinitionId)):nullptr;
    TSharedPtr<FJsonObject> Provenance; const TSharedPtr<FJsonObject>* OriginalSource=nullptr;
    if (!Definition || !Admission->TryGetObjectField(TEXT("definition_provenance"),OriginalSource) || !OriginalSource ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,Host,Provenance,Error,&Out.Consumer)) return false;
    if (Write(Provenance)!=Write(*OriginalSource))
    { Error=TEXT("Pending geography requires its original exact construction source revision."); return false; }
    if (Status==TEXT("deferred") && WaitFor &&
        !CanReopenDeferred(Store,Host,Tick,Admission,Request,*Definition,Context,*WaitFor,Out.bRetryOnClockChange,Error)) return false;
    if (!CapturePlanInput(*Definition,Request,Out.Input,Error)) return false;
    const TSharedPtr<FJsonObject>* Progress=nullptr;
    int64 Layer=0,Parent=0,Ordinal=0,Start=0,Count=0,Checkpoint=0;
    if (!State->TryGetObjectField(TEXT("progress"),Progress) || !Progress ||
        !Integer(*Progress,TEXT("layer"),Layer) || !Integer(*Progress,TEXT("parent"),Parent) ||
        !Integer(*Progress,TEXT("ordinal"),Ordinal) || !Integer(*Progress,TEXT("parent_start"),Start) ||
        !Integer(*Progress,TEXT("node_count"),Count) || !Integer(*Progress,TEXT("checkpoint"),Checkpoint) ||
        Layer<0 || Layer>Out.Input.Layers.Num() || Parent<0 || Parent>MAX_int32 || Ordinal<0 || Ordinal>MAX_int32 ||
        Start<0 || Start>Count || Count<0 || Count>MAX_int32 || Checkpoint<0 ||
        !(*Progress)->TryGetBoolField(TEXT("complete"),Out.Progress.bComplete) ||
        (Out.Progress.bComplete && Layer!=Out.Input.Layers.Num()))
    { Error=TEXT("Geographic work has an invalid durable planning cursor."); return false; }
    Out.Progress.Layer=static_cast<int32>(Layer); Out.Progress.Parent=static_cast<int32>(Parent);
    Out.Progress.Ordinal=static_cast<int32>(Ordinal); Out.Progress.ParentStart=static_cast<int32>(Start);
    Out.WorkId=WorkId; Out.Revision=Revision; Out.Checkpoint=Checkpoint; Out.RetainedNodes=static_cast<int32>(Count);
    Out.AdmissionJson=Write(Admission);
    if (Checkpoint==0)
    {
        if (Count!=0 || Layer!=0 || Parent!=0 || Start!=0 || Ordinal!=0 || Out.Progress.bComplete || Status!=TEXT("pending"))
        { Error=TEXT("A new geographic request cannot start from an unreceipted frontier."); return false; }
        return true;
    }
    if ((Status==TEXT("deferred"))!=Out.Progress.bComplete || Status==TEXT("pending"))
    { Error=TEXT("The saved planning status and completed frontier disagree."); return false; }
    const auto Proof=Write(*Progress);
    // Only the same live Store generation can supply a warm, already
    // committed value copy. Neither the old lease nor its source is reused.
    if (Warm && !Warm->Reopening && Warm->WorkId==WorkId && Warm->Revision==Revision &&
        Warm->AdmissionJson==Out.AdmissionJson && Warm->Checkpoint==Checkpoint && Warm->RetainedNodes==Count &&
        Warm->Progress.Nodes.Num()==Count && Warm->Progress.Anchors.Num()==Count &&
        Warm->Progress.ParentLocalPositions.Num()==Count && Write(ProgressEvidence(Warm->Progress,Checkpoint))==Proof)
    {
        Out.Progress=MoveTemp(Warm->Progress); Out.RetainedTextBytes=Warm->RetainedTextBytes;
        return true;
    }
    Out.Reopening=MakeShared<FOGWorldConstructionReadCursor>();
    Out.Reopening->ProgressProof=Proof;
    Out.Reopening->Seen.Add(Request.ParentLocationId);
    return true;
}

bool FOGWorldConstructionService::RestorePage(IOGWorldStore& Store,int64 Tick,FOGWorldConstructionPreparedWork& Out,FString& Error)
{
    bool Found=false; FName Kind; FString Text; int64 Revision=0;
    if (!IsInGameThread() || Store.IsWriteTransactionActive() || Tick<0 || !Out.Reopening ||
        !Out.Consumer || !Out.Consumer->ValidateResidency(Error) ||
        !Store.TryReadEntity(Out.WorkId,Found,Kind,Text,Revision,Error) || !Found ||
        Kind!=TEXT("world_construction_work") || Revision!=Out.Revision || Out.Reopening->ReadPages>=Out.Checkpoint)
    { if (Error.IsEmpty()) Error=TEXT("The geographic continuation changed during recovery."); return false; }
    const auto WorkId=Out.WorkId;
    const int64 Checkpoint=Out.Checkpoint,Page=Out.Reopening->ReadPages+1;
    auto& Seen=Out.Reopening->Seen;
    {
        TSharedPtr<FJsonObject> SavedPage; const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        int64 Begin=0,Index=0; FOGEntityId PageWork;
        if (!Load(Store,PageIdFor(WorkId,Page),TEXT("world_construction_page"),Found,SavedPage,Error) || !Found ||
            !Id(SavedPage,TEXT("work_id"),PageWork) || PageWork!=WorkId || !Integer(SavedPage,TEXT("checkpoint"),Index) || Index!=Page ||
            !Integer(SavedPage,TEXT("begin"),Begin) || Begin!=Out.Progress.Nodes.Num() ||
            !SavedPage->TryGetArrayField(TEXT("nodes"),Rows) || !Rows)
        { Error=TEXT("Geographic continuation lost an exact retained planning page."); return false; }
        FOGWorldEvent PageReceipt; bool HasReceipt=false;
        if (!Store.TryReadWorldEvent(StableId(TEXT("world_construction_checkpoint_receipt"),PageIdFor(WorkId,Page).ToString()),
            HasReceipt,PageReceipt,Error) || !HasReceipt || PageReceipt.EventType!=TEXT("world.construction_planning_checkpoint") ||
            PageReceipt.PrimaryEntity!=WorkId || PageReceipt.WorldTick>Tick || PageReceipt.PayloadJson!=Write(SavedPage))
        { Error=TEXT("Geographic continuation differs from its immutable checkpoint receipt."); return false; }
        if (Page==Checkpoint)
        {
            const TSharedPtr<FJsonObject>* PageProgress=nullptr;
            if (!SavedPage->TryGetObjectField(TEXT("progress"),PageProgress) || !PageProgress || Write(*PageProgress)!=Out.Reopening->ProgressProof)
            { Error=TEXT("Geographic cursor differs from its latest immutable planning receipt."); return false; }
        }
        for (const auto& Value:*Rows)
        {
            const TSharedPtr<FJsonObject>* Row=nullptr; FOGConstructedWorldNode Node; int64 Anchor=INDEX_NONE;
            const TArray<TSharedPtr<FJsonValue>>* Local=nullptr; double Coordinates[3];
            if (!Value || !Value->TryGetObject(Row) || !Row || !ParseNode(*Row,Node) ||
                !Integer(*Row,TEXT("source_anchor"),Anchor) || Anchor<INDEX_NONE || Anchor>MAX_int32 ||
                !(*Row)->TryGetArrayField(TEXT("parent_local_position"),Local) || !Local || Local->Num()!=3 ||
                !Seen.Contains(Node.ParentLocationId) || Seen.Contains(Node.LocationId))
            { Error=TEXT("Geographic continuation contains an invalid exact placement."); return false; }
            for (int32 I=0;I<3;++I)
            {
                FString V;
                if (!(*Local)[I] || !(*Local)[I]->TryGetString(V) || !LexTryParseString(Coordinates[I],*V) ||
                    !FMath::IsFinite(Coordinates[I]) || ExactCoordinate(Coordinates[I])!=V)
                { Error=TEXT("Geographic continuation lost an exact parent-local coordinate."); return false; }
            }
            if (Out.Progress.Nodes.Num()>=Out.RetainedNodes)
            { Error=TEXT("The planning page exceeds its retained node count."); return false; }
            Out.RetainedTextBytes+=Node.TerrainObservationJson.GetAllocatedSize();
            Seen.Add(Node.LocationId); Out.Progress.Nodes.Add(MoveTemp(Node)); Out.Progress.Anchors.Add(static_cast<int32>(Anchor));
            Out.Progress.ParentLocalPositions.Add(FVector(Coordinates[0],Coordinates[1],Coordinates[2]));
        }
    }
    Out.Reopening->ReadPages=Page;
    if (Page<Checkpoint) return true;
    if (Out.Progress.Nodes.Num()!=Out.RetainedNodes) { Error=TEXT("Geographic continuation differs from its retained node count."); return false; }
    Out.Reopening.Reset(); return true;
}

bool FOGWorldConstructionService::CheckpointWork(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    FOGWorldConstructionPreparedWork& Work,int64 Tick,const FString& PlanningFailure,bool& Published,FString& Error)
{
    Published=false; Error.Reset(); bool Found=false; FName Kind; FString Text; int64 Revision=0;
    if (!IsInGameThread() || !Store.IsWriteTransactionActive() || Tick<0 || !Work.WorkId.IsValid() || Work.Reopening ||
        !Store.TryReadEntity(Work.WorkId,Found,Kind,Text,Revision,Error) || !Found || Kind!=TEXT("world_construction_work") ||
        Revision!=Work.Revision)
    { if (Error.IsEmpty()) Error=TEXT("Geographic continuation no longer owns its original work revision."); return false; }
    TSharedPtr<FJsonObject> State,Admission; FOGWorldConstructionRequest Request; FOGStrategicRuleContext Context;
    if (!OGSovereigntyJson::Read(Text,State,Error) || !ReadAdmission(Store,Work.WorkId,State,Admission,Request,Context,Error) ||
        Write(Admission)!=Work.AdmissionJson || Write(Intent(Request))!=Write(Intent(Work.Input.Request))) return false;
    const TSharedPtr<FJsonObject>* SavedProgress=nullptr; int64 SavedCheckpoint=0,SavedCount=0;
    if (!State->TryGetObjectField(TEXT("progress"),SavedProgress) || !SavedProgress ||
        !Integer(*SavedProgress,TEXT("checkpoint"),SavedCheckpoint) || SavedCheckpoint!=Work.Checkpoint ||
        !Integer(*SavedProgress,TEXT("node_count"),SavedCount) || SavedCount!=Work.RetainedNodes ||
        Work.Progress.Nodes.Num()<Work.RetainedNodes || Work.Progress.Nodes.Num()!=Work.Progress.Anchors.Num() ||
        Work.Progress.Nodes.Num()!=Work.Progress.ParentLocalPositions.Num())
    { Error=TEXT("Geographic continuation no longer extends its exact durable frontier."); return false; }
    FTransaction Transaction(Store,Error); if (!Transaction) return false;
    bool Rechecking=false;
    FString Status;
    if (!(*SavedProgress)->TryGetBoolField(TEXT("complete"),Rechecking) || !State->TryGetStringField(TEXT("status"),Status) ||
        (Rechecking && (Status!=TEXT("deferred") || !PlanningFailure.IsEmpty() || !Work.Progress.bComplete ||
            Work.Checkpoint<=0 || Work.RetainedNodes!=Work.Progress.Nodes.Num() ||
            Write(*SavedProgress)!=Write(ProgressEvidence(Work.Progress,Work.Checkpoint)))) ||
        (!Rechecking && (Work.Checkpoint==MAX_int64 || (Status!=TEXT("pending") && Status!=TEXT("planning")))))
    { Error=TEXT("Only unchanged deferred geography may re-use a completed planning frontier."); return false; }
    // Completing a calculation and receiving authority to publish it are
    // separate. Reconsideration must not append empty immutable pages or
    // wake itself indefinitely on its own planning-checkpoint receipt.
    const int64 NextCheckpoint=Rechecking?Work.Checkpoint:Work.Checkpoint+1;
    if (!Rechecking)
    {
        auto Page=MakeShared<FJsonObject>(); Page->SetStringField(TEXT("work_id"),Work.WorkId.ToString());
        PutInteger(Page,TEXT("checkpoint"),NextCheckpoint); PutInteger(Page,TEXT("begin"),Work.RetainedNodes);
        TArray<TSharedPtr<FJsonValue>> Rows;
        for (int32 I=Work.RetainedNodes;I<Work.Progress.Nodes.Num();++I)
        {
            auto Row=NodeEvidence(Work.Progress.Nodes[I]); PutInteger(Row,TEXT("source_anchor"),Work.Progress.Anchors[I]);
            const auto& P=Work.Progress.ParentLocalPositions[I]; TArray<TSharedPtr<FJsonValue>> Local;
            for (double V:{P.X,P.Y,P.Z}) Local.Add(MakeShared<FJsonValueString>(ExactCoordinate(V)));
            Row->SetArrayField(TEXT("parent_local_position"),Local); Rows.Add(MakeShared<FJsonValueObject>(Row));
        }
        Page->SetArrayField(TEXT("nodes"),Rows);
        Page->SetObjectField(TEXT("progress"),ProgressEvidence(Work.Progress,NextCheckpoint));
        if (!PlanningFailure.IsEmpty()) Page->SetStringField(TEXT("technical_failure"),PlanningFailure);
        bool PageExists=false; TSharedPtr<FJsonObject> ExistingPage;
        if (!Load(Store,PageIdFor(Work.WorkId,NextCheckpoint),TEXT("world_construction_page"),PageExists,ExistingPage,Error)) return false;
        if (PageExists) { Error=TEXT("A geographic planning page already belongs to another committed frontier."); return false; }
        if (!Save(Store,PageIdFor(Work.WorkId,NextCheckpoint),TEXT("world_construction_page"),Tick,Page,Error)) return false;
        FOGWorldEvent CheckpointReceipt;
        CheckpointReceipt.EventId=StableId(TEXT("world_construction_checkpoint_receipt"),PageIdFor(Work.WorkId,NextCheckpoint).ToString());
        CheckpointReceipt.EventType=TEXT("world.construction_planning_checkpoint"); CheckpointReceipt.PrimaryEntity=Work.WorkId;
        CheckpointReceipt.WorldTick=Tick; CheckpointReceipt.RelatedEntities={Request.CauseEventId,Request.RequestId};
        CheckpointReceipt.PayloadJson=Write(Page); CheckpointReceipt.bChronicleEligible=false;
        if (!Store.AppendWorldEvent(CheckpointReceipt,Error)) return false;
        State->SetObjectField(TEXT("progress"),ProgressEvidence(Work.Progress,NextCheckpoint));
        State->SetStringField(TEXT("status"),PlanningFailure.IsEmpty()?TEXT("planning"):TEXT("failed"));
    }
    if (!PlanningFailure.IsEmpty()) State->SetStringField(TEXT("technical_failure"),PlanningFailure);
    TSharedPtr<FJsonObject> Provenance; UOGWorldConstructionDefinition* Definition=nullptr;
    FString Deferred;
    if (PlanningFailure.IsEmpty() && Work.Progress.bComplete)
    {
        auto* Library=UOGDefinitionLibrary::Get(); Definition=Library?Cast<UOGWorldConstructionDefinition>(
            Library->Resolve(UOGWorldConstructionDefinition::SystemId(),Request.DefinitionId)):nullptr;
        const TSharedPtr<FJsonObject>* OriginalSource=nullptr; const TSharedPtr<FJsonObject>* OriginalWitness=nullptr;
        const TSharedPtr<FJsonObject>* OriginalAuthority=nullptr;
        TSharedPtr<FJsonObject> Witness,Authority; FOGWorldEvent Cause; FString CauseType,CausePayload;
        if (!Definition || !Work.Consumer || !Work.Consumer->ValidateResidency(Deferred) ||
            !Definition->ValidateDefinition(Deferred) ||
            !Admission->TryGetObjectField(TEXT("definition_provenance"),OriginalSource) || !OriginalSource ||
            !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,Host,Provenance,Deferred) ||
            Write(Provenance)!=Write(*OriginalSource) ||
            !Admission->TryGetObjectField(TEXT("geography_witness"),OriginalWitness) || !OriginalWitness ||
            !GeographyWitness(Store,Request,Tick,Witness,Deferred) || Write(Witness)!=Write(*OriginalWitness) ||
            !Admission->TryGetObjectField(TEXT("authority_witness"),OriginalAuthority) || !OriginalAuthority ||
            !ContextWitness(Store,Context,Authority,Deferred) || Write(Authority)!=Write(*OriginalAuthority) ||
            !Admission->TryGetStringField(TEXT("cause_type"),CauseType) || !Admission->TryGetStringField(TEXT("cause_payload"),CausePayload) ||
            !Store.TryReadWorldEvent(Request.CauseEventId,Found,Cause,Deferred) || !Found || Cause.WorldTick!=Context.WorldTick ||
            Cause.EventType.ToString()!=CauseType || Cause.PayloadJson!=CausePayload ||
            !Definition->AllowedCauseEventTypes.Contains(Cause.EventType))
        { if (Deferred.IsEmpty()) Deferred=TEXT("The original construction source, geography, Reality, clock or causal context changed; publication is deferred without rerolling."); }
        if (Deferred.IsEmpty())
        {
            Context.WorldTick=Tick; Context.LocationId=Request.ParentLocationId; Context.PackageHost=Host;
            Context.Bindings.Add(TEXT("construction"),Request.RequestId); Context.Bindings.Add(TEXT("reality"),Request.RealityId);
            Context.Bindings.Add(TEXT("time_domain"),Request.TimeDomainId); bool Eligible=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,Definition->EligibilityJson,Context,Eligible,Deferred) || !Eligible)
            { if (Deferred.IsEmpty()) Deferred=TEXT("The originally admitted construction is not currently authorized by its source eligibility."); }
        }
        if (!Deferred.IsEmpty())
        {
            FString Prior;
            if (Rechecking && State->TryGetStringField(TEXT("technical_failure"),Prior) && Prior==Deferred)
                return Transaction.Commit();
            State->SetStringField(TEXT("status"),TEXT("deferred")); State->SetStringField(TEXT("technical_failure"),Deferred);
        }
    }
    if (PlanningFailure.IsEmpty() && Deferred.IsEmpty() && Work.Progress.bComplete)
    {
        const auto& Nodes=Work.Progress.Nodes;
        const auto ReceiptId=StableId(TEXT("world_construction_receipt"),Request.RequestId.ToString());
        auto Payload=MakeShared<FJsonObject>(); Payload->SetObjectField(TEXT("request"),Intent(Request));
        Payload->SetObjectField(TEXT("definition_provenance"),Provenance);
        Payload->SetStringField(TEXT("receipt_id"),ReceiptId.ToString()); PutInteger(Payload,TEXT("created_world_tick"),Context.WorldTick);
        TArray<TSharedPtr<FJsonValue>> NodeRows;
        for (int32 Index=0;Index<Nodes.Num();++Index)
        {
            auto Row=NodeEvidence(Nodes[Index]);
            // Preserve the actual sampled face at tile seams. Reversing a
            // rotated/scaled transform can otherwise pick the adjacent face.
            const auto& P=Work.Progress.ParentLocalPositions[Index];
            TArray<TSharedPtr<FJsonValue>> Local;
            for (double V:{P.X,P.Y,P.Z}) Local.Add(MakeShared<FJsonValueString>(ExactCoordinate(V)));
            Row->SetArrayField(TEXT("parent_local_position"),Local);
            NodeRows.Add(MakeShared<FJsonValueObject>(Row));
        }
        Payload->SetArrayField(TEXT("nodes"),NodeRows);
        if (!Emit(Store,ReceiptId,TEXT("world.construction_completed"),Request.RequestId,Context.WorldTick,Payload,
            {Request.CauseEventId,Request.ParentLocationId,Work.WorkId},Error)) return false;
        TMap<FOGContentId,TArray<FString>> EcologyGroups;
        TMap<FString,int32> SettlementOrdinals;
        TMap<FName,TSharedPtr<FJsonObject>> LandmarkActions;
        if (!OGWorldLandmark::Capture(*Definition,LandmarkActions,Error)) return false;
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
            if (Properties->HasField(TEXT("terrain_dependency_v1"))!=(!Node.TerrainObservationJson.IsEmpty()))
            { Error=TEXT("Generated terrain evidence no longer matches its admitted constituent."); return false; }
            if (!Node.TerrainObservationJson.IsEmpty())
            {
                TSharedPtr<FJsonObject> Terrain; FOGEntityId Parent; bool Suitable=false;
                if (!OGSovereigntyJson::Read(Node.TerrainObservationJson,Terrain,Error) ||
                    !Id(Terrain,TEXT("terrain_location_id"),Parent) || Parent!=Node.ParentLocationId ||
                    !Terrain->TryGetBoolField(TEXT("suitable"),Suitable) || !Suitable)
                { Error=TEXT("A generated site lost its actual parent catchment or source suitability."); return false; }
                if (!OGWorldCatchment::Initialize(Store,Request.RequestId,ReceiptId,Node,Context.WorldTick,Error)) return false;
            }
            TArray<TSharedPtr<FJsonValue>> Tags; for (const auto Tag:Archetype->Tags) Tags.Add(MakeShared<FJsonValueString>(Tag.ToString()));
            Site->SetArrayField(TEXT("tags"),Tags);
            if (Archetype->EcologyDefinitionId.IsValid())
            {
                auto* Library=UOGDefinitionLibrary::Get();
                const auto* Rule=Library?Cast<UOGEcologyHarvestDefinition>(Library->Resolve(
                    UOGEcologyHarvestDefinition::SystemId(),Archetype->EcologyDefinitionId)):nullptr;
                if (!Rule || !Rule->bAllowConstructedSites || !Rule->ValidateDefinition(Error) ||
                    Rule->SourceMesh.ToSoftObjectPath()!=Archetype->Mesh.ToSoftObjectPath())
                { if (Error.IsEmpty()) Error=TEXT("The original constructed ecology source is unavailable."); return false; }
                const FString Original=Rule->ConstructedSourceId(Node.LocationId);
                Site->SetStringField(TEXT("ecology_definition_id"),Rule->DefinitionId.ToString());
                Site->SetStringField(TEXT("ecology_source_id"),Original);
                FOGEcologySourceState Population; bool Established=false;
                const TSharedPtr<FJsonObject>* Profile=nullptr;
                if (!FOGEcologyPopulation::Validate(*Archetype,Properties,Rule,Error)) return false;
                Properties->TryGetObjectField(TEXT("population_v1"),Profile);
                if (!FOGEcologySourceState::WriteInitialPopulation(Store,Original,Node.LocationId,Rule->DefinitionId,
                    Archetype->bInitialEcologyOccupied,ReceiptId,Tick,Population,Established,Error,Profile?*Profile:nullptr) || !Established)
                { if (Error.IsEmpty()) Error=TEXT("Generated ecology would replace an existing population member."); return false; }
                auto Ecology=MakeShared<FJsonObject>();
                Ecology->SetStringField(TEXT("source_id"),Original);
                Ecology->SetStringField(TEXT("source_entity_id"),Population.Id.ToString());
                Ecology->SetStringField(TEXT("location_id"),Node.LocationId.ToString());
                Ecology->SetStringField(TEXT("harvest_rule_id"),Rule->DefinitionId.ToString());
                Ecology->SetStringField(TEXT("source_population_revision_after"),LexToString(Population.PopulationRevision));
                Ecology->SetStringField(TEXT("cause_event_id"),ReceiptId.ToString());
                Ecology->SetBoolField(TEXT("initial_occupied"),Archetype->bInitialEcologyOccupied);
                Population.DescribeChange(Ecology,0,0);
                if (!Emit(Store,StableId(TEXT("constructed_ecology_establishment"),Population.Id.ToString()),
                    Archetype->bInitialEcologyOccupied?TEXT("ecology.source_established"):TEXT("ecology.source_vacancy_created"),
                    Population.Id,Tick,Ecology,{Node.LocationId,Population.Id,ReceiptId,Request.RequestId},Error)) return false;
                EcologyGroups.FindOrAdd(Rule->DefinitionId).Add(Original);
            }
            OGWorldLandmark::Retain(LandmarkActions,Node,Request.ParentLocationId,Site);
            if (!Save(Store,StableId(TEXT("constructed_site"),Node.LocationId.ToString()),TEXT("constructed_site"),Context.WorldTick,Site,Error) ||
                !OGSettlementCharter::Publish(Store,Request,ReceiptId,Node,Properties,SettlementOrdinals,Context.WorldTick,Error)) return false;
        }
        for (auto& Pair:EcologyGroups)
        {
            auto Group=MakeShared<FJsonObject>(); Group->SetStringField(TEXT("construction_id"),Request.RequestId.ToString());
            Group->SetStringField(TEXT("receipt_id"),ReceiptId.ToString()); Group->SetStringField(TEXT("definition_id"),Pair.Key.ToString());
            Pair.Value.Sort(); TArray<TSharedPtr<FJsonValue>> Rows;
            for (const auto& Original:Pair.Value) Rows.Add(MakeShared<FJsonValueString>(Original));
            Group->SetArrayField(TEXT("source_ids"),Rows);
            if (!Save(Store,StableId(TEXT("constructed_ecology_group"),Request.RequestId.ToString()+TEXT(":")+Pair.Key.ToString()),
                TEXT("constructed_ecology_group"),Tick,Group,Error)) return false;
        }
        if (!Save(Store,Request.RequestId,TEXT("world_construction"),Tick,Payload,Error)) return false;
        State->SetStringField(TEXT("status"),TEXT("completed")); State->RemoveField(TEXT("technical_failure"));
        State->SetStringField(TEXT("receipt_id"),ReceiptId.ToString()); Published=true;
    }
    if (!Save(Store,Work.WorkId,TEXT("world_construction_work"),Tick,State,Error) || !Transaction.Commit())
    { Published=false; return false; }
    for (int32 I=Work.RetainedNodes;I<Work.Progress.Nodes.Num();++I)
        Work.RetainedTextBytes+=Work.Progress.Nodes[I].TerrainObservationJson.GetAllocatedSize();
    ++Work.Revision; Work.Checkpoint=NextCheckpoint; Work.RetainedNodes=Work.Progress.Nodes.Num();
    return true;
}
