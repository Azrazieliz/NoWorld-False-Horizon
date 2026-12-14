#include "World/OGSettlementCharter.h"
#include "World/OGCivilizationDevelopmentDefinition.h"
#include "World/OGCivilizationLogisticsService.h"
#include "World/OGSovereigntyService.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGRealityGraphService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGWorldSurface.h"
#include "World/OGTerritoryProjectDefinition.h"
#include "World/OGOperationalFacilityDefinition.h"
#include "OGSovereigntyJson.h"
#include "OGWorldCatchment.h"

FOGEntityId FOGSettlementEnrollment::Facility(const FOGEntityId& Slot) const
{
    if (!Charter.IsValid() || !Slot.IsValid()) return {};
    return OGSovereigntyJson::StableId(TEXT("civilization_site_facility"),Charter.ToString()+TEXT(":")+Slot.ToString());
}

namespace OGSettlementCharter
{
using namespace OGSovereigntyJson;
namespace
{
struct FTerms
{
    FOGContentId Program;
    FName Role,Relation,Permission;
    int64 Capacity=0,Coverage=0;
    FString Requirements;
    TSharedPtr<FJsonObject> Source;
};

struct FSelection
{
    FName Role;
    FString Construction;
    int64 Ordinal=0;
    bool bReceipt=false;
};

bool Fail(FString& Error,const TCHAR* Message)
{ if (Error.IsEmpty()) Error=Message; return false; }

bool Name(const FString& Value,FName& Out)
{
    if (Value.IsEmpty() || Value.Len()>=NAME_SIZE || Value.TrimStartAndEnd()!=Value) return false;
    Out=FName(*Value);
    return !Out.IsNone();
}

bool TermsFor(const TSharedPtr<FJsonObject>& Properties,FTerms& Out,FString& Error)
{
    const TSharedPtr<FJsonObject>* Object=nullptr;
    FString Role,Relation,Permission;
    if (!Properties || !Properties->TryGetObjectField(TEXT("settlement_site_v1"),Object) || !Object || !*Object)
        return Fail(Error,TEXT("A settlement needs the actual site's original charter."));
    Out.Source=*Object;
    if (!Out.Source->TryGetStringField(TEXT("program_id"),Out.Program.Value) || !Out.Program.IsValid() ||
        !Out.Source->TryGetStringField(TEXT("role"),Role) || !Name(Role,Out.Role) ||
        !Out.Source->TryGetStringField(TEXT("relation"),Relation) || !Name(Relation,Out.Relation) ||
        !Out.Source->TryGetStringField(TEXT("delegated_permission"),Permission) || !Name(Permission,Out.Permission) ||
        !Out.Source->HasTypedField<EJson::String>(TEXT("housing_capacity")) ||
        !Integer(Out.Source,TEXT("housing_capacity"),Out.Capacity) || Out.Capacity<0 ||
        !Integer(Out.Source,TEXT("coverage_bps"),Out.Coverage) || Out.Coverage<=0 || Out.Coverage>10000 ||
        !Out.Source->TryGetStringField(TEXT("requirements_json"),Out.Requirements) ||
        !UOGDefinitionLibrary::ValidateUnambiguousJson(Out.Requirements,Error) ||
        !FOGStrategicRuleExecution::ValidatePredicate(Out.Requirements,Error))
        return Fail(Error,TEXT("Settlement geography requires a named program role, exact housing, coverage and an explicit admission rule."));
    return true;
}

FString RoleKey(const FOGContentId& Program,FName Role)
{ return LexToString(Program.ToString().Len())+TEXT(":")+Program.ToString()+TEXT(":")+Role.ToString().ToLower(); }

FOGEntityId SlotId(const FOGEntityId& Request,const FOGContentId& Program,FName Role,int64 Ordinal)
{
    return StableId(TEXT("constructed_settlement_site"),Request.ToString()+TEXT(":")+RoleKey(Program,Role)+TEXT(":")+LexToString(Ordinal));
}

FOGEntityId CharterId(const FOGEntityId& Site)
{ return StableId(TEXT("civilization_site_charter"),Site.ToString()); }

FOGEntityId Resolve(const FString& Text,const FOGStrategicRuleContext& Context)
{ return FOGStrategicRuleExecution::ResolveEntity(Text.StartsWith(TEXT("$"))?Text.Mid(1):Text,Context); }

bool Selections(const TSharedPtr<FJsonObject>& Payload,TArray<FSelection>& Out,FString& Controller,FString& Error)
{
    const TSharedPtr<FJsonObject>* Object=nullptr;
    if (!Payload->TryGetObjectField(TEXT("constructed_settlement_roles_v1"),Object) || !Object || !*Object ||
        (*Object)->Values.IsEmpty() || !Payload->TryGetStringField(TEXT("controller_id"),Controller) || Controller.IsEmpty())
        return Fail(Error,TEXT("Constructed settlement roles require named completed sites and the actual controller."));
    const TSharedPtr<FJsonObject>* Fixed=nullptr; TSet<FName> Roles;
    if (Payload->TryGetObjectField(TEXT("settlement_roles"),Fixed) && Fixed && *Fixed)
        for (const auto& Pair:(*Fixed)->Values)
        {
            FName Role; if (!Name(Pair.Key,Role)) return Fail(Error,TEXT("Invalid fixed settlement role."));
            Roles.Add(Role);
        }
    for (const auto& Pair:(*Object)->Values)
    {
        FSelection Entry; const TSharedPtr<FJsonObject>* Row=nullptr;
        if (!Name(Pair.Key,Entry.Role) || Roles.Contains(Entry.Role) || !Pair.Value ||
            !Pair.Value->TryGetObject(Row) || !Row || !*Row ||
            (*Row)->HasField(TEXT("construction_id"))==(*Row)->HasField(TEXT("construction_receipt_id")) ||
            !(*Row)->HasTypedField<EJson::String>(TEXT("ordinal")) || !Integer(*Row,TEXT("ordinal"),Entry.Ordinal) ||
            Entry.Ordinal<0 || Entry.Ordinal>=MAX_int32)
            return Fail(Error,TEXT("A constructed settlement needs a distinct role, one completed construction and its exact source ordinal."));
        Entry.bReceipt=(*Row)->HasField(TEXT("construction_receipt_id"));
        if (!(*Row)->TryGetStringField(Entry.bReceipt?TEXT("construction_receipt_id"):TEXT("construction_id"),Entry.Construction) ||
            Entry.Construction.TrimStartAndEnd().IsEmpty()) return Fail(Error,TEXT("An empty construction operand cannot admit a settlement."));
        Roles.Add(Entry.Role); Out.Add(MoveTemp(Entry));
    }
    Out.Sort([](const auto& A,const auto& B){return A.Role.ToString().ToLower()<B.Role.ToString().ToLower();});
    return true;
}

bool Secured(IOGWorldStore& Store,const FOGEntityId& Location,const FOGEntityId& Controller,
    const FOGEntityId& Territory,int64 Tick,FString& Error)
{
    bool SecuredHere=false;
    if (!FOGTerritoryControlService(Store).HasSecuredControlAtLocation(Location,Controller,Territory,Tick,SecuredHere,Error) ||
        !SecuredHere) return Fail(Error,TEXT("The settlement lacks secured control at its actual geographic boundary."));
    return true;
}

bool Geography(IOGWorldStore& Store,const FOGEntityId& Site,const FOGEntityId& Anchor,
    const FOGEntityId& Receipt,const FOGEntityId& Controller,const FOGEntityId& Territory,
    int64 Built,int64 At,FOGEntityId& Parent,FString& Error)
{
    FOGEntityId Current=Site,Reality,Domain;
    if (!Secured(Store,Anchor,Controller,Territory,At,Error) ||
        !FOGRealityGraphService(Store).ResolveLocationRealityTime(Anchor,At,Reality,Domain,Error)) return false;
    TSet<FOGEntityId> Seen;
    while (Current.IsValid() && !Seen.Contains(Current))
    {
        Seen.Add(Current);
        FOGLocationRecord Place; bool Found=false;
        FOGWorldSiteGround Ground; FOGEntityId Here,Local;
        if (!Store.TryReadLocation(Current,Found,Place,Error) || !Found || !Place.bPhysicallyAccessible ||
            Place.CreatedWorldTick>At || Place.LatestGeometryWorldTick>At ||
            !FOGWorldSurfaceService::ReadSupportAt(Store,Current,At,Ground,Error) || !Ground.CanRealize() ||
            !FOGRealityGraphService(Store).ResolveLocationRealityTime(Current,At,Here,Local,Error) ||
            Here!=Reality || Local!=Domain)
            return Fail(Error,TEXT("A settlement cannot bypass an inaccessible or temporally disconnected construction ancestor."));
        if (Current==Anchor) return true;
        TSharedPtr<FJsonObject> Retained; FOGEntityId Origin,Bound;
        if (Place.CreatedWorldTick!=Built ||
            !Load(Store,StableId(TEXT("constructed_site"),Current.ToString()),TEXT("constructed_site"),Found,Retained,Error) ||
            !Found || !Id(Retained,TEXT("receipt_id"),Origin) || Origin!=Receipt ||
            !Id(Retained,TEXT("location_id"),Bound) || Bound!=Current)
            return Fail(Error,TEXT("The settlement's ancestry is not part of the selected completed construction."));
        bool Recorded=false;
        if (!Store.HasRecordedLocationCoverage(Current,Recorded,Error)) return false;
        if (Current==Site)
        {
            Parent=Place.ParentLocationId;
            if (Recorded || Place.TerritoryId.IsValid())
                return Fail(Error,TEXT("First settlement enrollment cannot override earlier coverage, including a previous loss."));
        }
        else if ((Recorded || Place.TerritoryId.IsValid()) && !Secured(Store,Current,Controller,Territory,At,Error)) return false;
        Current=Place.ParentLocationId;
    }
    return Fail(Error,TEXT("The physical settlement does not descend from its retained construction boundary."));
}

bool Admit(IOGWorldStore& Store,const FOGStrategicRuleContext& Context,const FOGEntityId& Cause,
    const FOGEntityId& Civilization,const FOGEntityId& Territory,const FOGEntityId& Controller,
    const FOGContentId& Program,const FSelection& Selection,FOGEntityId& Site,FString& Error)
{
    const auto At=Context.WorldTick;
    const auto Ref=Resolve(Selection.Construction,Context);
    auto Receipt=Selection.bReceipt?Ref:StableId(TEXT("world_construction_receipt"),Ref.ToString());
    bool Found=false; FName Type; FOGEntityId Request; int64 Built=-1;
    if (!Ref.IsValid() || !Store.TryReadWorldEventIdentity(Receipt,Found,Type,Request,Built,Error) || !Found)
        return Fail(Error,TEXT("The selected construction has no completed publication."));
    const bool FromSite=Selection.bReceipt && Type==TEXT("world.settlement_site_built");
    if (FromSite)
    {
        FOGWorldEvent SiteEvent; TSharedPtr<FJsonObject> P;
        if (!Store.TryReadWorldEvent(Ref,Found,SiteEvent,Error) || !Found || !Read(SiteEvent.PayloadJson,P,Error) ||
            !Id(P,TEXT("construction_receipt_id"),Receipt) || !SiteEvent.RelatedEntities.Contains(Receipt) ||
            !Store.TryReadWorldEventIdentity(Receipt,Found,Type,Request,Built,Error) || !Found)
            return Fail(Error,TEXT("The completed settlement site lacks its parent publication."));
    }
    if (Type!=TEXT("world.construction_completed") || Built<0 || Built>At ||
        (!Selection.bReceipt && Request!=Ref) || Receipt!=StableId(TEXT("world_construction_receipt"),Request.ToString()))
        return Fail(Error,TEXT("A pending construction or unrelated receipt is not a settlement site."));
    const auto Slot=SlotId(Request,Program,Selection.Role,Selection.Ordinal);
    FOGWorldEvent Event; TSharedPtr<FJsonObject> Evidence,Record;
    FOGEntityId Parent,Anchor,Origin,Registered,Construction,Bound;
    const TSharedPtr<FJsonObject> *Properties=nullptr,*Declared=nullptr;
    FString Archetype,Actual; int64 Ordinal=-1;
    if ((FromSite && Slot!=Ref) || !Store.TryReadWorldEvent(Slot,Found,Event,Error) || !Found || Event.EventType!=TEXT("world.settlement_site_built") ||
        Event.WorldTick!=Built || !Event.RelatedEntities.Contains(Request) || !Event.RelatedEntities.Contains(Receipt) ||
        !Read(Event.PayloadJson,Evidence,Error) || !Id(Evidence,TEXT("location_id"),Site) || Site!=Event.PrimaryEntity ||
        !Id(Evidence,TEXT("construction_receipt_id"),Origin) || Origin!=Receipt ||
        !Id(Evidence,TEXT("construction_id"),Construction) || Construction!=Request ||
        !Id(Evidence,TEXT("anchor_location_id"),Anchor) || Anchor==Site || !Event.RelatedEntities.Contains(Anchor) ||
        !Id(Evidence,TEXT("parent_location_id"),Registered) || !Evidence->TryGetStringField(TEXT("archetype"),Archetype) ||
        !Evidence->HasField(TEXT("ordinal")) || !Integer(Evidence,TEXT("ordinal"),Ordinal) || Ordinal!=Selection.Ordinal ||
        !Evidence->TryGetObjectField(TEXT("charter"),Declared) || !Declared || !*Declared ||
        !Load(Store,StableId(TEXT("constructed_site"),Site.ToString()),TEXT("constructed_site"),Found,Record,Error) ||
        !Found || !Id(Record,TEXT("construction_id"),Bound) || Bound!=Request ||
        !Record->TryGetStringField(TEXT("archetype"),Actual) || Actual!=Archetype ||
        !Record->TryGetObjectField(TEXT("properties"),Properties) || !Properties || !*Properties)
        return Fail(Error,TEXT("The selected site does not match the receipt of its original geographic constituent."));
    FTerms Terms;
    if (!TermsFor(*Properties,Terms,Error) || Write(Terms.Source)!=Write(*Declared) ||
        Terms.Program!=Program || Terms.Role!=Selection.Role)
        return Fail(Error,TEXT("The constructed site was not authored for this development program and role."));
    bool Delegated=Controller==Context.ActorId;
    if ((!Delegated && !FOGSovereigntyService(Store).HasDelegatedPermission(Controller,Context.ActorId,Territory,
        Terms.Permission,At,Delegated,Error)) || !Delegated)
        return Fail(Error,TEXT("The acting manager lacks the settlement's current delegated permission."));
    if (!Geography(Store,Site,Anchor,Receipt,Controller,Territory,Built,At,Parent,Error) || Parent!=Registered)
        return Fail(Error,TEXT("Settlement enrollment lost its current parent geography."));
    FOGSiteEnvironment Climate;
    if (!OGWorldCatchment::ReadSite(Store,Site,At,Climate,Error) || !Climate.Suitable)
        return Fail(Error,TEXT("The settlement site no longer meets its original terrain requirements."));

    auto C=Context; C.LocationId=Site; C.TerritoryId=Territory; C.SubjectId=Civilization; C.TargetId=Site;
    C.Bindings.Add(TEXT("civilization"),Civilization); C.Bindings.Add(TEXT("settlement"),Site);
    C.Bindings.Add(TEXT("sovereign"),Controller); C.Bindings.Add(TEXT("construction"),Request);
    C.Bindings.Add(TEXT("construction_receipt"),Receipt); C.Bindings.Add(TEXT("settlement_parent"),Parent);
    C.Facts=MakeShared<FJsonObject>(); C.Evidence=MakeShared<FJsonObject>();
    if (Context.Facts) C.Facts->Values=Context.Facts->Values;
    C.Facts->SetObjectField(TEXT("settlement_site"),Evidence);
    if (Climate.Facts) C.Facts->SetObjectField(TEXT("settlement_terrain"),Climate.Facts);
    bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Terms.Requirements,C,Eligible,Error) || !Eligible)
        return Fail(Error,TEXT("The constructed settlement's admission requirements are not currently satisfied."));

    auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("location_id"),Site.ToString());
    Row->SetStringField(TEXT("relation"),Terms.Relation.ToString()); PutInteger(Row,TEXT("coverage_bps"),Terms.Coverage);
    auto Outcome=MakeShared<FJsonObject>(); Outcome->SetStringField(TEXT("territory_id"),Territory.ToString());
    Outcome->SetArrayField(TEXT("memberships"),{MakeShared<FJsonValueObject>(Row)});
    auto Payload=MakeShared<FJsonObject>();
    Payload->SetArrayField(TEXT("geography_outcomes"),{MakeShared<FJsonValueObject>(Outcome)});
    Payload->SetStringField(TEXT("source_event_id"),Cause.ToString());
    Payload->SetStringField(TEXT("location_id"),Site.ToString());
    Payload->SetStringField(TEXT("controller_id"),Controller.ToString());
    Payload->SetStringField(TEXT("manager_id"),Context.ActorId.ToString());
    Payload->SetStringField(TEXT("civilization_id"),Civilization.ToString());
    Payload->SetStringField(TEXT("territory_id"),Territory.ToString());
    Payload->SetStringField(TEXT("program_id"),Program.ToString());
    Payload->SetStringField(TEXT("role"),Terms.Role.ToString());
    Payload->SetStringField(TEXT("settlement_site_receipt_id"),Slot.ToString());
    Payload->SetObjectField(TEXT("eligibility_evidence"),C.Evidence);
    FOGWorldEvent Authority; Authority.EventId=CharterId(Site); Authority.PrimaryEntity=Site;
    Authority.EventType=TEXT("civilization.settlement_admitted"); Authority.WorldTick=At;
    Authority.RelatedEntities={Civilization,Territory,Controller,Slot,Cause,Anchor};
    Authority.RelatedEntities.AddUnique(Context.ActorId); Authority.bChronicleEligible=false;
    Authority.PayloadJson=Write(Payload);
    return Store.AppendWorldEvent(Authority,Error) &&
        FOGRealityGraphService(Store).ApplyGeographyOutcome(Authority.EventId,0,At,Error) &&
        Secured(Store,Site,Controller,Territory,At,Error);
}
}

