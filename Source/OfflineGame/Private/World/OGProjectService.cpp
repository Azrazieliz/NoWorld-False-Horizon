#include "World/OGProjectService.h"

#include "Dom/JsonObject.h"
#include "Events/OGWorldEvent.h"
#include "Math/OGCheckedTimeProjection.h"
#include "Misc/LexFromString.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGProjectPhasePlan.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGEcologySourceState.h"
#include "World/OGTerritoryControlService.h"

namespace
{
bool ProjectProgressAt(int64 Start, int64 Due, int64 Tick, int32& OutProgressBps, FString& Error)
{
    // Match floor(elapsed / duration * 10000), without rounding a tick
    // before an exact milestone up to the milestone itself.
    std::uint64_t ExactBps = 0;
    if (Start < 0 || Tick < Start || Tick >= Due ||
        !OGCheckedTimeProjection::TryMulDiv(static_cast<std::uint64_t>(Tick - Start),
            10000, static_cast<std::uint64_t>(Due - Start), ExactBps))
    {
        Error = TEXT("Cannot project exact progress for this saved Project interval.");
        return false;
    }
    OutProgressBps = static_cast<int32>(ExactBps);
    return true;
}

bool ControlsEcologyLocation(IOGWorldStore& Store, const FOGEntityId& Ruler,
    const FOGEntityId& Location, int64 Tick, bool& bControlled, FString& Error)
{
    return FOGTerritoryControlService(Store).HasSecuredControlAtLocation(
        Location, Ruler, FOGEntityId(), Tick, bControlled, Error);
}

bool ReadRestorationOutcome(IOGWorldStore& Store, const FOGProjectRecord& Project, const FOGProjectPhaseRecord& Phase,
    const FOGProjectPhasePlan& Plan, FOGEcologySourceState& Destination, FOGEcologySourceState& Donor,
    FString& Unmet, FString& Error)
{
    const auto& Restoration = Plan.EcologyRestoration;
    bool bKnown = false;
    if (!Destination.Read(Store, Restoration.DestinationSourceId, Error) ||
        !Destination.RequirePopulationStateAt(Phase.ResolveWorldTick, Error) ||
        !Destination.IsKnownTo(Store, Project.OwnerEntityId, Phase.ResolveWorldTick, bKnown, Error)) return false;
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
        Error = TEXT("Project restoration cannot settle without the installed original ecology rule and exact source binding.");
        return false;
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
        !Donor.RequirePopulationStateAt(Phase.ResolveWorldTick, Error) ||
        !Donor.IsKnownTo(Store, Project.OwnerEntityId, Phase.ResolveWorldTick, bKnown, Error)) return false;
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
    if (Restoration.Cause == EOGEcologyRestorationCause::Migration && !Donor.Write(Store, true, Phase.ResolveWorldTick, Error)) return false;
    return Destination.Write(Store, false, Phase.ResolveWorldTick, Error) && Store.AppendWorldEvent(Event, Error);
}

// The last actual change is persisted as an exact decimal tick. Legacy rows
// without this evidence remain valid for old roles, but cannot prove training.
bool ReadAssignmentChangeTick(const FJsonObject& State, bool& bFound, int64& Tick)
{
    bFound = State.HasField(TEXT("assignment_changed_world_tick_exact"));
    Tick = 0;
    if (!bFound) return true;
    FString Exact;
    return State.TryGetStringField(TEXT("assignment_changed_world_tick_exact"), Exact) &&
        LexTryParseString(Tick, *Exact) && Tick >= 0 && Exact == LexToString(Tick);
}

bool ReadProjectPhysicalAssignee(IOGWorldStore& Store, const FOGEntityId& Assignee,
    bool& bMatches, FString& Error)
{
    bMatches = false;
    bool bFound = false;
    FName Kind;
    FString State;
    int64 Revision = 0;
    if (!Store.TryReadEntity(Assignee, bFound, Kind, State, Revision, Error)) return false;
    bMatches = bFound && Kind == TEXT("character_manifestation");
    return true;
}

bool ReadProjectAssigneeAtDeadline(IOGWorldStore& Store, const FOGCharacterManifestationRecord& Copy,
    int64 Deadline, TOptional<bool>& OutLive, FString& Error)
{
    OutLive.Reset();
    if (Copy.IsLiveLifecycle())
    { OutLive = true; return true; }
    if (Copy.LifecycleState != TEXT("converged"))
    { OutLive = false; return true; }

    // Convergence is the dated terminal writer: the authoritative source
    // link is published with its result in the same World transaction.
    TArray<FOGCharacterConvergenceRecord> Convergences;
    if (!Store.ListCharacterConvergencesByIdentity(Copy.IdentityId, Convergences, Error)) return false;
    TOptional<int64> RetiredAt;
    for (const FOGCharacterConvergenceRecord& Convergence : Convergences)
    {
        TArray<FOGCharacterConvergenceSourceRecord> Sources;
        if (!Store.ListCharacterConvergenceSources(Convergence.ConvergenceId, Sources, Error)) return false;
        if (!Sources.ContainsByPredicate([&](const auto& Source)
            {
                return Source.ConvergenceId == Convergence.ConvergenceId &&
                    Source.SourceManifestationId == Copy.ManifestationId;
            })) continue;
        if (RetiredAt.IsSet() || Convergence.IdentityId != Copy.IdentityId ||
            Convergence.ResultManifestationId == Copy.ManifestationId ||
            !(Convergence.WorldTick >= Copy.AcquisitionWorldTick))
        { Error = TEXT("The Project assignee has inconsistent canonical Convergence history."); return false; }
        RetiredAt = Convergence.WorldTick;
    }
    if (RetiredAt.IsSet() && RetiredAt.GetValue() <= Deadline)
        OutLive = false;
    // A later terminal state cannot prove the earlier deadline. An undated
    // legacy tombstone also cannot supply a known earlier negative result.
    return true;
}

