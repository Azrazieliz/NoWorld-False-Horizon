#include "World/OGProjectService.h"

#include "Dom/JsonObject.h"
#include "Events/OGWorldEvent.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGProjectPhasePlan.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGEcologySourceState.h"
#include "World/OGTerritoryControlService.h"

namespace
{
bool ControlsEcologyLocation(IOGWorldStore& Store, const FOGEntityId& Ruler,
    const FOGEntityId& Location, int64 Tick, bool& bControlled, FString& Error)
{
    bControlled = false;
    TArray<FOGTerritoryClaimRecord> Claims;
    if (!Store.ListActiveClaimsForLocation(Location, Claims, Error)) return false;
    for (const auto& Claim : Claims)
    {
        if (Claim.RulerId != Ruler) continue;
        FOGTerritoryEffectiveControlResult Control;
        if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(Claim.TerritoryId, Tick, Control, Error))
            return false;
        if (!Control.bContested && Control.EffectiveRulerIds.Contains(Ruler))
        {
            bControlled = true;
            break;
        }
    }
    return true;
}

bool ReadRestorationOutcome(IOGWorldStore& Store, const FOGProjectRecord& Project, const FOGProjectPhaseRecord& Phase,
    const FOGProjectPhasePlan& Plan, FOGEcologySourceState& Destination, FOGEcologySourceState& Donor,
    FString& Unmet, FString& Error)
{
    const auto& Restoration = Plan.EcologyRestoration;
    bool bKnown = false;
    if (!Destination.Read(Store, Restoration.DestinationSourceId, Error) ||
        !Destination.IsKnownTo(Store, Project.OwnerEntityId, bKnown, Error)) return false;
    if (!bKnown || Destination.Location != Project.LocationId)
    {
        Unmet = TEXT("The Project needs its exact surveyed source at this location.");
        return true;
    }
    if (!Destination.bRemoved)
    {
        Unmet = TEXT("The destination source is already inhabited.");
        return true;
    }
    bool bControlled = false;
    if (!ControlsEcologyLocation(Store, Project.OwnerEntityId, Destination.Location, Phase.ResolveWorldTick, bControlled, Error))
        return false;
    if (!bControlled)
    {
        Unmet = TEXT("The destination is no longer secured.");
        return true;
    }
    const auto* Library = UOGDefinitionLibrary::Get();
    const auto* Rule = Library ? Cast<UOGEcologyHarvestDefinition>(
        Library->Resolve(UOGEcologyHarvestDefinition::SystemId(), Destination.HarvestRule)) : nullptr;
    FString RuleError;
    if (!Rule || !Rule->ValidateDefinition(RuleError) || Rule->SurveySites.FindRef(Restoration.DestinationSourceId) != Destination.Location)
    {
        Unmet = TEXT("The destination's original ecology rule is unavailable.");
        return true;
    }

    if (Restoration.Cause == EOGEcologyRestorationCause::PreservedStock)
    {
        if (!Rule->ReintroductionStock.IsValid() || !Plan.Consumes.ContainsByPredicate([&](const auto& Cost)
            {
                return Cost.ResourceId == Rule->ReintroductionStock && Cost.Amount >= Rule->ReintroductionStockAmount;
            }))
            Unmet = TEXT("The phase does not consume the required viable stock.");
        return true;
    }

    if ((Restoration.Cause == EOGEcologyRestorationCause::Migration && !Rule->bAllowMigration) ||
        (Restoration.Cause == EOGEcologyRestorationCause::Reproduction && !Rule->bAllowReproduction))
    {
        Unmet = TEXT("This population cannot return through the selected mechanism.");
        return true;
    }
    if (!Donor.Read(Store, Restoration.DonorSourceId, Error) ||
        !Donor.IsKnownTo(Store, Project.OwnerEntityId, bKnown, Error)) return false;
    if (!bKnown || Donor.bRemoved || Donor.HarvestRule != Destination.HarvestRule || Donor.Id == Destination.Id ||
        Rule->SurveySites.FindRef(Restoration.DonorSourceId) != Donor.Location)
    {
        Unmet = TEXT("There is no eligible living population at the supplying source.");
        return true;
    }
    if (!ControlsEcologyLocation(Store, Project.OwnerEntityId, Donor.Location, Phase.ResolveWorldTick, bControlled, Error))
        return false;
    if (!bControlled) Unmet = TEXT("The supplying source is no longer secured.");
    return true;
}