bool Validate(const FOGWorldConstructionArchetype& Archetype,const TSharedPtr<FJsonObject>& Properties,
    const FOGDefinitionResolver* Resolver,FString& Error)
{
    if (!Properties->HasField(TEXT("settlement_site_v1"))) return true;
    FTerms Terms;
    if (!TermsFor(Properties,Terms,Error) || !Archetype.bPhysicallyAccessible || Archetype.EcologyDefinitionId.IsValid() ||
        (Archetype.Mesh.IsNull() && Archetype.Surface.Topology==EOGWorldSurfaceTopology::None) ||
        !Archetype.OperationalDefinitions.ContainsByPredicate([&](const auto& Ref)
            {return Ref.System==UOGCivilizationDevelopmentDefinition::DefinitionSystem() && Ref.Id==Terms.Program;}))
        return Fail(Error,TEXT("A settlement site requires a real accessible constituent and its declared development program."));
    if (!Resolver) return true;
    const auto* Program=Cast<UOGCivilizationDevelopmentDefinition>((*Resolver)(
        UOGCivilizationDevelopmentDefinition::DefinitionSystem(),Terms.Program));
    const auto* Settlement=Program?Program->Settlements.FindByPredicate([&](const auto& S){return S.LocationRole==Terms.Role;}):nullptr;
    if (!Settlement || Settlement->InitialPopulation>Terms.Capacity)
        return Fail(Error,TEXT("The named settlement role or its opening housing is incompatible with the installed development program."));
    int64 FullHousing=Terms.Capacity;
    for (const auto& Decision:Program->Decisions)
    {
        if (Decision.SettlementRole!=Terms.Role || !Decision.ProjectDefinitionId.IsValid()) continue;
        const auto* Local=Cast<UOGSettlementProjectDefinition>((*Resolver)(
            UOGTerritoryProjectDefinition::DefinitionSystem(),Decision.ProjectDefinitionId));
        if (!Local) continue;
        for (const auto& Phase:Local->Phases)
        {
            const auto& Change=Phase.Plan.FacilityChange;
            if (Change.Operation!=EOGProjectFacilityChange::Commission) continue;
            const auto* Building=Cast<UOGSettlementFacilityDefinition>((*Resolver)(
                UOGOperationalFacilityDefinition::DefinitionSystem(),Change.FacilityTypeId));
            if (!Building) continue;
            if (Building->HousingPlaces<0 || Building->HousingPlaces>MAX_int64-FullHousing)
                return Fail(Error,TEXT("Combined residential capacity exceeds the settlement's exact representation."));
            FullHousing+=Building->HousingPlaces;
        }
    }
    if (FullHousing>0)
        for (const FName Need:{FName(TEXT("food")),FName(TEXT("housing")),FName(TEXT("safety"))})
            if (!Settlement->Needs.ContainsByPredicate([&](const auto& Entry){return Entry.NeedId==Need;}))
                return Fail(Error,TEXT("An initially empty settlement cannot admit future residents without its authored food, housing and safety means."));
    return true;
}

