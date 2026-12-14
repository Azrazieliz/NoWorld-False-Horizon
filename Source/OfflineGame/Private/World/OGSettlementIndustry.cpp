#include "World/OGSettlementIndustry.h"
#include "World/OGCivilizationDevelopmentDefinition.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGTerritoryProjectDefinition.h"
#include "World/OGProjectService.h"
#include "World/OGOperationalFacilityDefinition.h"
#include "OGSovereigntyJson.h"
#include "OGWorldCatchment.h"

bool UOGSettlementFacilityDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (!bRequiresSecuredControl || HousingPlaces<0 || (HousingPlaces==0 && RequiredProfessions.IsEmpty()) ||
        (OperationIntervalWorldTicks>0)==RequiredProfessions.IsEmpty())
    { Error=TEXT("A settlement installation needs secured control, actual housing or a staffed operation, and its own timing."); return false; }
    int64 Residents=0;
    TSet<FOGContentId> Professions;
    for (const auto& Job:RequiredProfessions)
    {
        if (!Job.ProfessionId.IsValid() || Professions.Contains(Job.ProfessionId) ||
            Job.Workers<=0 || Job.ResidentsPerWorker<=0 || Job.Workers>(MAX_int64-Residents)/Job.ResidentsPerWorker)
        { Error=TEXT("A profession needs a distinct identity and a positive representable resident commitment."); return false; }
        Professions.Add(Job.ProfessionId);
        Residents+=Job.Workers*Job.ResidentsPerWorker;
        if (!FOGStrategicRuleExecution::ValidatePredicate(Job.QualifiedWhen,Error)) return false;
        TSet<FName> Needs;
        for (const auto Need:Job.RequiredMetNeeds)
        {
            if (Need.IsNone() || Needs.Contains(Need))
            { Error=TEXT("A profession must name distinct settled needs."); return false; }
            Needs.Add(Need);
        }
    }
    return true;
}

bool UOGCivilizationDevelopmentDefinition::ValidateResolvedReferences(
    const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!Super::ValidateResolvedReferences(Resolve,Error)) return false;
    struct FSlot
    {
        FOGContentId Type;
        TArray<FOGEntityId> Requires;
        bool Commissioned=false;
    };
    TMap<FName,TMap<FOGEntityId,FSlot>> Roles;
    for (const auto& Decision:Decisions)
    {
        if (!Decision.ProjectDefinitionId.IsValid()) continue;
        const auto* Project=Cast<UOGTerritoryProjectDefinition>(
            Resolve(UOGTerritoryProjectDefinition::DefinitionSystem(),Decision.ProjectDefinitionId));
        if (!Project) { Error=TEXT("A development decision requires the declared Project."); return false; }
        const auto* Local=Cast<UOGSettlementProjectDefinition>(Project);
        if (!Local) continue;
        if (Decision.SettlementRole!=Local->SettlementRole || Decision.SettlementRole.IsNone())
        { Error=TEXT("A charter-bound Project must be issued at its declared settlement role."); return false; }
        auto& Slots=Roles.FindOrAdd(Decision.SettlementRole);
        for (const auto& Phase:Local->Phases)
        {
            for (const auto& Required:Phase.Plan.RequiredOperationalFacilities) Slots.FindOrAdd(Required);
            const auto& Change=Phase.Plan.FacilityChange;
            if (!Change.IsConfigured()) continue;
            auto& Slot=Slots.FindOrAdd(Change.FacilityId);
            const bool Commission=Change.Operation==EOGProjectFacilityChange::Commission;
            if ((Slot.Type.IsValid() && Slot.Type!=Change.FacilityTypeId) || (Commission && Slot.Commissioned))
            { Error=TEXT("A charter-local facility needs one commissioning decision and a consistent type."); return false; }
            Slot.Type=Change.FacilityTypeId;
            Slot.Commissioned|=Commission;
        }
    }
    for (auto& Role:Roles)
    {
        const auto* Settlement=Settlements.FindByPredicate([&](const auto& S){return S.LocationRole==Role.Key;});
        if (!Settlement) { Error=TEXT("The installation has no resident settlement."); return false; }
        TMap<FOGEntityId,TArray<FOGEntityId>> Downstream;
        TMap<FOGEntityId,int32> Remaining;
        TArray<FOGEntityId> Ready;
        int64 Housing=0;
        for (auto& Slot:Role.Value)
        {
            if (!Slot.Value.Commissioned)
            { Error=TEXT("A charter-local facility cannot be used without its actual commissioning Project."); return false; }
            const auto* Facility=Cast<UOGOperationalFacilityDefinition>(Resolve(
                UOGOperationalFacilityDefinition::DefinitionSystem(),Slot.Value.Type));
            if (!Facility) { Error=TEXT("The settlement's facility definition is not installed."); return false; }
            if (const auto* Local=Cast<UOGSettlementFacilityDefinition>(Facility))
            {
                if (!Local->ValidateDefinition(Error)) return false;
                if (Local->HousingPlaces>MAX_int64-Housing)
                { Error=TEXT("The combined housing exceeds exact population representation."); return false; }
                Housing+=Local->HousingPlaces;
                for (const auto& Job:Local->RequiredProfessions)
                    for (const auto Need:Job.RequiredMetNeeds)
                        if (!Settlement->Needs.ContainsByPredicate([&](const auto& Entry){return Entry.NeedId==Need;}))
                        { Error=TEXT("An occupation requires a need not assessed by its settlement."); return false; }
                Slot.Value.Requires=Local->RequiredOperationalFacilities;
                for (const auto& Required:Slot.Value.Requires)
                {
                    if (!Role.Value.Contains(Required))
                    { Error=TEXT("An operating dependency refers outside its local charter."); return false; }
                    Downstream.FindOrAdd(Required).Add(Slot.Key);
                }
            }
            Remaining.Add(Slot.Key,Slot.Value.Requires.Num());
            if (Slot.Value.Requires.IsEmpty()) Ready.Add(Slot.Key);
        }
        for (int32 Index=0;Index<Ready.Num();++Index)
            if (const auto* Dependent=Downstream.Find(Ready[Index]))
                for (const auto& Next:*Dependent)
                    if (--Remaining.FindChecked(Next)==0) Ready.Add(Next);
        if (Ready.Num()!=Role.Value.Num())
        { Error=TEXT("Charter-bound installations cannot depend on themselves transitively."); return false; }
    }
    return true;
}