bool ApplyRestoration(IOGWorldStore& Store, const FOGProjectRecord& Project, const FOGProjectPhaseRecord& Phase,
    const FOGEcologyRestorationPlan& Restoration, FOGEcologySourceState& Destination,
    FOGEcologySourceState& Donor, FString& Error)
{
    FOGWorldEvent Event;
    Event.EventId = FOGEntityId::NewId();
    Event.EventType = TEXT("ecology.source_reintroduced");
    Event.PrimaryEntity = Project.OwnerEntityId;
    Event.RelatedEntities = {Project.ProjectId, Destination.Id, Destination.Location};
    if (Donor.Id.IsValid())
    {
        Event.RelatedEntities.AddUnique(Donor.Id);
        Event.RelatedEntities.AddUnique(Donor.Location);
    }
    Event.WorldTick = Phase.ResolveWorldTick;
    Event.bChronicleEligible = true;
    auto Receipt = MakeShared<FJsonObject>();
    Receipt->SetStringField(TEXT("cause"), Restoration.CauseId());
    Receipt->SetStringField(TEXT("source_id"), Restoration.DestinationSourceId);
    Receipt->SetStringField(TEXT("phase_id"), Phase.PhaseId.ToString());
    if (Donor.Id.IsValid()) Receipt->SetStringField(TEXT("donor_source_id"), Restoration.DonorSourceId);
    if (!FJsonSerializer::Serialize(Receipt, TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    {
        Error = TEXT("Could not save the ecology restoration event.");
        return false;
    }
    if (Restoration.Cause == EOGEcologyRestorationCause::Migration && !Donor.Write(Store, true, Error)) return false;
    return Destination.Write(Store, false, Error) && Store.AppendWorldEvent(Event, Error);
}

bool SettleConditionalPhase(IOGWorldStore& Store, const FOGProjectRecord& Project,
    FOGProjectPhaseRecord& Phase, const FOGProjectPhasePlan& Plan,
    const TMap<FOGContentId, FName>& PhaseStates, FString& Error)
{
    FString Unmet;
    for (const FOGContentId& Prerequisite : Plan.RequiredEarlierPhases)
    {
        if (PhaseStates.FindRef(Prerequisite) != TEXT("completed"))
        {
            Unmet = TEXT("Requires the completion of ") + Prerequisite.ToString();
            break;
        }
    }

    if (Unmet.IsEmpty() && !Plan.RequiredFacilityOrders.IsEmpty())
    {
        TArray<FOGProjectRecord> LocalOrders;
        if (!FOGProjectService(Store).ListOwnedProjects(Project.OwnerEntityId, Project.LocationId, LocalOrders, Error))
            return false;
        for (const FOGContentId& Facility : Plan.RequiredFacilityOrders)
            if (!LocalOrders.ContainsByPredicate([&](const FOGProjectRecord& Order)
                {
                    return Order.ProjectId != Project.ProjectId && Order.ProjectTypeId == Facility &&
                        Order.Status == EOGProjectStatus::Completed && Order.ResolveWorldTick <= Phase.ResolveWorldTick;
                }))
            {
                Unmet = TEXT("Requires a completed local facility order: ") + Facility.ToString();
                break;
            }
    }
    if (Unmet.IsEmpty() && !Plan.RequiredAssignmentRoles.IsEmpty())
    {
        TArray<FOGProjectAssignmentRecord> Assignments;
        if (!Store.ListProjectAssignments(Project.ProjectId, Assignments, Error)) return false;
        TSet<FOGContentId> FilledRoles;
        for (const auto& Assignment : Assignments)
        {
            if (!FOGProjectService::IsActiveAssignment(Assignment) ||
                !Plan.RequiredAssignmentRoles.Contains(Assignment.RoleId) || FilledRoles.Contains(Assignment.RoleId)) continue;
            FOGCharacterManifestationRecord Assigned;
            bool bFound = false;
            if (!Store.TryReadCharacterManifestation(Assignment.AssigneeEntityId, bFound, Assigned, Error)) return false;
            if (bFound && Assigned.OwningRulerId == Project.OwnerEntityId && Assigned.LifecycleState == TEXT("active"))
                FilledRoles.Add(Assignment.RoleId);
        }

        for (const FOGContentId& Role : Plan.RequiredAssignmentRoles)
            if (!FilledRoles.Contains(Role))
            {
                Unmet = TEXT("Requires a current Manifestation assignment for ") + Role.ToString();
                break;
            }
    }

    FOGEcologySourceState Destination, Donor;
    if (Unmet.IsEmpty() && Plan.EcologyRestoration.IsConfigured() &&
        !ReadRestorationOutcome(Store, Project, Phase, Plan, Destination, Donor, Unmet, Error)) return false;

    TMap<FOGContentId, int64> Balances;
    TArray<FOGContentId> ChangedResources;
    auto ReadBalance = [&](const FOGContentId& Id)
    {
        if (Balances.Contains(Id)) return true;
        bool bFound = false;
        int64 Balance = 0;
        if (!Store.TryReadResourceBalance(Project.OwnerEntityId, Id, bFound, Balance, Error)) return false;
        if (Balance < 0)
        {
            Error = TEXT("Project phase found an invalid saved resource balance.");
            return false;
        }
        Balances.Add(Id, bFound ? Balance : 0);
        return true;
    };
    if (Unmet.IsEmpty())
    {
        for (const auto& Minimum : Plan.MinimumBalances)
        {
            if (!ReadBalance(Minimum.ResourceId)) return false;
            if (Balances.FindRef(Minimum.ResourceId) < Minimum.Amount)
            {
                Unmet = TEXT("Minimum balance not met for ") + Minimum.ResourceId.ToString();
                break;
            }
        }
        for (const auto& Cost : Plan.Consumes)
        {
            if (!Unmet.IsEmpty()) break;
            if (!ReadBalance(Cost.ResourceId)) return false;
            int64& Balance = Balances.FindChecked(Cost.ResourceId);
            if (Balance < Cost.Amount)
                Unmet = TEXT("Insufficient resource for stage: ") + Cost.ResourceId.ToString();
            else
            {
                Balance -= Cost.Amount;
                ChangedResources.Add(Cost.ResourceId);
            }
        }
    }

    if (Unmet.IsEmpty())
    {
        for (const auto& Output : Plan.Produces)
        {
            if (!ReadBalance(Output.ResourceId)) return false;
            int64& Balance = Balances.FindChecked(Output.ResourceId);
            if (Output.Amount > MAX_int64 - Balance)
            {
                Error = TEXT("Project phase output exceeds the supported resource balance.");
                return false;
            }
            Balance += Output.Amount;
            ChangedResources.AddUnique(Output.ResourceId);
        }

        for (const FOGContentId& Resource : ChangedResources)
            if (!Store.SetResourceBalance(Project.OwnerEntityId, Resource, Balances.FindChecked(Resource), Error))
                return false;
        if (Plan.EcologyRestoration.IsConfigured() &&
            !ApplyRestoration(Store, Project, Phase, Plan.EcologyRestoration, Destination, Donor, Error)) return false;
    }

    Phase.Status = Unmet.IsEmpty() ? TEXT("completed") : Plan.bOptional ? TEXT("skipped") : TEXT("failed");
    if (Unmet.IsEmpty()) Phase.ProgressBps = 10000;
    TSharedPtr<FJsonObject> Payload;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Phase.PayloadJson), Payload) || !Payload)
    {
        Error = TEXT("Cannot record the outcome in the saved Project phase plan.");
        return false;
    }
    Payload->SetStringField(TEXT("outcome_reason"), Unmet);
    if (Unmet.IsEmpty() && Plan.EcologyRestoration.IsConfigured())
        Payload->SetStringField(TEXT("outcome_summary"), TEXT("The surveyed source has been restored."));
    Payload->SetStringField(TEXT("resolved_world_tick_exact"), LexToString(Phase.ResolveWorldTick));
    if (!FJsonSerializer::Serialize(Payload.ToSharedRef(), TJsonWriterFactory<>::Create(&Phase.PayloadJson)))
    {
        Error = TEXT("Could not save the Project phase outcome.");
        return false;
    }

    auto Receipt = MakeShared<FJsonObject>();
    Receipt->SetStringField(TEXT("phase_id"), Phase.PhaseId.ToString());
    Receipt->SetStringField(TEXT("status"), Phase.Status.ToString());
    Receipt->SetStringField(TEXT("reason"), Unmet);
    FOGWorldEvent Event;
    Event.EventId = FOGEntityId::NewId();
    Event.EventType = TEXT("project.phase_resolved");
    Event.WorldTick = Phase.ResolveWorldTick;
    Event.PrimaryEntity = Project.OwnerEntityId;
    Event.RelatedEntities.Add(Project.ProjectId);
    if (!FJsonSerializer::Serialize(Receipt, TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    {
        Error = TEXT("Could not save the Project phase receipt.");
        return false;
    }
    return Store.AppendWorldEvent(Event, Error);
}
}