bool Publish(IOGWorldStore& Store,const FOGWorldConstructionRequest& Request,const FOGEntityId& Receipt,
    const FOGConstructedWorldNode& Node,const TSharedPtr<FJsonObject>& Properties,
    TMap<FString,int32>& Ordinals,int64 At,FString& Error)
{
    if (!Properties->HasField(TEXT("settlement_site_v1"))) return true;
    FTerms Terms;
    if (!TermsFor(Properties,Terms,Error)) return false;
    auto& Ordinal=Ordinals.FindOrAdd(RoleKey(Terms.Program,Terms.Role));
    FOGWorldEvent Built; Built.EventId=SlotId(Request.RequestId,Terms.Program,Terms.Role,Ordinal);
    Built.EventType=TEXT("world.settlement_site_built"); Built.PrimaryEntity=Node.LocationId;
    Built.WorldTick=At; Built.bChronicleEligible=false;
    Built.RelatedEntities={Request.RequestId,Receipt,Request.ParentLocationId};
    Built.RelatedEntities.AddUnique(Node.ParentLocationId);
    auto P=MakeShared<FJsonObject>(); P->SetObjectField(TEXT("charter"),Terms.Source);
    P->SetStringField(TEXT("location_id"),Node.LocationId.ToString());
    P->SetStringField(TEXT("parent_location_id"),Node.ParentLocationId.ToString());
    P->SetStringField(TEXT("anchor_location_id"),Request.ParentLocationId.ToString());
    P->SetStringField(TEXT("construction_id"),Request.RequestId.ToString());
    P->SetStringField(TEXT("construction_receipt_id"),Receipt.ToString());
    P->SetStringField(TEXT("source_event_id"),Receipt.ToString());
    P->SetStringField(TEXT("archetype"),Node.Archetype.ToString()); PutInteger(P,TEXT("ordinal"),Ordinal++);
    Built.PayloadJson=Write(P);
    return Store.AppendWorldEvent(Built,Error);
}