bool ReadTrainingLearners(IOGWorldStore& Store, const FOGProjectRecord& Project,
    const FOGProjectPhaseRecord& Phase, const FOGProjectTrainingPlan& Training,
    TArray<FOGEntityId>& Learners, FString& Unmet, FString& Error)
{
    TArray<FOGProjectAssignmentRecord> Assignments;
    if (!Store.ListProjectAssignments(Project.ProjectId, Assignments, Error)) return false;
    for (const auto& Assignment : Assignments)
    {
        if (Assignment.RoleId != Training.LearnerRoleId ||
            !FOGProjectService::IsActiveAssignment(Assignment)) continue;
        FOGCharacterManifestationRecord Learner;
        bool bFound = false;
        if (!Store.TryReadCharacterManifestation(Assignment.AssigneeEntityId, bFound, Learner, Error)) return false;
        if (!bFound || Learner.ManifestationId != Assignment.AssigneeEntityId ||
            Learner.OwningRulerId != Project.OwnerEntityId) continue;
        bool bPhysical = false;
        if (!ReadProjectPhysicalAssignee(Store, Assignment.AssigneeEntityId, bPhysical, Error)) return false;
        if (!bPhysical) continue;
        TOptional<bool> LiveAtDeadline;
        if (!ReadProjectAssigneeAtDeadline(Store, Learner, Phase.ResolveWorldTick, LiveAtDeadline, Error)) return false;
        if (!LiveAtDeadline.IsSet())
        { Error = TEXT("Training cannot infer the learner's state before a later or unproved retirement."); return false; }
        if (!LiveAtDeadline.GetValue()) continue;
        TSharedPtr<FJsonObject> State;
        bool bAssigned = false, bHasTick = false;
        int64 Tick = 0;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Assignment.StateJson), State) || !State ||
            !State->TryGetBoolField(TEXT("assigned"), bAssigned) || !bAssigned ||
            !ReadAssignmentChangeTick(*State, bHasTick, Tick) || !bHasTick ||
            Tick < Project.StartWorldTick || Tick >= Phase.ResolveWorldTick ||
            Learner.AcquisitionWorldTick < 0 || Learner.AcquisitionWorldTick > Tick ||
            Phase.ResolveWorldTick - FMath::Max(Tick, Phase.StartWorldTick) < Training.MinimumAssignmentWorldTicks)
        {
            Unmet = TEXT("Training requires a learner with a proven, sufficiently long assignment before its deadline.");
            return true;
        }
        TArray<FOGEntitySkillRecord> Skills;
        if (!Store.ListEntitySkills(Learner.ManifestationId, Skills, Error)) return false;
        for (const auto& Required : Training.RequiredLearnerSkills)
        {
            const auto* Skill = Skills.FindByPredicate([&](const auto& Row)
                { return Row.OwnerEntityId == Learner.ManifestationId && Row.SkillId == Required; });
            bool bQualified = false;
            if (Skill && !FOGCharacterProgressionService(Store).ReadSkillStateAt(
                    *Skill, TEXT("learned"), Phase.ResolveWorldTick, bQualified, Error)) return false;
            if (!bQualified)
            {
                Unmet = TEXT("A learner lacks the authored prerequisite technique: ") + Required.ToString();
                return true;
            }
        }
        if (Skills.ContainsByPredicate([&](const auto& Skill)
            { return Skill.SkillId == Training.SkillId && Skill.LearnedWorldTick > Phase.ResolveWorldTick; }))
        {
            Error = TEXT("Training cannot establish retroactive learning after a later canonical acquisition.");
            return false;
        }
        Learners.AddUnique(Learner.ManifestationId);
    }
    if (Learners.IsEmpty()) Unmet = TEXT("Training requires a current, owned learner assignment.");
    return true;
}

bool ApplyTraining(IOGWorldStore& Store, const FOGProjectRecord& Project,
    const FOGProjectPhaseRecord& Phase, const FOGProjectTrainingPlan& Training,
    const TArray<FOGEntityId>& Learners, FString& Error)
{
    for (const auto& Learner : Learners)
    {
        TArray<FOGEntitySkillRecord> Skills;
        if (!Store.ListEntitySkills(Learner, Skills, Error)) return false;
        const auto* Existing = Skills.FindByPredicate([&](const auto& Skill)
            { return Skill.SkillId == Training.SkillId; });
        FOGEntitySkillRecord Skill = Existing ? *Existing : FOGEntitySkillRecord();
        Skill.OwnerEntityId = Learner;
        Skill.SkillId = Training.SkillId;
        if (!Existing) Skill.LearnedWorldTick = Phase.ResolveWorldTick;
        FOGSkillProvenanceRecord Source;
        Source.OwnerEntityId = Learner;
        Source.SkillId = Training.SkillId;
        Source.SourceKind = TEXT("training");
        Source.SourceContentOrEntityId = Project.ProjectId.ToString() + TEXT("/") + Phase.PhaseId.ToString();
        Source.SourceWorldTick = Phase.ResolveWorldTick;
        // An existing learned, integrated, sealed or lost technique is never
        // restored or reset merely because this training source is recorded.
        if (!FOGCharacterProgressionService(Store).LearnSkill(Skill, {Source}, Error)) return false;
    }
    return true;
}

bool ProjectPhaseFinishedBy(const FOGProjectPhaseRecord& Work, const FOGEntityId& ProjectId, int64 Cutoff)
{
    if (Work.ProjectId != ProjectId || Work.ResolveWorldTick > Cutoff) return false;
    if (Work.Status == TEXT("completed") && Work.ProgressBps == 10000) return true;
    if (Work.Status != TEXT("skipped")) return false;
    FOGProjectPhasePlan WorkPlan;
    FString PlanError;
    return FOGProjectPhasePlan::ReadFrom(Work.PayloadJson, WorkPlan, PlanError) && WorkPlan.bOptional;
}