bool FOGProjectService::StartProject(
    const FOGEntityId& OwnerEntityId,
    const FOGEntityId& LocationId,
    const FOGContentId& ProjectTypeId,
    const TArray<FOGProjectResourceCost>& Costs,
    int64 StartWorldTick,
    int64 ResolveWorldTick,
    const FString& PayloadJson,
    FOGEntityId& OutProjectId,
    FString& OutError)
{
    OutProjectId = FOGEntityId();
    OutError.Reset();

    if (!OwnerEntityId.IsValid() ||
        !LocationId.IsValid() ||
        !ProjectTypeId.IsValid() ||
        ResolveWorldTick < StartWorldTick)
    {
        OutError =
            TEXT("Project definition is invalid.");
        return false;
    }

    if (!Store.BeginTransaction(OutError))
    {
        return false;
    }

    for (const FOGProjectResourceCost& Cost : Costs)
    {
        if (!Cost.ResourceId.IsValid() ||
            Cost.Amount < 0)
        {
            OutError =
                TEXT("Project contains an invalid resource cost.");
            FString RollbackError;
            Store.RollbackTransaction(
                RollbackError);
            return false;
        }

        bool bKnown = false;
        int64 Balance = 0;

        if (!Store.TryReadResourceBalance(
                OwnerEntityId,
                Cost.ResourceId,
                bKnown,
                Balance,
                OutError))
        {
            FString RollbackError;
            Store.RollbackTransaction(
                RollbackError);
            return false;
        }

        if (!bKnown ||
            Balance < Cost.Amount)
        {
            OutError = FString::Printf(
                TEXT("Insufficient resource: %s"),
                *Cost.ResourceId.ToString());
            FString RollbackError;
            Store.RollbackTransaction(
                RollbackError);
            return false;
        }

        if (!Store.SetResourceBalance(
                OwnerEntityId,
                Cost.ResourceId,
                Balance - Cost.Amount,
                OutError))
        {
            FString RollbackError;
            Store.RollbackTransaction(
                RollbackError);
            return false;
        }
    }

    FOGProjectRecord Project;
    Project.ProjectId =
        FOGEntityId::NewId();
    Project.OwnerEntityId =
        OwnerEntityId;
    Project.LocationId =
        LocationId;
    Project.ProjectTypeId =
        ProjectTypeId;
    Project.Status =
        EOGProjectStatus::Active;
    Project.StartWorldTick =
        StartWorldTick;
    Project.ResolveWorldTick =
        ResolveWorldTick;
    Project.ProgressBps =
        ResolveWorldTick ==
            StartWorldTick
            ? 10000
            : 0;
    Project.PayloadJson =
        PayloadJson.IsEmpty()
            ? TEXT("{}")
            : PayloadJson;

    if (Project.ProgressBps == 10000)
    {
        Project.Status =
            EOGProjectStatus::Completed;
    }

    if (!Store.UpsertProject(
            Project,
            StartWorldTick,
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    if (!Store.CommitTransaction(
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    OutProjectId =
        Project.ProjectId;
    return true;
}

bool FOGProjectService::RefreshProject(
    const FOGEntityId& ProjectId, int64 CurrentWorldTick, FOGProjectRecord& OutProject, FString& OutError)
{
    OutProject = FOGProjectRecord();
    OutError.Reset();
    if (CurrentWorldTick < 0 || !ProjectId.IsValid())
    {
        OutError = TEXT("Project refresh requires a real order and non-negative world tick.");
        return false;
    }

    if (!Store.BeginTransaction(OutError)) return false;
    auto Rollback = [&]()
    {
        FString Ignored;
        Store.RollbackTransaction(Ignored);
        return false;
    };

    bool bFound = false;
    FOGProjectRecord Project;
    if (!Store.TryReadProject(ProjectId, bFound, Project, OutError)) return Rollback();
    if (!bFound)
    {
        OutError = TEXT("Project does not exist.");
        return Rollback();
    }
    const EOGProjectStatus PreviousStatus = Project.Status;
    const int32 PreviousProgress = Project.ProgressBps;
    if (PreviousStatus == EOGProjectStatus::Active || PreviousStatus == EOGProjectStatus::Completed)
    {
        TArray<FOGProjectPhaseRecord> Phases;
        if (!RefreshProjectPhases(ProjectId, CurrentWorldTick, Phases, OutError)) return Rollback();
        if (Phases.ContainsByPredicate([](const auto& Phase) { return Phase.Status == TEXT("failed"); }))
        {
            Project.Status = EOGProjectStatus::Failed;
        }
        else if (PreviousStatus == EOGProjectStatus::Active)
        {
            if (Project.ResolveWorldTick <= Project.StartWorldTick || CurrentWorldTick >= Project.ResolveWorldTick)
            {
                Project.ProgressBps = 10000;
                Project.Status = EOGProjectStatus::Completed;
            }
            else if (CurrentWorldTick <= Project.StartWorldTick)
                Project.ProgressBps = 0;
            else
            {
                const double Elapsed = static_cast<double>(CurrentWorldTick - Project.StartWorldTick);
                const double Duration = static_cast<double>(Project.ResolveWorldTick - Project.StartWorldTick);
                Project.ProgressBps = FMath::Clamp(FMath::FloorToInt(Elapsed / Duration * 10000.0), 0, 10000);
            }
        }
        if ((Project.Status != PreviousStatus || Project.ProgressBps != PreviousProgress) &&
            !Store.UpsertProject(Project, Project.StartWorldTick, OutError)) return Rollback();
    }
    if (!Store.CommitTransaction(OutError)) return Rollback();
    OutProject = MoveTemp(Project);
    return true;
}

bool FOGProjectService::SetProjectPhase(
    const FOGProjectPhaseRecord& Phase,
    FString& OutError)
{
    bool bFound = false;
    FOGProjectRecord Project;
    if (!Store.TryReadProject(
            Phase.ProjectId,
            bFound,
            Project,
            OutError))
    {
        return false;
    }

    if (!bFound)
    {
        OutError =
            TEXT("Project phase requires an existing Project.");
        return false;
    }

    return Store.UpsertProjectPhase(
        Phase,
        OutError);
}

bool FOGProjectService::ListOwnedProjects(const FOGEntityId& Owner, const FOGEntityId& Location,
    TArray<FOGProjectRecord>& Out, FString& Error) const
{
    Out.Reset();
    FOGWorldEventCursor Before;
    TSet<FOGEntityId> Seen;
    do
    {
        TArray<FOGWorldEvent> Events;
        FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(Owner, TEXT("foundation.strategy.project_started"), true, 64, Before, Events, Next, Error))
            return false;
        for (const FOGWorldEvent& Event : Events)
        {
            if (Event.PrimaryEntity != Owner || Event.RelatedEntities.IsEmpty()) continue;
            const FOGEntityId& Id = Event.RelatedEntities[0];
            if (!Id.IsValid() || Seen.Contains(Id)) continue;
            Seen.Add(Id);
            FOGProjectRecord Project;
            bool bFound = false;
            if (!Store.TryReadProject(Id, bFound, Project, Error)) return false;
            if (bFound && Project.OwnerEntityId == Owner && (!Location.IsValid() || Project.LocationId == Location))
                Out.Add(MoveTemp(Project));
        }
        Before = Next;
    } while (Before.EventId.IsValid());
    return true;
}

bool FOGProjectService::IsActiveAssignment(const FOGProjectAssignmentRecord& Assignment)
{
    TSharedPtr<FJsonObject> State;
    bool bAssigned = true;
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Assignment.StateJson), State) && State)
        State->TryGetBoolField(TEXT("assigned"), bAssigned);
    return bAssigned;
}