bool ValidateSelectors(const TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    if (!Payload->HasField(TEXT("constructed_settlement_roles_v1"))) return true;
    TArray<FSelection> Sites; FString Controller;
    return Selections(Payload,Sites,Controller,Error);
}

bool ValidateGeography(IOGWorldStore& Store,const FOGWorldEvent& Authority,const TSharedPtr<FJsonObject>& Payload,
    const TSharedPtr<FJsonObject>& Outcome,const FOGEntityId& Territory,int64 Tick,FString& Error)
{
    const auto Site=Authority.PrimaryEntity;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr; const TSharedPtr<FJsonObject>* Row=nullptr;
    const TSharedPtr<FJsonObject>* Charter=nullptr;
    FOGEntityId Bound,Slot,Owner; bool Recorded=false,Found=false; FOGWorldEvent Built; TSharedPtr<FJsonObject> Profile;
    FString Granted,Declared; int64 Amount=0,Planned=0;
    // This producer cannot be used as a generic geographic edit, even by
    // replaying an otherwise genuine settlement receipt at a later tick.
    if (Authority.EventId!=CharterId(Site) || Authority.WorldTick!=Tick || !Authority.RelatedEntities.Contains(Territory) ||
        !Id(Payload,TEXT("location_id"),Bound) || Bound!=Site ||
        !Id(Payload,TEXT("territory_id"),Bound) || Bound!=Territory ||
        !Id(Payload,TEXT("controller_id"),Owner) || !Authority.RelatedEntities.Contains(Owner) ||
        !Id(Payload,TEXT("settlement_site_receipt_id"),Slot) || !Authority.RelatedEntities.Contains(Slot) ||
        Outcome->HasField(TEXT("geometry")) || Outcome->HasField(TEXT("root_location_id")) ||
        !Outcome->TryGetArrayField(TEXT("memberships"),Rows) || !Rows || Rows->Num()!=1 || !(*Rows)[0] ||
        !(*Rows)[0]->TryGetObject(Row) || !Row || !*Row || !Id(*Row,TEXT("location_id"),Bound) || Bound!=Site ||
        !(*Row)->TryGetStringField(TEXT("relation"),Granted) || !Integer(*Row,TEXT("coverage_bps"),Amount) ||
        !Store.TryReadWorldEvent(Slot,Found,Built,Error) || !Found || Built.EventType!=TEXT("world.settlement_site_built") ||
        Built.PrimaryEntity!=Site || Built.WorldTick>Tick || !Read(Built.PayloadJson,Profile,Error) ||
        !Profile->TryGetObjectField(TEXT("charter"),Charter) || !Charter || !*Charter ||
        !(*Charter)->TryGetStringField(TEXT("relation"),Declared) || FName(*Declared)!=FName(*Granted) ||
        !Integer(*Charter,TEXT("coverage_bps"),Planned) || Planned<=0 || Planned!=Amount ||
        !Store.HasRecordedLocationCoverage(Site,Recorded,Error) || Recorded)
        return Fail(Error,TEXT("A settlement charter may admit only the declared spatial relation at its unused site."));
    return true;
}