bool HasProjectCompletionReceipt(IOGWorldStore& Store, const FOGProjectRecord& Project, bool& bFound, FString& Error)
{
    bFound = false;
    const FName Completed(TEXT("foundation.strategy.project_refreshed"));
    FOGWorldEventCursor Cursor;
    do
    {
        TArray<FOGWorldEvent> Events;
        FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(Project.ProjectId, Completed, true, 64, Cursor, Events, Next, Error))
            return false;
        for (const auto& Event : Events)
        {
            if (Event.WorldTick < Project.ResolveWorldTick) return true;
            if (!Event.EventId.IsValid() || Event.EventType != Completed ||
                Event.PrimaryEntity != Project.OwnerEntityId || Event.WorldTick != Project.ResolveWorldTick ||
                Event.RelatedEntities.Num() != 1 || Event.RelatedEntities[0] != Project.ProjectId) continue;
            TSharedPtr<FJsonObject> Receipt;
            const TSharedPtr<FJsonObject>* Outcome = nullptr;
            FString Action, Subject, Due;
            double Progress = 0;
            if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson), Receipt) && Receipt &&
                Receipt->TryGetStringField(TEXT("action"), Action) && Action == Completed.ToString() &&
                Receipt->TryGetStringField(TEXT("subject_id"), Subject) && Subject == Project.ProjectId.ToString() &&
                Receipt->TryGetObjectField(TEXT("outcome"), Outcome) && Outcome && Outcome->IsValid() &&
                (*Outcome)->TryGetNumberField(TEXT("progress_bps"), Progress) && Progress == 10000.0 &&
                (*Outcome)->TryGetStringField(TEXT("project_completed_at_due_tick_exact"), Due) &&
                Due == LexToString(Project.ResolveWorldTick))
            {
                bFound = true;
                return true;
            }
        }
        if (Cursor.EventId.IsValid() && Next.EventId.IsValid() &&
            (Next.WorldTick > Cursor.WorldTick ||
             (Next.WorldTick == Cursor.WorldTick && Next.EventId.ToString() >= Cursor.EventId.ToString())))
        {
            Error = TEXT("Project completion receipt history did not advance.");
            return false;
        }
        Cursor = Next;
    } while (Cursor.EventId.IsValid());
    return true;
}

bool VerifyProjectPhaseReceipt(IOGWorldStore& Store, const FOGProjectRecord& Project,
    const FOGProjectPhaseRecord& Phase, FString& Error)
{
    if (Phase.PayloadJson.TrimStartAndEnd().IsEmpty()) return true; // Legacy omitted metadata.
    TSharedPtr<FJsonObject> State;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Phase.PayloadJson), State) || !State)
    {
        Error = TEXT("Persisted Project phase outcome is not readable.");
        return false;
    }
    const TCHAR* ReceiptField = TEXT("phase_receipt_event_id");
    // Previously shipped phase records had no back-reference. Do not invent
    // old events; enforce the link whenever the settled phase records one.
    if (!State->HasField(ReceiptField)) return true;
    FGuid Guid;
    FString Id;
    if (State->TryGetStringField(ReceiptField, Id) &&
        FGuid::ParseExact(Id, EGuidFormats::DigitsWithHyphens, Guid) && Guid.IsValid())
    {
        bool bFound = false;
        FOGWorldEvent Event;
        if (!Store.TryReadWorldEvent(FOGEntityId(Guid), bFound, Event, Error)) return false;
        TSharedPtr<FJsonObject> Evidence;
        FString PhaseId, Status;
        if (bFound && Event.EventId == FOGEntityId(Guid) && Event.EventType == TEXT("project.phase_resolved") &&
            Event.WorldTick == Phase.ResolveWorldTick && Event.PrimaryEntity == Project.OwnerEntityId &&
            Event.RelatedEntities.Contains(Project.ProjectId) &&
            FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson), Evidence) && Evidence &&
            Evidence->TryGetStringField(TEXT("phase_id"), PhaseId) && PhaseId == Phase.PhaseId.ToString() &&
            Evidence->TryGetStringField(TEXT("status"), Status) && FName(*Status) == Phase.Status)
            return true;
    }
    Error = TEXT("Project phase outcome does not match its saved canonical receipt.");
    return false;
}

bool AppendProjectPhaseReceipt(IOGWorldStore& Store, const FOGProjectRecord& Project,
    FOGProjectPhaseRecord& Phase, const FString& Unmet, const FOGContentId& TrainingSkillId,
    const TArray<FOGEntityId>& Learners, FOGEntityId& OutReceiptId, FString& Error)
{
    auto Receipt = MakeShared<FJsonObject>();
    Receipt->SetStringField(TEXT("phase_id"), Phase.PhaseId.ToString());
    Receipt->SetStringField(TEXT("status"), Phase.Status.ToString());
    Receipt->SetStringField(TEXT("reason"), Unmet);
    if (TrainingSkillId.IsValid())
    {
        Receipt->SetStringField(TEXT("training_skill_id"), TrainingSkillId.ToString());
        TArray<TSharedPtr<FJsonValue>> Rows;
        for (const auto& Learner : Learners) Rows.Add(MakeShared<FJsonValueString>(Learner.ToString()));
        Receipt->SetArrayField(TEXT("training_learners"), MoveTemp(Rows));
    }
    FOGWorldEvent Event;
    Event.EventId = FOGEntityId::NewId();
    Event.EventType = TEXT("project.phase_resolved");
    Event.WorldTick = Phase.ResolveWorldTick;
    Event.PrimaryEntity = Project.OwnerEntityId;
    Event.RelatedEntities.Add(Project.ProjectId);
    if (TrainingSkillId.IsValid())
        for (const auto& Learner : Learners) Event.RelatedEntities.AddUnique(Learner);
    if (!FJsonSerializer::Serialize(Receipt, TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    {
        Error = TEXT("Could not save the Project phase receipt.");
        return false;
    }
    TSharedPtr<FJsonObject> State;
    if (Phase.PayloadJson.TrimStartAndEnd().IsEmpty()) State = MakeShared<FJsonObject>();
    else if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Phase.PayloadJson), State) || !State)
    {
        Error = TEXT("Cannot link receipt to unreadable Project phase state.");
        return false;
    }
    State->SetStringField(TEXT("phase_receipt_event_id"), Event.EventId.ToString());
    Phase.PayloadJson.Reset();
    if (!FJsonSerializer::Serialize(State.ToSharedRef(), TJsonWriterFactory<>::Create(&Phase.PayloadJson)))
    {
        Error = TEXT("Could not save the Project phase receipt link.");
        return false;
    }
    if (!Store.AppendWorldEvent(Event, Error)) return false;
    OutReceiptId = Event.EventId;
    return true;
}