bool FOGProjectService::SetOwnedPhaseAssignment(const FOGEntityId& Owner, const FOGEntityId& ProjectId,
    const FOGContentId& Role, const FOGEntityId& Assignee, bool bAssigned, int64 Tick, FString& Error)
{
    Error.Reset();
    if (!Owner.IsValid() || !ProjectId.IsValid() || !Role.IsValid() || !Assignee.IsValid() || Tick < 0)
    {
        Error = TEXT("Project assignment requires a real order, role and Manifestation.");
        return false;
    }
    if (!Store.BeginTransaction(Error)) return false;
    auto Rollback = [&]()
    {
        FString Ignored;
        Store.RollbackTransaction(Ignored);
        return false;
    };

    bool bFound = false;
    FOGProjectRecord Project;
    if (!Store.TryReadProject(ProjectId, bFound, Project, Error)) return Rollback();
    if (!bFound || Project.OwnerEntityId != Owner || Project.Status != EOGProjectStatus::Active)
    {
        Error = TEXT("This is not an active owned Project.");
        return Rollback();
    }
    TArray<FOGTerritoryClaimRecord> Claims;
    if (!Store.ListActiveClaimsForLocation(Project.LocationId, Claims, Error)) return Rollback();
    if (!Claims.ContainsByPredicate([&](const auto& Claim) { return Claim.RulerId == Owner; }))
    {
        Error = TEXT("Effective control of the Project location is required to change its assignments.");
        return Rollback();
    }
    FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(Assignee, bFound, Copy, Error)) return Rollback();
    if (!bFound || Copy.OwningRulerId != Owner || (bAssigned && Copy.LifecycleState != TEXT("active")))
    {
        Error = TEXT("Select a real active Manifestation owned by this Ruler.");
        return Rollback();
    }

    TArray<FOGProjectPhaseRecord> Phases;
    if (!Store.ListProjectPhases(ProjectId, Phases, Error)) return Rollback();
    bool bRoleOpen = false;
    for (const FOGProjectPhaseRecord& Phase : Phases)
    {
        if (Tick >= Phase.ResolveWorldTick || (Phase.Status != TEXT("planned") && Phase.Status != TEXT("active"))) continue;
        FOGProjectPhasePlan Plan;
        if (!FOGProjectPhasePlan::ReadFrom(Phase.PayloadJson, Plan, Error)) return Rollback();
        if (Plan.RequiredAssignmentRoles.Contains(Role)) { bRoleOpen = true; break; }
    }
    if (!bRoleOpen)
    {
        Error = TEXT("This role has no outstanding stage on this order.");
        return Rollback();
    }

    TArray<FOGProjectAssignmentRecord> Assignments;
    if (!Store.ListProjectAssignments(ProjectId, Assignments, Error)) return Rollback();
    const auto* Previous = Assignments.FindByPredicate([&](const auto& Entry)
        { return Entry.RoleId == Role && Entry.AssigneeEntityId == Assignee; });
    if ((!Previous && !bAssigned) || (Previous && IsActiveAssignment(*Previous) == bAssigned))
    {
        if (!Store.CommitTransaction(Error)) return Rollback();
        return true;
    }

    auto State = MakeShared<FJsonObject>();
    if (Previous && (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Previous->StateJson), State) || !State))
    {
        Error = TEXT("The prior Project assignment state cannot be edited safely.");
        return Rollback();
    }
    State->SetBoolField(TEXT("assigned"), bAssigned);
    FOGProjectAssignmentRecord Assignment;
    Assignment.ProjectId = ProjectId;
    Assignment.AssigneeEntityId = Assignee;
    Assignment.RoleId = Role;
    if (!FJsonSerializer::Serialize(State.ToSharedRef(), TJsonWriterFactory<>::Create(&Assignment.StateJson)))
    {
        Error = TEXT("Could not save the selected Project assignment.");
        return Rollback();
    }
    if (!AssignProjectRole(Assignment, Error) || !Store.CommitTransaction(Error)) return Rollback();
    return true;
}

