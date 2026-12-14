#include "World/OGSettlementIndustry.h"
#include "World/OGCivilizationDevelopmentDefinition.h"
#include "World/OGCivilizationLogisticsService.h"
#include "World/OGOperationalFacilityDefinition.h"
#include "World/OGProjectService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGTerritoryProjectDefinition.h"
#include "World/OGWorldSurface.h"
#include "OGSovereigntyJson.h"
#include "OGWorldCatchment.h"

namespace OGSettlementIndustry
{
using namespace OGSovereigntyJson;
namespace
{
bool Broken(FString& Error,const TCHAR* Message)
{ if (Error.IsEmpty()) Error=Message; return false; }

bool Exact(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,int64& Out)
{ return Object && Object->HasTypedField<EJson::String>(Key) && Integer(Object,Key,Out) && Out>=0; }

TSharedPtr<FJsonObject> ObjectAt(const TSharedPtr<FJsonObject>& Object,const FString& Key)
{
    const TSharedPtr<FJsonObject>* Row=nullptr;
    return Object && Object->TryGetObjectField(Key,Row) && Row?*Row:nullptr;
}

bool Proof(IOGWorldStore& Store,const FOGSettlementEnrollment& Enrollment,
    const TSharedPtr<FJsonObject>& Settlement,int64 Tick,FOGWorldEvent& Event,
    TSharedPtr<FJsonObject>& Staffing,FString& Error)
{
    Staffing=ObjectAt(Settlement,TEXT("workforce"));
    if (!Settlement->HasField(TEXT("workforce_receipt_id")) && !Settlement->HasField(TEXT("workforce"))) return true;
    FOGEntityId Receipt,Bound; TSharedPtr<FJsonObject> Payload,Observed; bool Found=false;
    if (!Staffing || !Id(Settlement,TEXT("workforce_receipt_id"),Receipt) ||
        !Store.TryReadWorldEvent(Receipt,Found,Event,Error) || !Found || Event.WorldTick>Tick ||
        Event.EventType!=TEXT("civilization.workforce_changed") || Event.PrimaryEntity!=Enrollment.Site ||
        !Event.RelatedEntities.Contains(Enrollment.Civilization) || !Event.RelatedEntities.Contains(Enrollment.Territory) ||
        !Event.RelatedEntities.Contains(Enrollment.Charter) || !Read(Event.PayloadJson,Payload,Error) ||
        !Id(Payload,TEXT("settlement_charter_id"),Bound) || Bound!=Enrollment.Charter ||
        !Id(Payload,TEXT("location_id"),Bound) || Bound!=Enrollment.Site ||
        !Id(Payload,TEXT("civilization_id"),Bound) || Bound!=Enrollment.Civilization ||
        !Id(Payload,TEXT("territory_id"),Bound) || Bound!=Enrollment.Territory ||
        !(Observed=ObjectAt(Payload,TEXT("staffing"))) || Write(Observed)!=Write(Staffing))
        return Broken(Error,TEXT("The settlement's workforce does not match its actual allocation receipt."));
    return true;
}

// Only exact identity/eligibility inputs which break continuity are included.
// For example, a raised but continuously supported site does not rehire crews.
bool Conditions(IOGWorldStore& Store,const FOGEntityId& Site,int64 Tick,
    const TSharedPtr<FJsonObject>& Row,bool& Usable,FString& Error)
{
    FOGWorldSiteGround Ground; FOGSiteEnvironment Climate;
    if (!FOGWorldSurfaceService::ReadSupportAt(Store,Site,Tick,Ground,Error) ||
        !OGWorldCatchment::ReadSite(Store,Site,Tick,Climate,Error)) return false;
    Row->SetStringField(TEXT("support_epoch"),Ground.SupportEpoch.ToString());
    Row->SetStringField(TEXT("suitability_epoch"),Climate.Epoch.ToString());
    Usable=Ground.CanRealize() && Climate.Suitable;
    return true;
}

TSharedPtr<FJsonObject> Crew(const UOGSettlementFacilityDefinition& Definition,int64& Residents,int64& Workers)
{
    Residents=0; Workers=0; auto Trades=MakeShared<FJsonObject>();
    for (const auto& Job:Definition.RequiredProfessions)
    {
        Residents+=Job.Workers*Job.ResidentsPerWorker;
        Workers+=Job.Workers;
        Trades->SetStringField(Job.ProfessionId.ToString(),LexToString(Job.Workers));
    }
    return Trades;
}

bool Qualifications(IOGWorldStore& Store,const UOGSettlementFacilityDefinition& Definition,
    const FOGSettlementEnrollment& Enrollment,const FOGEntityId& Facility,const FOGEntityId& Controller,
    const FOGStrategicRuleContext& Context,const TSharedPtr<FJsonObject>& Settlement,
    const TSharedPtr<FJsonObject>& Building,const TSharedPtr<FJsonObject>& Terms,FString& Blocked,FString& Error)
{
    const auto Needs=ObjectAt(Settlement,TEXT("needs"));
    FOGStrategicRuleContext Rule;
    Rule.ActorId=Controller; Rule.SubjectId=Enrollment.Civilization; Rule.TargetId=Facility;
    Rule.LocationId=Enrollment.Site; Rule.TerritoryId=Enrollment.Territory; Rule.WorldTick=Context.WorldTick;
    Rule.Bindings.Add(TEXT("civilization"),Enrollment.Civilization);
    Rule.Bindings.Add(TEXT("manager"),Context.Bindings.FindRef(TEXT("manager")));
    Rule.Bindings.Add(TEXT("sovereign"),Controller);
    Rule.Bindings.Add(TEXT("settlement"),Enrollment.Site);
    Rule.Bindings.Add(TEXT("facility"),Facility);
    Rule.Facts=MakeShared<FJsonObject>();
    for (const auto* Field:{TEXT("dimensions"),TEXT("civilization")})
        if (const auto Value=ObjectAt(Context.Facts,Field)) Rule.Facts->SetObjectField(Field,Value);
    Rule.Facts->SetObjectField(TEXT("settlement"),Settlement);
    Rule.Facts->SetObjectField(TEXT("installation"),Building);
    Rule.Facts->SetObjectField(TEXT("crew"),Terms);
    for (const auto& Job:Definition.RequiredProfessions)
    {
        for (const auto Need:Job.RequiredMetNeeds)
        {
            bool Satisfied=false;
            if (!Needs || !Needs->TryGetBoolField(Need.ToString(),Satisfied))
                return Broken(Error,TEXT("A settlement occupation lacks an actual needs assessment."));
            if (!Satisfied) { Blocked=TEXT("unmet_need"); return true; }
        }
        bool Qualified=false;
        Rule.Facts->SetStringField(TEXT("profession_id"),Job.ProfessionId.ToString());
        if (!FOGStrategicRuleExecution::Evaluate(Store,Job.QualifiedWhen,Rule,Qualified,Error)) return false;
        if (!Qualified) { Blocked=TEXT("missing_qualification"); return true; }
    }
    return true;
}
}

bool Open(IOGWorldStore& Store,const UOGCivilizationDevelopmentDefinition& Definition,
    const FOGEntityId& Civilization,const FOGEntityId& Territory,int64 Tick,const TMap<FName,FOGEntityId>& Roles,
    const TMap<FOGEntityId,TSharedPtr<FJsonObject>>& Settlements,TMap<FOGEntityId,FWorksite>& Out,FString& Error)
{
    Out.Reset();
    auto* Registry=UOGDefinitionLibrary::Get();
    if (!Registry) return Broken(Error,TEXT("The installed settlement definitions are unavailable."));
    for (const auto& Decision:Definition.Decisions)
    {
        if (!Decision.ProjectDefinitionId.IsValid() || Decision.SettlementRole.IsNone()) continue;
        const auto* Project=Cast<UOGSettlementProjectDefinition>(Registry->Resolve(
            UOGTerritoryProjectDefinition::DefinitionSystem(),Decision.ProjectDefinitionId));
        if (!Project) continue;
        const auto Place=Roles.FindRef(Decision.SettlementRole);
        for (const auto& Phase:Project->Phases)
        {
            const auto& Change=Phase.Plan.FacilityChange;
            if (Change.Operation!=EOGProjectFacilityChange::Commission) continue;
            const auto* Facility=Cast<UOGSettlementFacilityDefinition>(Registry->Resolve(
                UOGOperationalFacilityDefinition::DefinitionSystem(),Change.FacilityTypeId));
            if (!Facility) continue;
            if (!Facility->ValidateDefinition(Error)) return false;
            auto& Site=Out.FindOrAdd(Place);
            if (!Site.Enrollment.Charter.IsValid())
            {
                bool Found=false; FOGEntityId Charter;
                const auto State=Settlements.FindRef(Place);
                if (!State || !Id(State,TEXT("charter_receipt_id"),Charter) ||
                    !OGSettlementCharter::ReadEnrollment(Store,Place,Tick,Found,Site.Enrollment,Error) || !Found ||
                    Site.Enrollment.Charter!=Charter || Site.Enrollment.Civilization!=Civilization ||
                    Site.Enrollment.Territory!=Territory || Site.Enrollment.Role!=Decision.SettlementRole ||
                    Site.Enrollment.Program!=Definition.DefinitionId ||
                    !Exact(State,TEXT("population_exact"),Site.ResidentsAtObservation))
                    return Broken(Error,TEXT("A settlement occupation needs the current residents of its charter."));
            }
            auto& Entry=Site.Installations.AddDefaulted_GetRef();
            Entry.Slot=Change.FacilityId; Entry.Facility=Site.Enrollment.Facility(Entry.Slot);
            Entry.Definition=Facility;
        }
    }
    for (auto& Site:Out)
        Site.Value.Installations.Sort([](const auto& A,const auto& B)
        {
            if (A.Definition->StaffingPriority!=B.Definition->StaffingPriority)
                return A.Definition->StaffingPriority>B.Definition->StaffingPriority;
            return A.Slot.ToString()<B.Slot.ToString();
        });
    return true;
}

bool FWorksite::Observe(IOGWorldStore& Store,int64 Tick,const TSharedPtr<FJsonObject>& Settlement,FString& Error)
{
    bool Member=false;
    if (!Settlement->TryGetBoolField(TEXT("site_in_territory"),Member))
        return Broken(Error,TEXT("Settlement infrastructure requires a current site observation."));
    if (!Dirty && PreviouslyInTerritory==Member) return true;
    PreviouslyInTerritory=Member;
    Dirty=false;
    int64 Additional=0;
    auto Installed=MakeShared<FJsonObject>();
    for (auto& Entry:Installations)
    {
        Entry.Active=false; Entry.Controller={}; Entry.Physical={};
        bool Found=false; TSharedPtr<FJsonObject> Entity;
        if (!Load(Store,Entry.Facility,TEXT("production_facility"),Found,Entity,Error)) return false;
        if (!Found) continue; // An available Project is not a building.
        FOGEntityId Site,Actual; FString Type;
        if (!Id(Entity,TEXT("facility_id"),Actual) || Actual!=Entry.Facility ||
            !Id(Entity,TEXT("location_id"),Site) || Site!=Enrollment.Site ||
            !Entity->TryGetStringField(TEXT("facility_type_id"),Type) || Type!=Entry.Definition->DefinitionId.ToString())
            return Broken(Error,TEXT("A settlement installation has changed site or type without authority."));
        bool Operating=false;
        if (Member && !FOGProjectService::ReadOperationalFacilityAt(
            Store,Entry.Facility,Site,Tick,Operating,Entry.Physical,Error)) return false;
        if (Operating)
        {
            const auto Physical=ObjectAt(Entity,TEXT("physical_state"));
            if (!Physical || !Id(Physical,TEXT("receipt_event_id"),Actual) || Actual!=Entry.Physical ||
                !Id(Physical,TEXT("controller_ruler_id"),Entry.Controller) ||
                !FOGTerritoryControlService(Store).HasSecuredControlAtLocation(
                    Site,Entry.Controller,Enrollment.Territory,Tick,Entry.Active,Error))
                return Broken(Error,TEXT("The settlement has lost a facility's operating authority."));
        }
        if (Entry.Active)
        {
            if (Entry.Definition->HousingPlaces>MAX_int64-Additional)
                return Broken(Error,TEXT("The combined housing cannot be represented."));
            Additional+=Entry.Definition->HousingPlaces;
        }
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("facility_id"),Entry.Facility.ToString());
        Row->SetStringField(TEXT("definition_id"),Type);
        Row->SetBoolField(TEXT("available"),Entry.Active);
        if (Entry.Physical.IsValid()) Row->SetStringField(TEXT("physical_receipt_id"),Entry.Physical.ToString());
        PutInteger(Row,TEXT("housing_exact"),Entry.Active?Entry.Definition->HousingPlaces:0);
        Installed->SetObjectField(Entry.Slot.ToString(),Row);
    }
    PutInteger(Settlement,TEXT("infrastructure_housing_exact"),Additional);
    Settlement->SetObjectField(TEXT("installations"),Installed);
    return OGSettlementCharter::Housing(Settlement,Error);
}