bool SettleConditionalPhase(IOGWorldStore& Store, const FOGProjectRecord& Project,
    FOGProjectPhaseRecord& Phase, const FOGProjectPhasePlan& Plan,
    const TArray<FOGProjectPhaseRecord>& Phases, const TMap<FOGContentId, int32>& PhaseIndices,
    FOGEntityId& OutReceiptId, FString& Error)
{
    FString Unmet;
    for (const FOGContentId& Prerequisite : Plan.RequiredEarlierPhases)
    {
        const int32* Index = PhaseIndices.Find(Prerequisite);
        const auto* Earlier = Index && Phases.IsValidIndex(*Index) ? &Phases[*Index] : nullptr;
        // The persisted prerequisite must still match the issuance contract:
        // earlier authored sequence, due by this phase (including same-tick order).
        if (!Earlier || Earlier->Status != TEXT("completed") || Earlier->ProgressBps != 10000 || Earlier->ProjectId != Project.ProjectId ||
            Earlier->Sequence >= Phase.Sequence || Earlier->ResolveWorldTick > Phase.ResolveWorldTick)
        {
            Unmet = TEXT("Requires the completion of ") + Prerequisite.ToString();
            break;
        }
        if (!VerifyProjectPhaseReceipt(Store, Project, *Earlier, Error)) return false;
    }

    if (Unmet.IsEmpty() && !Plan.RequiredFacilityOrders.IsEmpty())
    {
        // Old completion at this location is not present authority over
        // a worksite that may have been captured or become contested.
        bool bSecured = false;
        if (!FOGTerritoryControlService(Store).HasSecuredControlAtLocation(
                Project.LocationId, Project.OwnerEntityId, FOGEntityId(), Phase.ResolveWorldTick,
                bSecured, Error)) return false;
        if (!bSecured)
            Unmet = TEXT("The Project location no longer has secured control for local facility work.");
        TArray<FOGProjectRecord> LocalOrders;
        TSet<FOGEntityId> RequiresCompletionEvidence;
        if (bSecured &&
            !FOGProjectService(Store).ListOwnedProjects(Project.OwnerEntityId, Project.LocationId, LocalOrders, Error,
                FOGEntityId(), &RequiresCompletionEvidence))
            return false;
        for (const FOGContentId& Facility : Plan.RequiredFacilityOrders)
        {
            if (!Unmet.IsEmpty()) break;
            bool bProven = false;
            bool bMissingCompletionEvidence = false;
            for (const FOGProjectRecord& Order : LocalOrders)
            {
                if (Order.ProjectId == Project.ProjectId || Order.ProjectTypeId != Facility ||
                    Order.Status != EOGProjectStatus::Completed || Order.ProgressBps != 10000 ||
                    Order.ResolveWorldTick > Phase.ResolveWorldTick) continue;

                // Parent completion alone can be reached by its generic
                // clock while later authored work is still planned. Prove
                // the actual joined work before granting dependent production.
                TArray<FOGProjectPhaseRecord> FacilityPhases;
                if (!Store.ListProjectPhases(Order.ProjectId, FacilityPhases, Error)) return false;
                bProven = true;
                for (const FOGProjectPhaseRecord& Work : FacilityPhases)
                {
                    if (!ProjectPhaseFinishedBy(Work, Order.ProjectId, Phase.ResolveWorldTick))
                    {
                        bProven = false;
                        break;
                    }
                    if (!VerifyProjectPhaseReceipt(Store, Order, Work, Error)) return false;
                }
                // Zero-duration work was completed by the genuine issued
                // start, with any immediate phases still proved above.
                if (bProven && RequiresCompletionEvidence.Contains(Order.ProjectId) &&
                    Order.StartWorldTick != Order.ResolveWorldTick)
                {
                    if (!HasProjectCompletionReceipt(Store, Order, bProven, Error)) return false;
                    bMissingCompletionEvidence |= !bProven;
                }
                if (bProven) break;
            }
            if (!bProven && bMissingCompletionEvidence)
            {
                Error = TEXT("A completed facility cannot support production without its actual completion receipt.");
                return false;
            }
            if (!bProven)
            {
                Unmet = TEXT("Requires a completed local facility order: ") + Facility.ToString();
                break;
            }
        }
    }
    if (Unmet.IsEmpty() && !Plan.RequiredAssignmentRoles.IsEmpty())
    {
        TArray<FOGProjectAssignmentRecord> Assignments;
        if (!Store.ListProjectAssignments(Project.ProjectId, Assignments, Error)) return false;
        TSet<FOGContentId> FilledRoles, UnknownRoles;
        for (const auto& Assignment : Assignments)
        {
            if (!Plan.RequiredAssignmentRoles.Contains(Assignment.RoleId) || FilledRoles.Contains(Assignment.RoleId))
                continue;
            TSharedPtr<FJsonObject> State;
            bool bAssigned = true, bHasAssignmentTick = false;
            int64 AssignmentTick = 0;
            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Assignment.StateJson), State) || !State ||
                (State->HasField(TEXT("assigned")) && !State->TryGetBoolField(TEXT("assigned"), bAssigned)) ||
                !bAssigned || !ReadAssignmentChangeTick(*State, bHasAssignmentTick, AssignmentTick))
                continue;
            // Keep legitimate legacy undated roles, but a new dated row cannot
            // claim an assignment earlier than its own persisted evidence.
            if (bHasAssignmentTick &&
                (AssignmentTick < Project.StartWorldTick || AssignmentTick >= Phase.ResolveWorldTick))
                continue;
            FOGCharacterManifestationRecord Assigned;
            bool bFound = false;
            if (!Store.TryReadCharacterManifestation(Assignment.AssigneeEntityId, bFound, Assigned, Error)) return false;
            if (bFound && Assigned.ManifestationId == Assignment.AssigneeEntityId &&
                Assigned.OwningRulerId == Project.OwnerEntityId &&
                Assigned.AcquisitionWorldTick >= 0 &&
                Assigned.AcquisitionWorldTick <= (bHasAssignmentTick ? AssignmentTick : Phase.ResolveWorldTick))
            {
                bool bPhysical = false;
                if (!ReadProjectPhysicalAssignee(Store, Assignment.AssigneeEntityId, bPhysical, Error)) return false;
                if (!bPhysical) continue;
                TOptional<bool> LiveAtDeadline;
                if (!ReadProjectAssigneeAtDeadline(Store, Assigned, Phase.ResolveWorldTick, LiveAtDeadline, Error)) return false;
                if (!LiveAtDeadline.IsSet()) UnknownRoles.Add(Assignment.RoleId);
                else if (LiveAtDeadline.GetValue()) FilledRoles.Add(Assignment.RoleId);
            }
        }

        bool bUnprovedRole = false;
        for (const FOGContentId& Role : Plan.RequiredAssignmentRoles)
            if (!FilledRoles.Contains(Role))
            {
                if (UnknownRoles.Contains(Role)) { bUnprovedRole = true; continue; }
                Unmet = TEXT("Requires a current Manifestation assignment for ") + Role.ToString();
                break;
            }
        if (Unmet.IsEmpty() && bUnprovedRole)
        { Error = TEXT("Project cannot infer a required assignee's state before a later or unproved retirement."); return false; }
    }

    FOGEcologySourceState Destination, Donor;
    if (Unmet.IsEmpty() && Plan.EcologyRestoration.IsConfigured() &&
        !ReadRestorationOutcome(Store, Project, Phase, Plan, Destination, Donor, Unmet, Error)) return false;

    TArray<FOGEntityId> Learners;
    if (Unmet.IsEmpty() && Plan.Training.IsConfigured() &&
        !ReadTrainingLearners(Store, Project, Phase, Plan.Training, Learners, Unmet, Error)) return false;

    TMap<FOGContentId, int64> Balances;
    TArray<FOGContentId> ChangedResources;
    auto ReadBalance = [&](const FOGContentId& Id)
    {
        if (Balances.Contains(Id)) return true;
        bool bFound = false;
        int64 Balance = 0;
        if (!Store.TryReadResourceBalance(Project.OwnerEntityId, Id, bFound, Balance, Error, Phase.ResolveWorldTick)) return false;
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
            if (!Store.SetResourceBalance(Project.OwnerEntityId, Resource, Balances.FindChecked(Resource), Error, Phase.ResolveWorldTick))
                return false;
        if (Plan.EcologyRestoration.IsConfigured() &&
            !ApplyRestoration(Store, Project, Phase, Plan.EcologyRestoration, Destination, Donor, Error)) return false;
        if (Plan.Training.IsConfigured() && !ApplyTraining(Store, Project, Phase, Plan.Training, Learners, Error)) return false;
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
    if (Unmet.IsEmpty() && Plan.Training.IsConfigured())
        Payload->SetStringField(TEXT("outcome_summary"), TEXT("Training recorded for the assigned learners: ") + Plan.Training.SkillId.ToString());
    Payload->SetStringField(TEXT("resolved_world_tick_exact"), LexToString(Phase.ResolveWorldTick));
    if (!FJsonSerializer::Serialize(Payload.ToSharedRef(), TJsonWriterFactory<>::Create(&Phase.PayloadJson)))
    {
        Error = TEXT("Could not save the Project phase outcome.");
        return false;
    }

    const FOGContentId TrainingSkillId = Unmet.IsEmpty() ? Plan.Training.SkillId : FOGContentId();
    return AppendProjectPhaseReceipt(Store, Project, Phase, Unmet, TrainingSkillId, Learners, OutReceiptId, Error);
}
}