bool Enroll(IOGWorldStore& Store,const FOGStrategicRuleContext& Context,const FOGEntityId& Cause,
    const TSharedPtr<FJsonObject>& Payload,const FOGEntityId& Civilization,const FOGEntityId& Territory,
    const FOGContentId& Program,TMap<FName,FOGEntityId>& Roles,FString& Error)
{
    TArray<FSelection> Sites; FString Operand;
    if (!Store.IsWriteTransactionActive() || !Context.ActorId.IsValid() || !Cause.IsValid() ||
        (Context.TerritoryId.IsValid() && Context.TerritoryId!=Territory) ||
        !Selections(Payload,Sites,Operand,Error))
        return Fail(Error,TEXT("Constructed settlements require their actual canonical effect and manager."));
    const auto Controller=Resolve(Operand,Context);
    FTransaction Savepoint(Store,Error); if (!Savepoint) return false;
    FOGTerritoryRecord Existing; bool Found=false; FName Type; FOGEntityId Primary; int64 Origin=-1;
    if (!Controller.IsValid() || !Store.TryReadTerritory(Territory,Found,Existing,Error) || !Found ||
        !Store.TryReadWorldEventIdentity(Cause,Found,Type,Primary,Origin,Error) || !Found || Origin>Context.WorldTick)
        return Fail(Error,TEXT("Settlement authority requires an existing Territory and a real causal receipt."));
    auto Proposed=Roles;
    for (const auto& Selection:Sites)
    {
        FOGEntityId Location;
        if (Proposed.Contains(Selection.Role) ||
            !Admit(Store,Context,Cause,Civilization,Territory,Controller,Program,Selection,Location,Error))
            return Fail(Error,TEXT("The settlement role is already allocated."));
        Proposed.Add(Selection.Role,Location);
    }
    if (!FOGCivilizationLogisticsService(Store).BeginCivilizationDevelopment(Civilization,Territory,Program,
        Context.WorldTick,Error,Proposed) || !Savepoint.Commit()) return false;
    Roles=MoveTemp(Proposed); return true;
}