bool FWorksite::Allocate(IOGWorldStore& Store,const FOGStrategicRuleContext& Context,
    const TSharedPtr<FJsonObject>& Settlement,FString& Error)
{
    const int64 Tick=Context.WorldTick;
    FOGWorldEvent Previous; TSharedPtr<FJsonObject> Before;
    if (!Proof(Store,Enrollment,Settlement,Tick,Previous,Before,Error)) return false;
    const auto Earlier=ObjectAt(Before,TEXT("assignments"));
    const auto Physical=ObjectAt(Settlement,TEXT("installations"));
    int64 ResidentCount=0,Housing=0;
    if (!Exact(Settlement,TEXT("population_exact"),ResidentCount) || !Exact(Settlement,TEXT("usable_housing_exact"),Housing) ||
        (Before && !Earlier) || !Physical || ResidentsAtObservation<0)
        return Broken(Error,TEXT("Workforce allocation needs actual housing, residents and the previous assignments."));
    int64 Available=FMath::Min(ResidentsAtObservation,FMath::Min(ResidentCount,Housing));
    auto Staffing=MakeShared<FJsonObject>(),Assignments=MakeShared<FJsonObject>(),Trades=MakeShared<FJsonObject>();
    auto SiteConditions=MakeShared<FJsonObject>();
    bool Usable=false;
    if (!Conditions(Store,Enrollment.Site,Tick,SiteConditions,Usable,Error)) return false;
    int64 AssignedWorkers=0,Committed=0;
    FOGWorldEvent Event;
    Event.EventId=FOGEntityId::NewId(); Event.EventType=TEXT("civilization.workforce_changed");
    Event.PrimaryEntity=Enrollment.Site; Event.WorldTick=Tick; Event.bChronicleEligible=false;
    Event.RelatedEntities={Enrollment.Charter,Enrollment.Civilization,Enrollment.Territory};
    for (const auto& Entry:Installations)
    {
        const auto Building=ObjectAt(Physical,Entry.Slot.ToString());
        const auto& Definition=*Entry.Definition;
        if (!Building || Definition.RequiredProfessions.IsEmpty()) continue;
        const auto Key=Entry.Facility.ToString();
        int64 Residents=0,Workers=0;
        auto Terms=MakeShared<FJsonObject>();
        Terms->SetObjectField(TEXT("professions"),Crew(Definition,Residents,Workers));
        Terms->SetObjectField(TEXT("site"),SiteConditions);
        Terms->SetStringField(TEXT("controller_id"),Entry.Controller.ToString());
        Terms->SetStringField(TEXT("physical_receipt_id"),Entry.Physical.ToString());
        Terms->SetStringField(TEXT("facility_id"),Key);
        Terms->SetStringField(TEXT("slot_id"),Entry.Slot.ToString());
        Terms->SetStringField(TEXT("definition_id"),Definition.DefinitionId.ToString());
        PutInteger(Terms,TEXT("workers_exact"),Workers);
        PutInteger(Terms,TEXT("committed_residents_exact"),Residents);
        auto Row=MakeShared<FJsonObject>();
        Row->SetObjectField(TEXT("terms"),Terms);
        FString Blocked;
        if (!Usable || !Entry.Active) Blocked=TEXT("installation_unavailable");
        else if (Residents>Available) Blocked=TEXT("insufficient_available_residents");
        else if (!Qualifications(Store,Definition,Enrollment,Entry.Facility,Entry.Controller,
            Context,Settlement,Building,Terms,Blocked,Error)) return false;
        const bool Assigned=Blocked.IsEmpty();
        Row->SetBoolField(TEXT("assigned"),Assigned);
        if (!Assigned) Row->SetStringField(TEXT("reason"),Blocked);
        else
        {
            // All occupations succeed together. An ineligible industry cannot
            // strand part of its workforce or consume the next one's residents.
            int64 Since=Tick; bool Held=false;
            const auto Prior=ObjectAt(Earlier,Key);
            const auto PriorTerms=ObjectAt(Prior,TEXT("terms"));
            if (PriorTerms && Prior->TryGetBoolField(TEXT("assigned"),Held) && Held && Write(PriorTerms)==Write(Terms) &&
                (!Exact(Prior,TEXT("since_world_tick_exact"),Since) || Since>Previous.WorldTick))
                return Broken(Error,TEXT("The earlier appointment's uninterrupted start is invalid."));
            PutInteger(Row,TEXT("since_world_tick_exact"),Since);
            Available-=Residents; AssignedWorkers+=Workers; Committed+=Residents;
            for (const auto& Job:Definition.RequiredProfessions)
            {
                int64 EarlierCount=0;
                if (!Integer(Trades,*Job.ProfessionId.ToString(),EarlierCount)) return false;
                PutInteger(Trades,*Job.ProfessionId.ToString(),EarlierCount+Job.Workers);
            }
        }
        Assignments->SetObjectField(Key,Row);
        Event.RelatedEntities.AddUnique(Entry.Facility);
        if (Entry.Physical.IsValid()) Event.RelatedEntities.AddUnique(Entry.Physical);
    }
    if (!Before && Assignments->Values.IsEmpty()) return true;
    Staffing->SetObjectField(TEXT("assignments"),Assignments);
    Staffing->SetObjectField(TEXT("professions"),Trades);
    PutInteger(Staffing,TEXT("workers_exact"),AssignedWorkers);
    PutInteger(Staffing,TEXT("committed_residents_exact"),Committed);
    if (Before && Write(Before)==Write(Staffing)) return true;
    auto Payload=MakeShared<FJsonObject>();
    const auto Cause=Before?Previous.EventId:Enrollment.Charter;
    Event.RelatedEntities.AddUnique(Cause);
    Payload->SetStringField(TEXT("source_event_id"),Cause.ToString());
    Payload->SetStringField(TEXT("settlement_charter_id"),Enrollment.Charter.ToString());
    Payload->SetStringField(TEXT("location_id"),Enrollment.Site.ToString());
    Payload->SetStringField(TEXT("civilization_id"),Enrollment.Civilization.ToString());
    Payload->SetStringField(TEXT("territory_id"),Enrollment.Territory.ToString());
    Payload->SetObjectField(TEXT("staffing"),Staffing);
    Event.PayloadJson=Write(Payload);
    if (!Store.AppendWorldEvent(Event,Error)) return false;
    Settlement->SetObjectField(TEXT("workforce"),Staffing);
    Settlement->SetStringField(TEXT("workforce_receipt_id"),Event.EventId.ToString());
    return true;
}