int32 FOGProjectService::ObservedPendingProgress(int64 Start, int64 Due, int64 Tick, int32 StoredBps)
{
    if (Tick < Start) return 0;
    if (Tick >= Due) return StoredBps; // Only the owning timer can settle.
    int32 Progress = StoredBps;
    FString Error;
    return ProjectProgressAt(Start, Due, Tick, Progress, Error) ? Progress : StoredBps;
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
                OutError, StartWorldTick))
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
                OutError, StartWorldTick))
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
    const FOGEntityId& ProjectId, int64 CurrentWorldTick, FOGProjectRecord& OutProject, FString& OutError,
    TArray<FOGEntityId>* OutPhaseReceipts)
{
    return RefreshProjectInternal(ProjectId, CurrentWorldTick, OutProject, OutError, OutPhaseReceipts, false);
}

bool FOGProjectService::RefreshProjectInternal(const FOGEntityId& ProjectId, int64 CurrentWorldTick,
    FOGProjectRecord& OutProject, FString& OutError, TArray<FOGEntityId>* OutPhaseReceipts, bool bOwnsExecution)
{
    OutProject = FOGProjectRecord();
    if (OutPhaseReceipts) OutPhaseReceipts->Reset();
    TArray<FOGEntityId> PhaseReceipts;
    OutError.Reset();
    if (CurrentWorldTick < 0 || !ProjectId.IsValid())
    {
        OutError = TEXT("Project refresh requires a real order and non-negative world tick.");
        return false;
    }

    if (bOwnsExecution && !Store.IsWriteTransactionActive())
    { OutError = TEXT("Owned Project execution requires its originating World transaction."); return false; }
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
    bool bRequired = false;
    if (!bOwnsExecution && !Store.RequiresOwnedProjectExecution(Project, bRequired, OutError)) return Rollback();
    if (bRequired)
    {
        OutError = TEXT("Installed Project execution belongs to its original issue or canonical deadline.");
        return Rollback();
    }
    const EOGProjectStatus PreviousStatus = Project.Status;
    const int32 PreviousProgress = Project.ProgressBps;
    if (PreviousStatus == EOGProjectStatus::Active || PreviousStatus == EOGProjectStatus::Completed)
    {
        TArray<FOGProjectPhaseRecord> Phases;
        if (!RefreshProjectPhasesInternal(ProjectId, CurrentWorldTick, Phases, OutError, &PhaseReceipts, bOwnsExecution)) return Rollback();
        if (Phases.ContainsByPredicate([](const auto& Phase) { return Phase.Status == TEXT("failed"); }))
        {
            Project.Status = EOGProjectStatus::Failed;
        }
        else if (PreviousStatus == EOGProjectStatus::Active)
        {
            if (Project.ResolveWorldTick <= Project.StartWorldTick || CurrentWorldTick >= Project.ResolveWorldTick)
            {
                const bool bFinishedWork = !Phases.ContainsByPredicate([&](const auto& Phase)
                    { return !ProjectPhaseFinishedBy(Phase, ProjectId, CurrentWorldTick); });
                if (bFinishedWork)
                {
                    Project.ProgressBps = 10000;
                    Project.Status = EOGProjectStatus::Completed;
                }
            }
            else if (CurrentWorldTick <= Project.StartWorldTick)
                Project.ProgressBps = 0;
            else
            {
                if (!ProjectProgressAt(Project.StartWorldTick, Project.ResolveWorldTick, CurrentWorldTick,
                        Project.ProgressBps, OutError)) return Rollback();
            }
        }
        const FOGProjectWriteAuthority Authority;
        if ((Project.Status != PreviousStatus || Project.ProgressBps != PreviousProgress) &&
            !Store.UpsertProject(Project, Project.StartWorldTick, OutError,
                bOwnsExecution ? &Authority : nullptr)) return Rollback();
    }
    if (!Store.CommitTransaction(OutError)) return Rollback();
    OutProject = MoveTemp(Project);
    if (OutPhaseReceipts) *OutPhaseReceipts = MoveTemp(PhaseReceipts);
    return true;
}

