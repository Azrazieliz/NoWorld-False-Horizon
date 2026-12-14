#include "World/OGTerritoryProjectDefinition.h"

#include "Dom/JsonObject.h"
#include "Runtime/OGFoundationStrategicRuntime.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGProjectService.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGOperationalFacilityDefinition.h"
#include "World/OGSettlementCharter.h"
#include "World/OGWorldSurface.h"
#include "OGWorldCatchment.h"

namespace
{
FString SaveProjectLabel(const FText& Label, const FString* Source = nullptr, const FOGProjectPhasePlan* Plan = nullptr,
    const FOGEntityId* Territory = nullptr, const FOGSettlementEnrollment* Enrollment = nullptr)
{
    auto Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("display_name"), Label.ToString());
    if (Source)
        Payload->SetStringField(TEXT("original_source_reference"), *Source);
    if (Territory) Payload->SetStringField(TEXT("territory_id"), Territory->ToString());
    if (Enrollment)
    {
        Payload->SetStringField(TEXT("settlement_charter_id"),Enrollment->Charter.ToString());
        Payload->SetStringField(TEXT("civilization_id"),Enrollment->Civilization.ToString());
        Payload->SetStringField(TEXT("settlement_role"),Enrollment->Role.ToString());
        Payload->SetStringField(TEXT("development_program_id"),Enrollment->Program.ToString());
    }
    if (Plan) Plan->WriteTo(*Payload);
    FString Json;
    FJsonSerializer::Serialize(Payload, TJsonWriterFactory<>::Create(&Json));
    return Json;
}
}

bool UOGTerritoryProjectDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error))
        return false;
    const auto* SiteProject=Cast<UOGSettlementProjectDefinition>(this);
    if (System != DefinitionSystem() || DisplayName.ToString().TrimStartAndEnd().IsEmpty() ||
        OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        (SiteProject?(LocationId.IsValid() || SiteProject->SettlementRole.IsNone() || Phases.IsEmpty()):!LocationId.IsValid()) ||
        DurationWorldTicks < 0 || bExplicitNoCost != ResourceCosts.IsEmpty())
    {
        Error = TEXT("A territory project requires its authored source, name, location, duration and costs.");
        return false;
    }
    TSet<FOGContentId> Resources;
    for (const auto& Cost : ResourceCosts)
    {
        if (!Cost.ResourceId.IsValid() || Cost.Amount <= 0 || Resources.Contains(Cost.ResourceId))
        {
            Error = TEXT("Project costs require distinct resource IDs and positive amounts.");
            return false;
        }
        Resources.Add(Cost.ResourceId);
    }
    TMap<FOGContentId, int64> EarlierPhaseDeadlines;
    if (SiteProject && !Phases.ContainsByPredicate([](const auto& Phase){return Phase.Plan.IsConfigured();}))
    { Error=TEXT("A settlement Project must have an actual executable phase."); return false; }
    for (const auto& Phase : Phases)
    {
        if (!Phase.PhaseId.IsValid() || EarlierPhaseDeadlines.Contains(Phase.PhaseId) ||
            Phase.DisplayName.ToString().TrimStartAndEnd().IsEmpty() || Phase.StartOffsetWorldTicks < 0 ||
            Phase.ResolveOffsetWorldTicks < Phase.StartOffsetWorldTicks ||
            Phase.ResolveOffsetWorldTicks > DurationWorldTicks)
        {
            Error = TEXT("Project phases require distinct IDs, names and dates within the project duration.");
            return false;
        }
        if (!Phase.Plan.Validate(Error)) return false;
        if (SiteProject)
            for (const auto& Role:Phase.Plan.RequiredAssignmentRoles)
            {
                const FName Key(*Role.ToString());
                if (Key==TEXT("settlement") || Key==TEXT("settlement_charter") ||
                    Key==TEXT("civilization") || Key==TEXT("site_ground_receipt"))
                { Error=TEXT("A settlement Project assignment cannot replace its own site authority."); return false; }
            }
        if (Phase.Plan.Training.IsConfigured() &&
            (Phase.ResolveOffsetWorldTicks <= 0 ||
             Phase.Plan.Training.MinimumAssignmentWorldTicks > Phase.ResolveOffsetWorldTicks - Phase.StartOffsetWorldTicks))
        {
            Error = TEXT("The authored training assignment duration cannot be achieved before its deadline.");
            return false;
        }
        for (const FOGContentId& Prerequisite : Phase.Plan.RequiredEarlierPhases)
        {
            const int64* Due = EarlierPhaseDeadlines.Find(Prerequisite);
            if (!Due || *Due > Phase.ResolveOffsetWorldTicks)
            {
                Error = TEXT("Each Project prerequisite must be an earlier phase due by this stage.");
                return false;
            }
        }
        EarlierPhaseDeadlines.Add(Phase.PhaseId, Phase.ResolveOffsetWorldTicks);
    }
    return true;
}

void UOGSettlementProjectDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Phase:Phases)
        if (Phase.Plan.FacilityChange.IsConfigured())
        {
            FOGDefinitionReference Ref; Ref.System=UOGOperationalFacilityDefinition::DefinitionSystem();
            Ref.Id=Phase.Plan.FacilityChange.FacilityTypeId;
            Out.Add(Ref);
        }
}

bool UOGSettlementProjectDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!Super::ValidateResolvedReferences(Resolve,Error)) return false;
    for (const auto& Phase:Phases)
    {
        const auto& Change=Phase.Plan.FacilityChange;
        if (Change.IsConfigured() && !Cast<UOGOperationalFacilityDefinition>(
            Resolve(UOGOperationalFacilityDefinition::DefinitionSystem(),Change.FacilityTypeId)))
        { Error=TEXT("A settlement installation must name the actual operational facility type."); return false; }
    }
    return true;
}

bool UOGTerritoryProjectDefinition::Issue(IOGWorldStore& Store, FOGFoundationStrategicRuntime& Runtime,
    const FOGEntityId& RulerId, const FOGEntityId& TerritoryId, int64 WorldTick,
    FOGEntityId& OutProjectId, FOGEntityId& OutScheduleId, FString& Error,
    FOGCanonicalClockRuntime* Clock) const
{
    return IssueAt(Store,Runtime,RulerId,TerritoryId,WorldTick,OutProjectId,OutScheduleId,Error,Clock,nullptr);
}

