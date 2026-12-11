#include "World/OGTerritoryProjectDefinition.h"

#include "Dom/JsonObject.h"
#include "Runtime/OGFoundationStrategicRuntime.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGProjectService.h"
#include "World/OGTerritoryControlService.h"

namespace
{
FString SaveProjectLabel(const FText& Label, const FString* Source = nullptr, const FOGProjectPhasePlan* Plan = nullptr,
    const FOGEntityId* Territory = nullptr)
{
    auto Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("display_name"), Label.ToString());
    if (Source)
        Payload->SetStringField(TEXT("original_source_reference"), *Source);
    if (Territory) Payload->SetStringField(TEXT("territory_id"), Territory->ToString());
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
    if (System != DefinitionSystem() || DisplayName.ToString().TrimStartAndEnd().IsEmpty() ||
        OriginalSourceReference.TrimStartAndEnd().IsEmpty() || !LocationId.IsValid() ||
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

bool UOGTerritoryProjectDefinition::Issue(IOGWorldStore& Store, FOGFoundationStrategicRuntime& Runtime,
    const FOGEntityId& RulerId, const FOGEntityId& TerritoryId, int64 WorldTick,
    FOGEntityId& OutProjectId, FOGEntityId& OutScheduleId, FString& Error,
    FOGCanonicalClockRuntime* Clock) const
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
    if (!Store.TryReadTerritory(TerritoryId, bFound, Holding, Error))
        return Rollback();
    bool bControlledSite = false;
    if (bFound && !FOGTerritoryControlService(Store).HasSecuredControlAtLocation(
        LocationId, RulerId, TerritoryId, WorldTick, bControlledSite, Error)) return Rollback();
    if (!bFound || !bControlledSite)
    {
        Error = TEXT("The authored project belongs to a different holding.");
        return Rollback();
    }

    FOGFoundationStrategicContext Context;
    Context.OwnerId = RulerId;
    Context.TerritoryId = TerritoryId;
    Context.LocationId = LocationId;
    FOGFoundationStrategicCommand Command;
    Command.Action = EOGFoundationStrategicAction::StartProject;
    Command.DefinitionId = DefinitionId;
    Command.WorldTick = WorldTick;
    Command.DueWorldTick = WorldTick + DurationWorldTicks;
    Command.ResourceCosts = ResourceCosts;
    Command.PayloadJson = SaveProjectLabel(DisplayName, &OriginalSourceReference, nullptr, &TerritoryId);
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
        Phase.PayloadJson = SaveProjectLabel(Authored.DisplayName, nullptr, &Authored.Plan);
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