bool FOGProjectService::SetProjectPhase(
    const FOGProjectPhaseRecord& Phase,
    FString& OutError)
{
    return SetProjectPhaseInternal(Phase, OutError, false);
}

bool FOGProjectService::SetProjectPhaseInternal(const FOGProjectPhaseRecord& Phase,
    FString& OutError, bool bIssuedPlan)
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

    if (Phase.StartWorldTick < Project.StartWorldTick || Phase.ResolveWorldTick < Phase.StartWorldTick ||
        Phase.ResolveWorldTick > Project.ResolveWorldTick)
    {
        OutError = TEXT("Project phase timing must be within the issued Project window.");
        return false;
    }
    FOGProjectPhasePlan Incoming;
    if (!FOGProjectPhasePlan::ReadFrom(Phase.PayloadJson, Incoming, OutError)) return false;
    TArray<FOGProjectPhaseRecord> Existing;
    if (!Store.ListProjectPhases(Phase.ProjectId, Existing, OutError)) return false;
    for (const auto& Row : Existing)
    {
        if (Row.PhaseId != Phase.PhaseId) continue;
        FOGProjectPhasePlan Previous;
        if (!FOGProjectPhasePlan::ReadFrom(Row.PayloadJson, Previous, OutError)) return false;
        if (Previous.Training.IsConfigured() || Incoming.Training.IsConfigured())
        {
            OutError = TEXT("An issued training phase cannot be replaced or reset.");
            return false;
        }
    }
    if (Incoming.Training.IsConfigured() &&
        (Project.Status != EOGProjectStatus::Active || Phase.Status != TEXT("planned") ||
         Phase.ProgressBps != 0 || Phase.ResolveWorldTick <= Project.StartWorldTick ||
         Incoming.Training.MinimumAssignmentWorldTicks > Phase.ResolveWorldTick - Phase.StartWorldTick))
    {
        OutError = TEXT("Training must be issued as a new phase with an achievable authored assignment duration.");
        return false;
    }
    const FOGProjectWriteAuthority Authority;
    return Store.UpsertProjectPhase(Phase, OutError, bIssuedPlan ? &Authority : nullptr);
}