bool ReadStaffing(IOGWorldStore& Store,const UOGSettlementFacilityDefinition& Definition,
    const FOGEntityId& Physical,int64 Start,FOGStrategicRuleContext& Context,FStaffing& Out,FString& Error)
{
    const auto Tick=Context.WorldTick;
    const auto Site=Context.LocationId,Facility=Context.SubjectId;
    bool Found=false;
    FOGSettlementEnrollment Enrollment;
    if (!OGSettlementCharter::ReadEnrollment(Store,Site,Tick,Found,Enrollment,Error) || !Found)
        return Broken(Error,TEXT("A settlement operation cannot outlive its charter evidence."));
    Out.Charter=Enrollment.Charter; Out.Civilization=Enrollment.Civilization; Out.Territory=Enrollment.Territory;
    auto Wait=[&](const TCHAR* Reason){ Out.Blocked=Reason; return true; };
    bool Secured=false,Member=false; FOGTerritoryRecord Territory;
    if (!Store.TryReadTerritory(Out.Territory,Found,Territory,Error) || !Found ||
        !FOGCivilizationLogisticsService::ReadSettlementMembership(Store,Site,Territory,Tick,Member,Error) ||
        !FOGTerritoryControlService(Store).HasSecuredControlAtLocation(
            Site,Context.ActorId,Out.Territory,Tick,Secured,Error)) return false;
    if (!Member || !Secured) return Wait(TEXT("settlement_authority_changed"));

    FOGCivilizationStateRecord State; TSharedPtr<FJsonObject> Root,Program,Settlement;
    const TArray<TSharedPtr<FJsonValue>>* Programs=nullptr;
    if (!Store.TryReadCivilizationState(Out.Civilization,Found,State,Error) || !Found ||
        !Read(State.StateJson,Root,Error)) return Broken(Error,TEXT("The operating civilization is unavailable."));
    const auto Development=ObjectAt(Root,TEXT("development"));
    if (!Development || !Development->TryGetArrayField(TEXT("programs"),Programs) || !Programs)
        return Broken(Error,TEXT("Settlement operation has lost its development programs."));
    // Only the owning society's retained programs and this Territory's
    // settlement records are consulted, never a global resident registry.
    FOGEntityId Bound;
    for (const auto& Value:*Programs)
    {
        const TSharedPtr<FJsonObject>* Row=nullptr;
        if (!Value || !Value->TryGetObject(Row) || !Row || !*Row || !Id(*Row,TEXT("territory_id"),Bound))
            return Broken(Error,TEXT("The settlement's program membership is malformed."));
        if (Bound!=Out.Territory) continue;
        if (Program) return Broken(Error,TEXT("Settlement operation has conflicting territorial programs."));
        Program=*Row;
    }
    const TArray<TSharedPtr<FJsonValue>>* Settlements=nullptr;
    FString ProgramId,Role; int64 Updated=0,Due=0;
    if (!Program || !Program->TryGetStringField(TEXT("definition_id"),ProgramId) || ProgramId!=Enrollment.Program.ToString() ||
        !Exact(Program,TEXT("updated_world_tick_exact"),Updated) || !Exact(Program,TEXT("next_due_world_tick_exact"),Due) ||
        Updated>Tick || !Program->TryGetArrayField(TEXT("settlements"),Settlements) || !Settlements)
        return Broken(Error,TEXT("Facility production has lost its exact civilization boundary."));
    if (Due<Tick) return Wait(TEXT("settlement_assessment_pending"));
    for (const auto& Value:*Settlements)
    {
        const TSharedPtr<FJsonObject>* Row=nullptr;
        if (!Value || !Value->TryGetObject(Row) || !Row || !*Row || !Id(*Row,TEXT("location_id"),Bound))
            return Broken(Error,TEXT("The settlement program has invalid physical locations."));
        if (Bound!=Site) continue;
        if (Settlement) return Broken(Error,TEXT("The settlement has conflicting resident commitments."));
        Settlement=*Row;
    }
    if (!Settlement || !Id(Settlement,TEXT("charter_receipt_id"),Bound) || Bound!=Out.Charter ||
        !Settlement->TryGetStringField(TEXT("location_role"),Role) || FName(*Role)!=Enrollment.Role)
        return Broken(Error,TEXT("The operating location does not match the retained settlement."));
    FOGWorldEvent Event; TSharedPtr<FJsonObject> Staffing;
    if (!Proof(Store,Enrollment,Settlement,Updated,Event,Staffing,Error)) return false;
    if (!Staffing) return Wait(TEXT("awaiting_workforce"));
    Out.Receipt=Event.EventId;
    const auto Assignment=ObjectAt(ObjectAt(Staffing,TEXT("assignments")),Facility.ToString());
    bool Assigned=false;
    if (!Assignment || !Assignment->TryGetBoolField(TEXT("assigned"),Assigned) || !Assigned)
        return Wait(TEXT("workforce_unassigned"));
    const auto Terms=ObjectAt(Assignment,TEXT("terms"));
    int64 Since=0,Committed=0,Population=0,Count=0,Reserved=0,Workers=0,Residents=0;
    FOGEntityId Slot,Manager;
    FString Type;
    const auto Expected=Crew(Definition,Residents,Workers);
    if (!Terms || !Exact(Assignment,TEXT("since_world_tick_exact"),Since) || Since>Event.WorldTick ||
        !Exact(Staffing,TEXT("committed_residents_exact"),Committed) || !Exact(Settlement,TEXT("population_exact"),Population) ||
        !Exact(Terms,TEXT("workers_exact"),Count) || !Exact(Terms,TEXT("committed_residents_exact"),Reserved) ||
        !Id(Terms,TEXT("facility_id"),Bound) || Bound!=Facility || !Id(Terms,TEXT("slot_id"),Slot) ||
        Enrollment.Facility(Slot)!=Facility || !Event.RelatedEntities.Contains(Facility) ||
        !Terms->TryGetStringField(TEXT("definition_id"),Type) || Type!=Definition.DefinitionId.ToString() ||
        Committed<Reserved || Population<Committed)
        return Broken(Error,TEXT("The roster is not a valid allocation at this physical installation."));
    if (Since>Start) return Wait(TEXT("crew_started_inside_interval"));
    const auto Occupations=ObjectAt(Terms,TEXT("professions"));
    if (Residents!=Reserved || Count!=Workers || !Occupations || Write(Occupations)!=Write(Expected))
        return Wait(TEXT("occupation_requirements_changed"));
    if (!Id(Terms,TEXT("controller_id"),Bound) || Bound!=Context.ActorId ||
        !Id(Terms,TEXT("physical_receipt_id"),Bound) || Bound!=Physical ||
        !Event.RelatedEntities.Contains(Physical)) return Wait(TEXT("installation_changed"));
    const auto Epochs=ObjectAt(Terms,TEXT("site")); auto Current=MakeShared<FJsonObject>();
    bool Usable=false;
    if (!Conditions(Store,Site,Tick,Current,Usable,Error)) return false;
    if (!Usable || !Epochs || Write(Epochs)!=Write(Current)) return Wait(TEXT("site_interrupted"));

    const auto Buildings=ObjectAt(Settlement,TEXT("installations"));
    const auto Building=ObjectAt(Buildings,Slot.ToString());
    int64 Housing=0;
    if (!Buildings || !Building || !Exact(Settlement,TEXT("housing_capacity_exact"),Housing))
        return Broken(Error,TEXT("The settlement has lost its resident accommodation."));
    // A residential installation can be disrupted between two civic
    // boundaries. A closed site cannot fund productive capacity in the gap.
    if (Housing<Committed)
        for (const auto& Pair:Buildings->Values)
        {
            const auto Place=ObjectAt(Buildings,Pair.Key);
            int64 Extra=0; FOGEntityId Home,Evidence; bool Available=false;
            if (!Exact(Place,TEXT("housing_exact"),Extra)) return Broken(Error,TEXT("Invalid residential capacity."));
            if (Extra==0) continue;
            if (!Id(Place,TEXT("facility_id"),Home) || !Id(Place,TEXT("physical_receipt_id"),Bound) ||
                !FOGProjectService::ReadOperationalFacilityAt(Store,Home,Site,Tick,Available,Evidence,Error))
                return Broken(Error,TEXT("The facility's residential basis is unreadable."));
            if (!Available || Evidence!=Bound) continue;
            if (Extra>MAX_int64-Housing) return Broken(Error,TEXT("The active housing count overflowed."));
            Housing+=Extra;
            if (Housing>=Committed) break;
        }
    if (Housing<Committed) return Wait(TEXT("accommodation_interrupted"));
    TArray<FOGCivilizationDimensionRecord> Dimensions;
    if (!Store.ListCivilizationDimensions(Out.Civilization,Dimensions,Error)) return false;
    auto Grades=MakeShared<FJsonObject>();
    for (const auto& Dimension:Dimensions)
    {
        TSharedPtr<FJsonObject> Detail;
        if (!Read(Dimension.StateJson,Detail,Error)) return false;
        Detail->SetStringField(TEXT("grade"),Dimension.Grade.ToString());
        Grades->SetObjectField(Dimension.DimensionId.ToString(),Detail);
    }
    Context.TerritoryId=Out.Territory;
    Context.Bindings.Add(TEXT("civilization"),Out.Civilization);
    Context.Bindings.Add(TEXT("settlement"),Site);
    Context.Bindings.Add(TEXT("facility"),Facility);
    if (Id(Program,TEXT("manager_ruler_id"),Manager)) Context.Bindings.Add(TEXT("manager"),Manager);
    Context.Facts->SetObjectField(TEXT("civilization"),Root);
    Context.Facts->SetObjectField(TEXT("dimensions"),Grades);
    Context.Facts->SetObjectField(TEXT("settlement"),Settlement);
    Context.Facts->SetObjectField(TEXT("crew"),Terms);
    return Qualifications(Store,Definition,Enrollment,Facility,Context.ActorId,
        Context,Settlement,Building,Terms,Out.Blocked,Error);
}
}
