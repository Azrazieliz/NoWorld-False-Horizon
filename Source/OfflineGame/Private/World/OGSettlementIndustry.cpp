#include "World/OGSettlementIndustry.h"
#include "World/OGCivilizationDevelopmentDefinition.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGTerritoryProjectDefinition.h"
#include "World/OGProjectService.h"
#include "OGSovereigntyJson.h"
#include "OGWorldCatchment.h"

bool UOGCivilizationDevelopmentDefinition::ValidateResolvedReferences(
    const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!Super::ValidateResolvedReferences(Resolve,Error)) return false;
    struct FSlot
    {
        FOGContentId Type;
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
    for (const auto& Role:Roles)
        for (const auto& Slot:Role.Value)
            if (!Slot.Value.Commissioned)
            { Error=TEXT("A charter-local facility cannot be used without its actual commissioning Project."); return false; }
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