bool UOGTerritoryProjectDefinition::IssueAt(IOGWorldStore& Store, FOGFoundationStrategicRuntime& Runtime,
    const FOGEntityId& RulerId, const FOGEntityId& TerritoryId, int64 WorldTick,
    FOGEntityId& OutProjectId, FOGEntityId& OutScheduleId, FString& Error,
    FOGCanonicalClockRuntime* Clock,const FOGSettlementEnrollment* Enrollment) const
{
    OutProjectId = FOGEntityId();
    OutScheduleId = FOGEntityId();
    Error.Reset();
    auto* Library = UOGDefinitionLibrary::Get();
    if (!Library || Library->Resolve(DefinitionSystem(), DefinitionId) != this || !ValidateDefinition(Error))
    {
        if (Error.IsEmpty()) Error = TEXT("This authored project is no longer installed.");
        return false;
    }
    if (!RulerId.IsValid() || !TerritoryId.IsValid() || WorldTick < 0 || DurationWorldTicks > MAX_int64 - WorldTick)
    {
        Error = TEXT("The selected holding or project timing is unavailable.");
        return false;
    }
    if (!Clock || &Runtime.Store != &Store || &Clock->Store != &Store ||
        Clock->GetGameplayObservationTick() != WorldTick)
    {
        Error = TEXT("Project issuance, phases and deadlines require the same live canonical World clock observation.");
        return false;
    }
    const bool bNestedExecution = Store.IsWriteTransactionActive();
    const auto* SiteProject=Cast<UOGSettlementProjectDefinition>(this);
    if ((SiteProject!=nullptr)!=(Enrollment!=nullptr) || (Enrollment &&
        (!bNestedExecution || Enrollment->Territory!=TerritoryId || Enrollment->Role!=SiteProject->SettlementRole)))
    { Error=TEXT("Settlement construction requires an authorized decision at its enrolled role."); return false; }
    if (bNestedExecution && !Clock->IsResolvingGameplayAction())
    {
        Error = TEXT("Issuing a Project requires its own transaction for the order and deadlines.");
        return false;
    }
    if (!Store.BeginTransaction(Error))
        return false;
    const auto Rollback = [&Store]()
    {
        FString Ignored;
        Store.RollbackTransaction(Ignored);
        return false;
    };

    FOGTerritoryRecord Holding;
    bool bFound = false;
    const auto Site=Enrollment?Enrollment->Site:LocationId;
    if (Enrollment)
    {
        FOGSettlementEnrollment Current; FOGWorldSiteGround Ground; FOGSiteEnvironment Climate;
        if (!OGSettlementCharter::ReadEnrollment(Store,Site,WorldTick,bFound,Current,Error) || !bFound ||
            Current.Charter!=Enrollment->Charter || Current.Civilization!=Enrollment->Civilization ||
            Current.Territory!=TerritoryId || Current.Program!=Enrollment->Program || Current.Role!=Enrollment->Role ||
            !FOGWorldSurfaceService::ReadSupportAt(Store,Site,WorldTick,Ground,Error) || !Ground.CanRealize() ||
            !OGWorldCatchment::ReadSite(Store,Site,WorldTick,Climate,Error) || !Climate.Suitable)
        {
            if (Error.IsEmpty()) Error=TEXT("The settlement has lost its charter, site support or environmental requirements.");
            return Rollback();
        }
    }
    if (!Store.TryReadTerritory(TerritoryId, bFound, Holding, Error))
        return Rollback();
    bool bControlledSite = false;
    if (bFound && !FOGTerritoryControlService(Store).HasSecuredControlAtLocation(
        Site, RulerId, TerritoryId, WorldTick, bControlledSite, Error)) return Rollback();
    if (!bFound || !bControlledSite)
    {
        Error = TEXT("The authored project belongs to a different holding.");
        return Rollback();
    }

    FOGFoundationStrategicContext Context;
    Context.OwnerId = RulerId;
    Context.TerritoryId = TerritoryId;
    Context.LocationId = Site;
    FOGFoundationStrategicCommand Command;
    Command.Action = EOGFoundationStrategicAction::StartProject;
    Command.DefinitionId = DefinitionId;
    Command.WorldTick = WorldTick;
    Command.DueWorldTick = WorldTick + DurationWorldTicks;
    Command.ResourceCosts = ResourceCosts;
    Command.PayloadJson = SaveProjectLabel(DisplayName, &OriginalSourceReference, nullptr, &TerritoryId,Enrollment);
    FOGFoundationStrategicCommandResult Result;
    if (!Runtime.ExecuteInternal(Context, Command, Result, Error, false, true))
        return Rollback();

    FOGProjectService Projects(Store);
    TArray<int64> PhaseDeadlines;
    for (int32 Index = 0; Index < Phases.Num(); ++Index)
    {
        const auto& Authored = Phases[Index];
        FOGProjectPhaseRecord Phase;
        Phase.ProjectId = Result.EntityId;
        Phase.PhaseId = Authored.PhaseId;
        Phase.Sequence = Index;
        Phase.StartWorldTick = WorldTick + Authored.StartOffsetWorldTicks;
        Phase.ResolveWorldTick = WorldTick + Authored.ResolveOffsetWorldTicks;
        FOGProjectPhasePlan Plan=Authored.Plan;
        if (Enrollment)
        {
            if (Plan.FacilityChange.IsConfigured())
                Plan.FacilityChange.FacilityId=Enrollment->Facility(Plan.FacilityChange.FacilityId);
            for (auto& Required:Plan.RequiredOperationalFacilities) Required=Enrollment->Facility(Required);
            if (!Plan.Validate(Error)) return Rollback();
        }
        Phase.PayloadJson = SaveProjectLabel(Authored.DisplayName, nullptr, &Plan);
        if (Phase.PayloadJson.IsEmpty())
        {
            Error = TEXT("Could not save an authored Project phase.");
            return Rollback();
        }
        // Even a timing-only phase is observable work at its own exact
        // deadline. Start and final boundary phases already share those
        // canonical settlements, so only register internal distinct ticks.
        if (Phase.ResolveWorldTick > WorldTick && Phase.ResolveWorldTick < Command.DueWorldTick)
            PhaseDeadlines.AddUnique(Phase.ResolveWorldTick);
        if (!Projects.SetProjectPhaseInternal(Phase, Error, true))
            return Rollback();
    }
    FOGProjectRecord Project;
    if (!Phases.IsEmpty() && !Projects.RefreshProjectInternal(Result.EntityId, WorldTick, Project, Error, nullptr, true))
        return Rollback();

    FOGWorldDirectorScheduleRecord Schedule;
    if (DurationWorldTicks > 0 &&
        !Runtime.ScheduleDueActionInternal(Context, Result.EntityId, FName(TEXT("project")),
            WorldTick, Command.DueWorldTick, Schedule, Error, true))
        return Rollback();
    TArray<FOGCanonicalDueActionRegistration> PhaseSchedules;
    const auto AddDeadline = [&](const FOGWorldDirectorScheduleRecord& Deadline)
    {
        TSharedPtr<FJsonObject> Provenance;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Deadline.DecisionProvenanceJson), Provenance) || !Provenance)
        { Error = TEXT("The issued Project deadline has no consequence provenance."); return false; }
        FOGCanonicalDueActionRegistration Registration;
        Registration.ScheduleId = Deadline.ScheduleId; Registration.ResolverKey = FOGFoundationStrategicRuntime::DueResolverKey();
        Registration.ScopeId = RulerId;
        FString ScopeText;
        if (Provenance->TryGetStringField(TEXT("consequence_scope_id"), ScopeText) &&
            (!FGuid::Parse(ScopeText, Registration.ScopeId.Value) || !Registration.ScopeId.IsValid())) return false;
        Provenance->TryGetNumberField(TEXT("requested_loss_bps"), Registration.RequestedLossBps);
        Provenance->TryGetNumberField(TEXT("maximum_loss_bps"), Registration.MaximumLossBps);
        Provenance->TryGetBoolField(TEXT("causally_locked"), Registration.bCausallyLocked);
        Provenance->TryGetBoolField(TEXT("protected_collapse"), Registration.bProtectedCollapse);
        PhaseSchedules.Add(Registration);
        return true;
    };
    PhaseDeadlines.Sort();
    for (const int64 Due : PhaseDeadlines)
    {
        FOGWorldDirectorScheduleRecord PhaseSchedule;
        if (!Runtime.ScheduleDueActionInternal(Context, Result.EntityId, TEXT("project_phase"),
            WorldTick, Due, PhaseSchedule, Error, true)) return Rollback();
        if (!AddDeadline(PhaseSchedule)) return Rollback();
    }
    if (Schedule.ScheduleId.IsValid() && !AddDeadline(Schedule)) return Rollback();
    const bool bCommitted = !PhaseSchedules.IsEmpty() ?
        (bNestedExecution ?
            Clock->CommitNestedTransactionWithDueActions(PhaseSchedules, Error) :
            Clock->CommitTransactionWithDueActions(PhaseSchedules, Error)) :
        Store.CommitTransaction(Error);
    if (!bCommitted) return Rollback();

    OutProjectId = Result.EntityId;
    OutScheduleId = Schedule.ScheduleId;
    return true;
}