bool FOGProjectService::ListOwnedProjects(const FOGEntityId& Owner, const FOGEntityId& Location,
    TArray<FOGProjectRecord>& Out, FString& Error, const FOGEntityId& OnlyProject, TSet<FOGEntityId>* OutRequiresCompletionEvidence) const
{
    Out.Reset();
    if (OutRequiresCompletionEvidence) OutRequiresCompletionEvidence->Reset();
    const FName ProjectStarted(TEXT("foundation.strategy.project_started"));
    FOGWorldEventCursor Before;
    TSet<FOGEntityId> Seen;
    do
    {
        TArray<FOGWorldEvent> Events;
        FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(OnlyProject.IsValid() ? OnlyProject : Owner, ProjectStarted, true, 64, Before, Events, Next, Error))
            return false;
        for (const FOGWorldEvent& Event : Events)
        {
            if (!Event.EventId.IsValid() || Event.WorldTick < 0 || Event.EventType != ProjectStarted ||
                Event.PrimaryEntity != Owner || Event.RelatedEntities.Num() != 1) continue;
            const FOGEntityId& Id = Event.RelatedEntities[0];
            if (OnlyProject.IsValid() && Id != OnlyProject) continue;
            if (!Id.IsValid() || Seen.Contains(Id)) continue;
            TSharedPtr<FJsonObject> Receipt;
            const TSharedPtr<FJsonObject>* Outcome = nullptr;
            FString Action, Subject;
            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson), Receipt) || !Receipt ||
                !Receipt->TryGetStringField(TEXT("action"), Action) || Action != ProjectStarted.ToString() ||
                !Receipt->TryGetStringField(TEXT("subject_id"), Subject) || Subject != Id.ToString() ||
                !Receipt->TryGetObjectField(TEXT("outcome"), Outcome) || !Outcome || !Outcome->IsValid()) continue;
            FOGProjectRecord Project;
            bool bFound = false;
            if (!Store.TryReadProject(Id, bFound, Project, Error)) return false;
            if (!bFound || Project.ProjectId != Id || Project.OwnerEntityId != Owner ||
                Event.WorldTick != Project.StartWorldTick ||
                (Location.IsValid() && Project.LocationId != Location)) continue;
            // Old receipts identify the origin but did not yet record both
            // typed issuance inputs. New receipts must retain the exact pair.
            const bool bHasIssuedType = Receipt->HasField(TEXT("project_type_id"));
            const bool bHasIssuedLocation = Receipt->HasField(TEXT("project_location_id"));
            if (bHasIssuedType || bHasIssuedLocation)
            {
                FString ReceiptType, ReceiptLocation;
                if (!Receipt->TryGetStringField(TEXT("project_type_id"), ReceiptType) ||
                    !Receipt->TryGetStringField(TEXT("project_location_id"), ReceiptLocation) ||
                    !FOGContentId(ReceiptType).IsValid()) continue;
                FGuid LocationGuid;
                if (!FGuid::Parse(ReceiptLocation, LocationGuid) || !LocationGuid.IsValid()) continue;
                if (ReceiptType != Project.ProjectTypeId.ToString() || ReceiptLocation != Project.LocationId.ToString())
                {
                    // A well-formed actual issuance takes precedence over any
                    // untyped historical projection of this same order.
                    Seen.Add(Id);
                    continue;
                }
            }
            const bool bHasDueProof = Receipt->HasField(TEXT("project_due_tick_exact"));
            if (bHasDueProof)
            {
                FString IssuedDue;
                if (!bHasIssuedType || !bHasIssuedLocation ||
                    !Receipt->TryGetStringField(TEXT("project_due_tick_exact"), IssuedDue)) continue;
                if (IssuedDue != LexToString(Project.ResolveWorldTick))
                {
                    Seen.Add(Id);
                    continue;
                }
                if (OutRequiresCompletionEvidence) OutRequiresCompletionEvidence->Add(Id);
            }
            // Do not let a malformed newer record shadow a genuine start.
            Seen.Add(Id);
            Out.Add(MoveTemp(Project));
        }
        if (Before.EventId.IsValid() && Next.EventId.IsValid() &&
            (Next.WorldTick > Before.WorldTick ||
             (Next.WorldTick == Before.WorldTick && Next.EventId.ToString() >= Before.EventId.ToString())))
        {
            Error = TEXT("Event owner Project history did not advance.");
            return false;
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
    const FOGContentId& Role, const FOGEntityId& Assignee, bool bAssigned, int64 Tick, FString& Error,
    const FOGEntityId& ExpectedIssuedLocation)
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
    if (!bFound || Project.OwnerEntityId != Owner || Project.Status != EOGProjectStatus::Active || Tick < Project.StartWorldTick)
    {
        Error = TEXT("This is not an active owned Project.");
        return Rollback();
    }
    bool bRequiresOwner = false;
    if (!Store.RequiresOwnedProjectExecution(Project, bRequiresOwner, Error)) return Rollback();
    if (bRequiresOwner && !ExpectedIssuedLocation.IsValid())
    {
        Error = TEXT("Select the issued holding before changing an installed Project role.");
        return Rollback();
    }
    if (ExpectedIssuedLocation.IsValid())
    {
        TArray<FOGProjectRecord> Issued;
        if (Project.LocationId != ExpectedIssuedLocation ||
            !ListOwnedProjects(Owner, ExpectedIssuedLocation, Issued, Error, ProjectId) || Issued.Num() != 1)
        {
            if (Error.IsEmpty()) Error = TEXT("The selected order was not issued at this holding.");
            return Rollback();
        }
    }
    bool bControlled = false;
    if (!FOGTerritoryControlService(Store).HasSecuredControlAtLocation(
            Project.LocationId, Owner, FOGEntityId(), Tick, bControlled, Error)) return Rollback();
    if (!bControlled)
    {
        Error = TEXT("Secured control of the Project location is required to change its assignments.");
        return Rollback();
    }
    FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(Assignee, bFound, Copy, Error)) return Rollback();
    bool bPhysical = false;
    if (bAssigned && !ReadProjectPhysicalAssignee(Store, Assignee, bPhysical, Error)) return Rollback();
    if (!bFound || Copy.ManifestationId != Assignee || Copy.OwningRulerId != Owner ||
        (bAssigned && !bPhysical) ||
        (bAssigned && (!Copy.IsLiveLifecycle() || Copy.AcquisitionWorldTick < 0 || Copy.AcquisitionWorldTick > Tick)))
    {
        Error = TEXT("Select a real active Manifestation owned by this Ruler.");
        return Rollback();
    }

    TArray<FOGProjectPhaseRecord> Phases;
    if (!Store.ListProjectPhases(ProjectId, Phases, Error)) return Rollback();
    bool bRoleOpen = false;
    for (const FOGProjectPhaseRecord& Phase : Phases)
    {
        if (Phase.Status != TEXT("planned") && Phase.Status != TEXT("active")) continue;
        FOGProjectPhasePlan Plan;
        if (!FOGProjectPhasePlan::ReadFrom(Phase.PayloadJson, Plan, Error)) return Rollback();
        if (!Plan.RequiredAssignmentRoles.Contains(Role)) continue;
        if (Tick >= Phase.ResolveWorldTick)
        {
            Error = TEXT("Resolve outstanding due stages before changing their assignments.");
            return Rollback();
        }
        bRoleOpen = true;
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
    if (!Previous && !bAssigned)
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
    bool bHasPreviousTick = false;
    int64 PreviousTick = 0;
    if (!ReadAssignmentChangeTick(*State, bHasPreviousTick, PreviousTick) ||
        (bHasPreviousTick && Tick < PreviousTick))
    {
        Error = TEXT("Project assignment change cannot precede its last recorded change.");
        return Rollback();
    }
    if (Previous && IsActiveAssignment(*Previous) == bAssigned &&
        (bHasPreviousTick || !bAssigned))
    {
        if (!Store.CommitTransaction(Error)) return Rollback();
        return true;
    }
    State->SetBoolField(TEXT("assigned"), bAssigned);
    State->SetStringField(TEXT("assignment_changed_world_tick_exact"), LexToString(Tick));
    FOGProjectAssignmentRecord Assignment;
    Assignment.ProjectId = ProjectId;
    Assignment.AssigneeEntityId = Assignee;
    Assignment.RoleId = Role;
    if (!FJsonSerializer::Serialize(State.ToSharedRef(), TJsonWriterFactory<>::Create(&Assignment.StateJson)))
    {
        Error = TEXT("Could not save the selected Project assignment.");
        return Rollback();
    }
    const FOGProjectWriteAuthority Authority;
    if (!Store.UpsertProjectAssignment(Assignment, Error, &Authority) || !Store.CommitTransaction(Error)) return Rollback();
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
    TArray<FOGProjectPhaseRecord>& OutPhases, FString& OutError,
    TArray<FOGEntityId>* OutPhaseReceipts)
{
    return RefreshProjectPhasesInternal(ProjectId, CurrentWorldTick, OutPhases, OutError, OutPhaseReceipts, false);
}