namespace OGSettlementIndustry
{
using namespace OGSovereigntyJson;
namespace
{
bool Invalid(FString& Error,const TCHAR* Message)
{ if (Error.IsEmpty()) Error=Message; return false; }
}

bool Prepare(IOGWorldStore& Store,const UOGSettlementProjectDefinition& Project,
    const FOGContentId& Program,const FOGEntityId& Civilization,const FOGEntityId& Territory,
    const FOGEntityId& Site,const FOGContentId& Decision,const TSharedPtr<FJsonObject>& Settlement,
    const TSharedPtr<FJsonObject>& History,int64 Tick,FOGSettlementEnrollment& Enrollment,
    bool& Eligible,FString& Error)
{
    bool Found=false; Eligible=false; FOGEntityId Witness;
    if (!Settlement || !Id(Settlement,TEXT("charter_receipt_id"),Witness) ||
        !OGSettlementCharter::ReadEnrollment(Store,Site,Tick,Found,Enrollment,Error) || !Found ||
        Enrollment.Charter!=Witness || Enrollment.Civilization!=Civilization || Enrollment.Territory!=Territory ||
        Enrollment.Role!=Project.SettlementRole || Enrollment.Program!=Program)
        return Invalid(Error,TEXT("An autonomous Project has lost its exact role and settlement authority."));
    FOGSiteEnvironment Climate;
    if (!OGWorldCatchment::ReadSite(Store,Site,Tick,Climate,Error)) return false;
    if (!Climate.Suitable) return true;
    const TSharedPtr<FJsonObject>* Earlier=nullptr;
    if (History->TryGetObjectField(Decision.ToString(),Earlier))
    {
        FOGProjectRecord Prior;
        if (!Earlier || !*Earlier || !Id(*Earlier,TEXT("project_id"),Witness) ||
            !Store.TryReadProject(Witness,Found,Prior,Error) || !Found || Prior.LocationId!=Site ||
            Prior.ProjectTypeId!=Project.DefinitionId || Prior.StartWorldTick>Tick)
            return Invalid(Error,TEXT("The earlier settlement order has lost its issued Project."));
        if (Prior.Status==EOGProjectStatus::Planned || Prior.Status==EOGProjectStatus::Active) return true;
    }
    // Test only the first requested change per slot. Later phases may
    // lawfully change the state produced by an earlier phase of this order.
    TArray<int32> Order;
    for (int32 Index=0;Index<Project.Phases.Num();++Index)
        if (Project.Phases[Index].Plan.FacilityChange.IsConfigured()) Order.Add(Index);
    Order.Sort([&](int32 A,int32 B)
    {
        const auto Left=Project.Phases[A].ResolveOffsetWorldTicks,Right=Project.Phases[B].ResolveOffsetWorldTicks;
        return Left==Right?A<B:Left<Right;
    });
    TSet<FOGEntityId> Seen;
    for (const auto Index:Order)
    {
        const auto& Change=Project.Phases[Index].Plan.FacilityChange;
        if (Seen.Contains(Change.FacilityId)) continue;
        Seen.Add(Change.FacilityId);
        const auto Facility=Enrollment.Facility(Change.FacilityId);
        TSharedPtr<FJsonObject> Entity;
        if (!Load(Store,Facility,TEXT("production_facility"),Found,Entity,Error)) return false;
        if (Found==(Change.Operation==EOGProjectFacilityChange::Commission)) return true;
        if (Found)
        {
            FString Type; FOGEntityId Location,Receipt; bool HasPhysical=false,Operational=false;
            if (!Id(Entity,TEXT("location_id"),Location) || Location!=Site ||
                !Entity->TryGetStringField(TEXT("facility_type_id"),Type) || Type!=Change.FacilityTypeId.ToString() ||
                !FOGProjectService::ReadFacilityPhysicalAt(Store,Facility,Tick,HasPhysical,Operational,Receipt,Error) ||
                !HasPhysical || !Receipt.IsValid())
                return Invalid(Error,TEXT("The local installation no longer matches its issued physical facility."));
            if (Operational!=(Change.Operation==EOGProjectFacilityChange::Withdraw)) return true;
        }
    }
    Eligible=true;
    return true;
}

bool Revalidate(IOGWorldStore& Store,const FOGProjectRecord& Project,const TSharedPtr<FJsonObject>& Payload,
    FOGStrategicRuleContext& Context,FString* Unmet,FString& Error)
{
    if (!Payload->HasField(TEXT("settlement_charter_id"))) return true;
    FOGEntityId Witness,Civilization; FOGSettlementEnrollment Enrollment;
    FString Role,Program; bool Found=false;
    if (!Id(Payload,TEXT("settlement_charter_id"),Witness) || !Id(Payload,TEXT("civilization_id"),Civilization) ||
        !Payload->TryGetStringField(TEXT("settlement_role"),Role) || !Payload->TryGetStringField(TEXT("development_program_id"),Program) ||
        !OGSettlementCharter::ReadEnrollment(Store,Project.LocationId,Project.StartWorldTick,Found,Enrollment,Error) ||
        !Found || Enrollment.Charter!=Witness || Enrollment.Civilization!=Civilization ||
        Enrollment.Territory!=Context.TerritoryId || Enrollment.Role.ToString()!=Role || Enrollment.Program.ToString()!=Program)
        return Invalid(Error,TEXT("The Project has lost the original settlement issuance authority."));
    Context.Bindings.Add(TEXT("civilization"),Civilization);
    Context.Bindings.Add(TEXT("settlement"),Project.LocationId);
    Context.Bindings.Add(TEXT("settlement_charter"),Witness);
    if (!Unmet) return true;
    bool Secured=false; FOGSiteEnvironment Climate;
    if (!FOGTerritoryControlService(Store).HasSecuredControlAtLocation(
        Project.LocationId,Project.OwnerEntityId,Enrollment.Territory,Context.WorldTick,Secured,Error) ||
        !OGWorldCatchment::ReadSite(Store,Project.LocationId,Context.WorldTick,Climate,Error)) return false;
    if (!Secured) *Unmet=TEXT("The Project sponsor has lost secured control of the settlement.");
    else if (!Climate.Suitable) *Unmet=TEXT("The settlement no longer meets its environmental requirements.");
    return true;
}
}