bool FOGProjectService::AssignProjectRole(
    const FOGProjectAssignmentRecord& Assignment,
    FString& OutError)
{
    bool bFound = false;
    FOGProjectRecord Project;
    if (!Store.TryReadProject(
            Assignment.ProjectId,
            bFound,
            Project,
            OutError))
    {
        return false;
    }

    if (!bFound)
    {
        OutError =
            TEXT("Project assignment requires an existing Project.");
        return false;
    }

    return Store.UpsertProjectAssignment(
        Assignment,
        OutError);
}

bool FOGProjectService::RefreshProjectPhases(
    const FOGEntityId& ProjectId, int64 CurrentWorldTick,
    TArray<FOGProjectPhaseRecord>& OutPhases, FString& OutError)
{
    OutPhases.Reset();
    OutError.Reset();
    if (!ProjectId.IsValid() || CurrentWorldTick < 0)
    {
        OutError = TEXT("Project phase refresh request is invalid.");
        return false;
    }

    if (!Store.BeginTransaction(OutError)) return false;
    auto Rollback = [&]()
    {
        FString Ignored;
        Store.RollbackTransaction(Ignored);
        OutPhases.Reset();
        return false;
    };
    bool bFound = false;
    FOGProjectRecord Project;
    if (!Store.TryReadProject(ProjectId, bFound, Project, OutError)) return Rollback();
    if (!bFound)
    {
        OutError = TEXT("Project phase owner is no longer available.");
        return Rollback();
    }
    if (!Store.ListProjectPhases(ProjectId, OutPhases, OutError)) return Rollback();

    if (Project.Status == EOGProjectStatus::Active || Project.Status == EOGProjectStatus::Completed)
    {
        TMap<FOGContentId, FName> States;
        TArray<int32> Order;
        for (int32 Index = 0; Index < OutPhases.Num(); ++Index)
        {
            Order.Add(Index);
            States.Add(OutPhases[Index].PhaseId, OutPhases[Index].Status);
        }
        Order.Sort([&](int32 A, int32 B)
        {
            const auto& Left = OutPhases[A];
            const auto& Right = OutPhases[B];
            if (Left.ResolveWorldTick != Right.ResolveWorldTick) return Left.ResolveWorldTick < Right.ResolveWorldTick;
            if (Left.Sequence != Right.Sequence) return Left.Sequence < Right.Sequence;
            return Left.PhaseId.ToString() < Right.PhaseId.ToString();
        });

        bool bStopped = OutPhases.ContainsByPredicate([](const auto& Phase) { return Phase.Status == TEXT("failed"); });
        for (int32 Index : Order)
        {
            FOGProjectPhaseRecord& Phase = OutPhases[Index];
            if (Phase.Status != TEXT("active") && Phase.Status != TEXT("planned")) continue;
            const FName Before = Phase.Status;
            const int32 BeforeProgress = Phase.ProgressBps;
            if (bStopped)
            {
                Phase.Status = TEXT("cancelled");
            }
            else if (CurrentWorldTick < Phase.StartWorldTick)
            {
                Phase.ProgressBps = 0;
                Phase.Status = TEXT("planned");
            }
            else if (CurrentWorldTick >= Phase.ResolveWorldTick)
            {
                FOGProjectPhasePlan Plan;
                if (!FOGProjectPhasePlan::ReadFrom(Phase.PayloadJson, Plan, OutError)) return Rollback();
                if (Plan.IsConfigured())
                {
                    if (!SettleConditionalPhase(Store, Project, Phase, Plan, States, OutError)) return Rollback();
                    bStopped = Phase.Status == TEXT("failed");
                }
                else
                {
                    Phase.Status = TEXT("completed");
                    Phase.ProgressBps = 10000;
                }
            }
            else
            {
                const double Elapsed = static_cast<double>(CurrentWorldTick - Phase.StartWorldTick);
                const double Duration = static_cast<double>(Phase.ResolveWorldTick - Phase.StartWorldTick);
                Phase.ProgressBps = FMath::Clamp(FMath::FloorToInt(Elapsed / Duration * 10000.0), 0, 10000);
                Phase.Status = TEXT("active");
            }
            States[Phase.PhaseId] = Phase.Status;
            if ((Phase.Status != Before || Phase.ProgressBps != BeforeProgress) &&
                !Store.UpsertProjectPhase(Phase, OutError)) return Rollback();
        }
    }

    if (!Store.CommitTransaction(OutError)) return Rollback();
    return true;
}