bool FOGProjectService::RefreshProjectPhasesInternal(const FOGEntityId& ProjectId, int64 CurrentWorldTick,
    TArray<FOGProjectPhaseRecord>& OutPhases, FString& OutError, TArray<FOGEntityId>* OutPhaseReceipts, bool bOwnsExecution)
{
    const FOGProjectWriteAuthority Authority;
    OutPhases.Reset();
    if (OutPhaseReceipts) OutPhaseReceipts->Reset();
    TArray<FOGEntityId> StagedPhaseReceipts;
    OutError.Reset();
    if (!ProjectId.IsValid() || CurrentWorldTick < 0)
    {
        OutError = TEXT("Project phase refresh request is invalid.");
        return false;
    }

    if (bOwnsExecution && !Store.IsWriteTransactionActive())
    { OutError = TEXT("Owned Project execution requires its originating World transaction."); return false; }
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
    bool bRequired = false;
    if (!bOwnsExecution && !Store.RequiresOwnedProjectExecution(Project, bRequired, OutError)) return Rollback();
    if (bRequired)
    {
        OutError = TEXT("Installed Project execution belongs to its original issue or canonical deadline.");
        return Rollback();
    }
    if (!Store.ListProjectPhases(ProjectId, OutPhases, OutError)) return Rollback();

    if (Project.Status == EOGProjectStatus::Active || Project.Status == EOGProjectStatus::Completed)
    {
        TMap<FOGContentId, int32> PhaseIndices;
        TArray<int32> Order;
        for (int32 Index = 0; Index < OutPhases.Num(); ++Index)
        {
            Order.Add(Index);
            PhaseIndices.Add(OutPhases[Index].PhaseId, Index);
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
                FOGEntityId ReceiptId;
                if (Plan.IsConfigured())
                {
                    if (!SettleConditionalPhase(Store, Project, Phase, Plan, OutPhases, PhaseIndices,
                            ReceiptId, OutError)) return Rollback();
                    bStopped = Phase.Status == TEXT("failed");
                }
                else
                {
                    Phase.Status = TEXT("completed");
                    Phase.ProgressBps = 10000;
                    if (!AppendProjectPhaseReceipt(Store, Project, Phase, FString(), FOGContentId(), {},
                            ReceiptId, OutError)) return Rollback();
                }
                StagedPhaseReceipts.Add(ReceiptId);
            }
            else
            {
                if (!ProjectProgressAt(Phase.StartWorldTick, Phase.ResolveWorldTick, CurrentWorldTick,
                        Phase.ProgressBps, OutError)) return Rollback();
                Phase.Status = TEXT("active");
            }
            if ((Phase.Status != Before || Phase.ProgressBps != BeforeProgress) &&
                !Store.UpsertProjectPhase(Phase, OutError, &Authority)) return Rollback();
        }
    }

    if (!Store.CommitTransaction(OutError)) return Rollback();
    if (OutPhaseReceipts) *OutPhaseReceipts = MoveTemp(StagedPhaseReceipts);
    return true;
}