bool ReadEnrollment(IOGWorldStore& Store,const FOGEntityId& Site,int64 At,
    bool& Found,FOGSettlementEnrollment& Out,FString& Error)
{
    Found=false; Out={}; FOGWorldEvent Charter,Built; TSharedPtr<FJsonObject> Proof,Source;
    bool Retained=false; FOGEntityId Slot; FString Role;
    if (!Site.IsValid() || At<0 || !Store.TryReadWorldEvent(CharterId(Site),Retained,Charter,Error)) return false;
    if (!Retained || Charter.WorldTick>At) return true;
    const TSharedPtr<FJsonObject>* Declaration=nullptr;
    FTerms Terms;
    if (Charter.EventType!=TEXT("civilization.settlement_admitted") || Charter.PrimaryEntity!=Site ||
        !Read(Charter.PayloadJson,Proof,Error) || !Id(Proof,TEXT("location_id"),Out.Site) || Out.Site!=Site ||
        !Id(Proof,TEXT("civilization_id"),Out.Civilization) || !Charter.RelatedEntities.Contains(Out.Civilization) ||
        !Id(Proof,TEXT("territory_id"),Out.Territory) || !Charter.RelatedEntities.Contains(Out.Territory) ||
        !Id(Proof,TEXT("settlement_site_receipt_id"),Slot) || !Charter.RelatedEntities.Contains(Slot) ||
        !Proof->TryGetStringField(TEXT("role"),Role) || !Name(Role,Out.Role) ||
        !Proof->TryGetStringField(TEXT("program_id"),Out.Program.Value) || !Out.Program.IsValid() ||
        !Store.TryReadWorldEvent(Slot,Retained,Built,Error) || !Retained ||
        Built.EventType!=TEXT("world.settlement_site_built") || Built.PrimaryEntity!=Site || Built.WorldTick>Charter.WorldTick ||
        !Read(Built.PayloadJson,Source,Error) || !Source->TryGetObjectField(TEXT("charter"),Declaration) ||
        !Declaration || !*Declaration)
        return Fail(Error,TEXT("The settlement role is not grounded in its admitted construction."));
    auto Properties=MakeShared<FJsonObject>();
    Properties->SetObjectField(TEXT("settlement_site_v1"),*Declaration);
    if (!TermsFor(Properties,Terms,Error) || Terms.Role!=Out.Role || Terms.Program!=Out.Program)
        return Fail(Error,TEXT("The settlement charter no longer matches the original site role."));
    Out.Charter=Charter.EventId; Found=true;
    return true;
}

bool Inspect(IOGWorldStore& Store,const FOGEntityId& Site,const FOGEntityId& Civilization,
    const FOGEntityId& Territory,const FOGContentId& Program,FName Role,int64 At,
    const TSharedPtr<FJsonObject>& Settlement,int64 Initial,FString& Error)
{
    TSharedPtr<FJsonObject> Record; bool Found=false;
    if (!Load(Store,StableId(TEXT("constructed_site"),Site.ToString()),TEXT("constructed_site"),Found,Record,Error)) return false;
    if (!Found) return true;
    const TSharedPtr<FJsonObject>* Properties=nullptr;
    if (!Record->TryGetObjectField(TEXT("properties"),Properties) || !Properties || !*Properties)
        return Fail(Error,TEXT("A constructed settlement lacks its original geographic declaration."));
    if (!(*Properties)->HasField(TEXT("settlement_site_v1"))) return true;
    FTerms Terms; FOGWorldEvent Charter; TSharedPtr<FJsonObject> Proof;
    FOGEntityId Society,Jurisdiction,Location,Slot; FString AuthoredRole,Development;
    if (!TermsFor(*Properties,Terms,Error) || Terms.Role!=Role || Terms.Program!=Program || Initial>Terms.Capacity ||
        !Store.TryReadWorldEvent(CharterId(Site),Found,Charter,Error) || !Found || Charter.WorldTick>At ||
        Charter.EventType!=TEXT("civilization.settlement_admitted") || Charter.PrimaryEntity!=Site ||
        !Read(Charter.PayloadJson,Proof,Error) || !Id(Proof,TEXT("civilization_id"),Society) || Society!=Civilization ||
        !Id(Proof,TEXT("territory_id"),Jurisdiction) || Jurisdiction!=Territory ||
        !Id(Proof,TEXT("location_id"),Location) || Location!=Site ||
        !Proof->TryGetStringField(TEXT("role"),AuthoredRole) || FName(*AuthoredRole)!=Role ||
        !Proof->TryGetStringField(TEXT("program_id"),Development) || Development!=Program.ToString() ||
        !Id(Proof,TEXT("settlement_site_receipt_id"),Slot) || !Charter.RelatedEntities.Contains(Slot))
        return Fail(Error,TEXT("A generated site cannot be populated by passing its Location ID instead of its actual charter."));
    Settlement->SetStringField(TEXT("charter_receipt_id"),Charter.EventId.ToString());
    Settlement->SetStringField(TEXT("settlement_site_receipt_id"),Slot.ToString());
    PutInteger(Settlement,TEXT("housing_capacity_exact"),Terms.Capacity);
    return Housing(Settlement,Error);
}

bool Housing(const TSharedPtr<FJsonObject>& Settlement,FString& Error)
{
    if (!Settlement || !Settlement->HasField(TEXT("charter_receipt_id"))) return true;
    int64 Capacity=0,Population=0; bool Supported=false,Suitable=true;
    const TSharedPtr<FJsonObject>* Terrain=nullptr;
    if (!Settlement->TryGetBoolField(TEXT("site_supported"),Supported) ||
        !Settlement->HasField(TEXT("housing_capacity_exact")) || !Integer(Settlement,TEXT("housing_capacity_exact"),Capacity) || Capacity<0 ||
        !Settlement->HasField(TEXT("population_exact")) || !Integer(Settlement,TEXT("population_exact"),Population) || Population<0 ||
        (Settlement->HasField(TEXT("terrain")) && (!Settlement->TryGetObjectField(TEXT("terrain"),Terrain) ||
            !Terrain || !*Terrain || !(*Terrain)->TryGetBoolField(TEXT("suitable"),Suitable))))
        return Fail(Error,TEXT("A settlement has lost its exact accommodation or current terrain conditions."));
    // Keep the residents and their unmet need visible. An inaccessible
    // settlement may send aid requests, evacuate or be rebuilt, not silently
    // refill housing or lose its residents merely for lacking support.
    int64 Extra=0;
    if (!Integer(Settlement,TEXT("infrastructure_housing_exact"),Extra) || Extra<0 || Extra>MAX_int64-Capacity)
        return Fail(Error,TEXT("The settlement's commissioned accommodation cannot be represented."));
    const int64 Places=(Supported && Suitable)?Capacity+Extra:0;
    PutInteger(Settlement,TEXT("usable_housing_exact"),Places);
    PutInteger(Settlement,TEXT("housing_available_exact"),FMath::Max<int64>(0,Places-Population));
    PutInteger(Settlement,TEXT("housing_shortfall_exact"),FMath::Max<int64>(0,Population-Places));
    Settlement->SetBoolField(TEXT("residents_housed"),Population<=Places);
    return true;
}

bool HasRoom(const TSharedPtr<FJsonObject>& Settlement,int64 Addition)
{
    if (Addition<=0 || !Settlement || !Settlement->HasField(TEXT("charter_receipt_id"))) return true;
    int64 Available=0;
    return Integer(Settlement,TEXT("housing_available_exact"),Available) && Available>=Addition;
}
}
