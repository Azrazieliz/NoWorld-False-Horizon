#include "World/OGProjectService.h"
#include "World/OGSettlementIndustry.h"
#include "OGSovereigntyJson.h"
#include "OGWorldCatchment.h"
#include "World/OGWorldSurface.h"

#include "Dom/JsonObject.h"
#include "Events/OGWorldEvent.h"
#include "Math/OGCheckedTimeProjection.h"
#include "Misc/LexFromString.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGProjectPhasePlan.h"
#include "World/OGOperationalFacilityDefinition.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGEcologySourceState.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGStrategicOutcomeScope.h"
#include "World/OGSovereigntyService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGGatheringDispatch.h"
#include "World/OGPhysicalItemStack.h"

namespace
{
bool ReadProjectTerritory(IOGWorldStore& Store, const FOGProjectRecord& Project,
    int64 Tick, FOGStrategicRuleContext& Context, FString& Error,FString* Unmet=nullptr)
{
    auto& Territory=Context.TerritoryId;
    TSharedPtr<FJsonObject> Payload; FString Identity;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Project.PayloadJson), Payload) || !Payload)
    { Error = TEXT("The Project's canonical issuance payload is unreadable."); return false; }
    if (Payload->TryGetStringField(TEXT("territory_id"), Identity))
    {
        if (FGuid::Parse(Identity, Territory.Value) && Territory.IsValid())
            return OGSettlementIndustry::Revalidate(Store,Project,Payload,Context,Unmet,Error);
        Error = TEXT("The Project's issued Territory identity is invalid."); return false;
    }
    if (Payload->HasField(TEXT("settlement_charter_id")))
    { Error=TEXT("A settlement order cannot lose its original territorial binding."); return false; }
    return FOGTerritoryControlService(Store).FindUniqueEffectiveTerritoryAtLocation(
        Project.LocationId, Project.OwnerEntityId, Tick, Territory, Error);
}
}

bool FOGProjectService::BuildDeadlineGovernor(IOGWorldStore& Store, const FOGEntityId& ProjectId,
    int64 DueTick, int64 ObservationTick, TSharedPtr<FJsonObject>& Out, FString& Error)
{
    bool Found = false;
    FOGProjectRecord Project;
    TArray<FOGProjectPhaseRecord> Phases;
    if (!Store.TryReadProject(ProjectId, Found, Project, Error) || !Found ||
        !Store.ListProjectPhases(ProjectId, Phases, Error)) return false;
    FOGStrategicRuleContext Context;
    Context.ActorId = Project.OwnerEntityId; Context.SubjectId = Project.ProjectId;
    Context.TargetId = Project.LocationId; Context.LocationId = Project.LocationId; Context.WorldTick = ObservationTick;
    if (!ReadProjectTerritory(Store, Project, ObservationTick, Context, Error)) return false;
    struct FAssessment { int32 Requested = 0; int32 Maximum = 10000; bool Protected = false; };
    TMap<FOGEntityId, FAssessment> Assessments;
    for (const auto& Phase : Phases)
    {
        if (Phase.ResolveWorldTick != DueTick) continue;
        FOGProjectPhasePlan Plan;
        if (!FOGProjectPhasePlan::ReadFrom(Phase.PayloadJson, Plan, Error)) return false;
        if (Plan.RequestedIrreversibleLossBps == 0 && !Plan.bProtectedCatastrophicOutcome) continue;
        TArray<TSharedPtr<FJsonValue>> Outcomes;
        TSet<FOGEntityId> Affected;
        if (!FOGStrategicOutcomeScope::ResolveArray(Plan.TerritorialOutcomesJson, Context, Outcomes, Error) ||
            !FOGStrategicOutcomeScope::CollectSovereigns(Store, Outcomes, ObservationTick, Affected, Error)) return false;
        if (Affected.IsEmpty()) Affected.Add(Project.OwnerEntityId);
        for (const auto& Scope : Affected)
        {
            auto& A = Assessments.FindOrAdd(Scope);
            A.Requested = FMath::Min(10000, A.Requested + Plan.RequestedIrreversibleLossBps);
            A.Maximum = FMath::Min(A.Maximum, Plan.MaximumOfflineLossBps);
            A.Protected |= Plan.bProtectedCatastrophicOutcome;
        }
    }
    if (Assessments.IsEmpty()) Assessments.Add(Project.OwnerEntityId, FAssessment());
    TArray<FOGEntityId> Scopes; Assessments.GetKeys(Scopes);
    Scopes.Sort([](const auto& A, const auto& B) { return A.ToString() < B.ToString(); });
    TArray<TSharedPtr<FJsonValue>> Rows;
    Out = MakeShared<FJsonObject>();
    for (const auto& Scope : Scopes)
    {
        const auto& A = Assessments.FindChecked(Scope);
        auto Row = MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("scope_id"), Scope.ToString());
        Row->SetNumberField(TEXT("requested_loss_bps"), A.Requested);
        Row->SetNumberField(TEXT("maximum_loss_bps"), A.Requested == 0 ? 0 : A.Maximum);
        Row->SetBoolField(TEXT("causally_locked"), false);
        Row->SetBoolField(TEXT("protected_collapse"), A.Protected);
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    const auto Primary = Rows[0]->AsObject();
    Out->SetStringField(TEXT("consequence_scope_id"), Scopes[0].ToString());
    for (const TCHAR* Field : {TEXT("requested_loss_bps"), TEXT("maximum_loss_bps"),
        TEXT("causally_locked"), TEXT("protected_collapse")}) Out->SetField(Field, Primary->Values.FindChecked(Field));
    Out->SetArrayField(TEXT("consequence_scopes"), Rows);
    return true;
}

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
    auto* Library = UOGDefinitionLibrary::Get();
    const auto* Rule = Library ? Cast<UOGEcologyHarvestDefinition>(
        Library->Resolve(UOGEcologyHarvestDefinition::SystemId(), Destination.HarvestRule)) : nullptr;
    FString RuleError; FOGEntityId ExactDestination;
    if (!Rule || !Rule->ValidateDefinition(RuleError) ||
        !Rule->ReadExactSite(Store,Restoration.DestinationSourceId,Phase.ResolveWorldTick,ExactDestination,RuleError) ||
        ExactDestination != Destination.Location)
    {
        Error = TEXT("Project restoration cannot settle without the installed original ecology rule and exact source binding.");
        return false;
    }

    FOGWorldSiteGround DestinationSupport;
    if (!FOGWorldSurfaceService::ReadSupportAt(Store,ExactDestination,Phase.ResolveWorldTick,DestinationSupport,Error)) return false;
    if (!DestinationSupport.CanRealize()) { Unmet=TEXT("The destination habitat has lost its physical support."); return true; }
    FOGSiteEnvironment Environment;
    if (!OGWorldCatchment::ReadSite(Store,ExactDestination,Phase.ResolveWorldTick,Environment,Error)) return false;
    if (!Environment.Suitable) { Unmet=TEXT("The destination no longer satisfies its habitat conditions."); return true; }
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
    FOGEntityId ExactDonor;
    if (!Rule->ReadExactSite(Store,Restoration.DonorSourceId,Phase.ResolveWorldTick,ExactDonor,Error)) return false;
    if (!bKnown || Donor.bRemoved || Donor.HarvestRule != Destination.HarvestRule || Donor.Id == Destination.Id ||
        ExactDonor != Donor.Location)
    {
        Unmet = TEXT("There is no eligible living population at the supplying source.");
        return true;
    }
    FOGWorldSiteGround DonorSupport;
    if (!FOGWorldSurfaceService::ReadSupportAt(Store,ExactDonor,Phase.ResolveWorldTick,DonorSupport,Error)) return false;
    if (!DonorSupport.CanRealize()) { Unmet=TEXT("The supplying habitat has lost its physical support."); return true; }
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
    const auto Tick=Phase.ResolveWorldTick;
    const int64 MembersBefore=Destination.Count,EnergyBefore=Destination.Energy;
    if (Restoration.Cause==EOGEcologyRestorationCause::Migration)
    {
        const int64 DonorBefore=Donor.Count;
        if (!FOGEcologySourceState::TransferOccupancy(Store,Donor,Destination,Tick,Error)) return false;
        Receipt->SetStringField(TEXT("donor_population_revision_after"),LexToString(Donor.PopulationRevision));
        if (Donor.IsQuantified())
        {
            Receipt->SetStringField(TEXT("donor_source_entity_id"),Donor.Id.ToString());
            Receipt->SetStringField(TEXT("donor_location_id"),Donor.Location.ToString());
            Receipt->SetStringField(TEXT("donor_population_before_exact"),LexToString(DonorBefore));
            Receipt->SetStringField(TEXT("donor_population_after_exact"),LexToString(Donor.Count));
        }
    }
    else if (!Destination.Write(Store, false, Phase.ResolveWorldTick, Error)) return false;
    Receipt->SetStringField(TEXT("source_entity_id"),Destination.Id.ToString());
    Receipt->SetStringField(TEXT("location_id"),Destination.Location.ToString());
    Receipt->SetStringField(TEXT("source_population_revision_after"),LexToString(Destination.PopulationRevision));
    Destination.DescribeChange(Receipt,MembersBefore,EnergyBefore);
    if (!FJsonSerializer::Serialize(Receipt, TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    {
        Error = TEXT("Could not save the ecology restoration event.");
        return false;
    }
    return Store.AppendWorldEvent(Event, Error);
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
    bMatches = bFound && (Kind == TEXT("character_manifestation") || Kind==TEXT("npc"));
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
        const bool Manifestation=bFound && Learner.ManifestationId==Assignment.AssigneeEntityId;
        bool Commandable = false;
        if (!FOGSovereigntyService(Store).CanCommandManifestation(Project.OwnerEntityId, Assignment.AssigneeEntityId,
            Phase.ResolveWorldTick, NAME_None, Commandable, Error)) return false;
        if (!Commandable) continue;
        bool bPhysical = false;
        if (!ReadProjectPhysicalAssignee(Store, Assignment.AssigneeEntityId, bPhysical, Error)) return false;
        if (!bPhysical) continue;
        TOptional<bool> LiveAtDeadline;
        if (Manifestation)
        { if (!ReadProjectAssigneeAtDeadline(Store, Learner, Phase.ResolveWorldTick, LiveAtDeadline, Error)) return false; }
        else
        {
            FOGWorldIndividualView Individual;
            if (!FOGCharacterWorldStateService(Store).ReadIndividual(Assignment.AssigneeEntityId,Phase.ResolveWorldTick,Individual,Error)) return false;
            LiveAtDeadline=Individual.bUniqueWorldIndividual && Individual.bAvailable;
        }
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
            (Manifestation && (Learner.AcquisitionWorldTick < 0 || Learner.AcquisitionWorldTick > Tick)) ||
            Phase.ResolveWorldTick - FMath::Max(Tick, Phase.StartWorldTick) < Training.MinimumAssignmentWorldTicks)
        {
            Unmet = TEXT("Training requires a learner with a proven, sufficiently long assignment before its deadline.");
            return true;
        }
        TArray<FOGEntitySkillRecord> Skills;
        if (!Store.ListEntitySkills(Assignment.AssigneeEntityId, Skills, Error)) return false;
        for (const auto& Required : Training.RequiredLearnerSkills)
        {
            const auto* Skill = Skills.FindByPredicate([&](const auto& Row)
                { return Row.OwnerEntityId == Assignment.AssigneeEntityId && Row.SkillId == Required; });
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
        Learners.AddUnique(Assignment.AssigneeEntityId);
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

bool HasProjectCompletionReceipt(IOGWorldStore& Store, const FOGProjectRecord& Project, bool& bFound, FString& Error,
    FOGEntityId* OutProductionReceipt = nullptr)
{
    bFound = false;
    if (OutProductionReceipt) *OutProductionReceipt={};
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
                if (OutProductionReceipt)
                {
                    bool Diagnostic=true;
                    if (!Receipt->HasTypedField<EJson::Boolean>(TEXT("diagnostic")) ||
                        !Receipt->TryGetBoolField(TEXT("diagnostic"),Diagnostic) || Diagnostic) continue;
                    *OutProductionReceipt=Event.EventId;
                }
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


struct FFacilityWitness
{
    FOGEntityId Facility, Location, Project, Receipt, Previous;
    FOGContentId Type, Phase;
    FString Operation;
    int64 Tick = -1;
    bool bOperational = false;
};

bool ReadFacilityId(const FJsonObject& Object, const TCHAR* Field, FOGEntityId& Out, bool bAllowEmpty = false)
{
    FString Value;
    if (!Object.HasTypedField<EJson::String>(Field) || !Object.TryGetStringField(Field, Value)) return false;
    if (bAllowEmpty && Value.IsEmpty()) { Out = FOGEntityId(); return true; }
    FGuid Guid;
    if (!FGuid::ParseExact(Value, EGuidFormats::DigitsWithHyphens, Guid) || !Guid.IsValid()) return false;
    Out = FOGEntityId(Guid);
    return Value.Equals(Out.ToString(), ESearchCase::CaseSensitive);
}

TSharedRef<FJsonObject> EncodeFacility(const FFacilityWitness& State)
{
    auto Json = MakeShared<FJsonObject>();
    Json->SetStringField(TEXT("facility_id"), State.Facility.ToString());
    Json->SetStringField(TEXT("location_id"), State.Location.ToString());
    Json->SetStringField(TEXT("project_id"), State.Project.ToString());
    Json->SetStringField(TEXT("phase_id"), State.Phase.ToString());
    Json->SetStringField(TEXT("facility_type_id"), State.Type.ToString());
    Json->SetStringField(TEXT("receipt_event_id"), State.Receipt.ToString());
    Json->SetStringField(TEXT("previous_facility_receipt_id"), State.Previous.IsValid() ? State.Previous.ToString() : TEXT(""));
    Json->SetStringField(TEXT("changed_world_tick_exact"), LexToString(State.Tick));
    Json->SetStringField(TEXT("operation"), State.Operation);
    Json->SetBoolField(TEXT("operational"), State.bOperational);
    return Json;
}

bool DecodeFacility(const FJsonObject& Json, FFacilityWitness& State)
{
    FString Tick;
    return ReadFacilityId(Json, TEXT("facility_id"), State.Facility) &&
        ReadFacilityId(Json, TEXT("location_id"), State.Location) &&
        ReadFacilityId(Json, TEXT("project_id"), State.Project) &&
        ReadFacilityId(Json, TEXT("receipt_event_id"), State.Receipt) &&
        ReadFacilityId(Json, TEXT("previous_facility_receipt_id"), State.Previous, true) &&
        Json.HasTypedField<EJson::String>(TEXT("facility_type_id")) &&
        Json.TryGetStringField(TEXT("facility_type_id"), State.Type.Value) && State.Type.IsValid() &&
        Json.HasTypedField<EJson::String>(TEXT("phase_id")) &&
        Json.TryGetStringField(TEXT("phase_id"), State.Phase.Value) && State.Phase.IsValid() &&
        Json.HasTypedField<EJson::String>(TEXT("changed_world_tick_exact")) &&
        Json.TryGetStringField(TEXT("changed_world_tick_exact"), Tick) &&
        LexTryParseString(State.Tick, *Tick) && State.Tick >= 0 && Tick == LexToString(State.Tick) &&
        Json.HasTypedField<EJson::String>(TEXT("operation")) &&
        Json.TryGetStringField(TEXT("operation"), State.Operation) &&
        Json.HasTypedField<EJson::Boolean>(TEXT("operational")) &&
        Json.TryGetBoolField(TEXT("operational"), State.bOperational) &&
        ((State.Operation.Equals(TEXT("commission"), ESearchCase::CaseSensitive) && !State.Previous.IsValid() && State.bOperational) ||
         (State.Operation.Equals(TEXT("withdraw"), ESearchCase::CaseSensitive) && State.Previous.IsValid() && !State.bOperational) ||
         (State.Operation.Equals(TEXT("restore"), ESearchCase::CaseSensitive) && State.Previous.IsValid() && State.bOperational));
}

bool SameFacilityWitness(const FFacilityWitness& A, const FFacilityWitness& B)
{
    return A.Facility == B.Facility && A.Location == B.Location && A.Project == B.Project &&
        A.Receipt == B.Receipt && A.Previous == B.Previous && A.Type == B.Type && A.Phase == B.Phase &&
        A.Tick == B.Tick && A.Operation.Equals(B.Operation, ESearchCase::CaseSensitive) && A.bOperational == B.bOperational;
}

bool ReadFacilityReceipt(IOGWorldStore& Store, const FOGEntityId& Id, FFacilityWitness& State, FString& Error)
{
    bool Found = false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(Id, Found, Event, Error)) return false;
    TSharedPtr<FJsonObject> Receipt;
    const TSharedPtr<FJsonObject>* Json = nullptr;
    FString Phase, Status;
    if (!Found || Event.EventId != Id || Event.EventType != TEXT("project.phase_resolved") ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson), Receipt) || !Receipt ||
        !Receipt->TryGetObjectField(TEXT("facility_state"), Json) || !Json || !Json->IsValid() ||
        !DecodeFacility(**Json, State) || State.Receipt != Id || State.Tick != Event.WorldTick ||
        !Event.RelatedEntities.Contains(State.Facility) || !Event.RelatedEntities.Contains(State.Location) ||
        !Event.RelatedEntities.Contains(State.Project) ||
        !Receipt->TryGetStringField(TEXT("phase_id"), Phase) || Phase != State.Phase.ToString() ||
        !Receipt->TryGetStringField(TEXT("status"), Status) || Status != TEXT("completed"))
    { Error = TEXT("Facility state has no exact successful phase receipt."); return false; }
    FOGProjectRecord Project;
    if (!Store.TryReadProject(State.Project, Found, Project, Error)) return false;
    bool bOwnedPlan = false;
    if (!Found || Project.ProjectId != State.Project || Project.LocationId != State.Location ||
        Project.OwnerEntityId != Event.PrimaryEntity || State.Tick < Project.StartWorldTick ||
        State.Tick > Project.ResolveWorldTick)
    { Error = TEXT("Facility receipt does not match the canonical issuing Project."); return false; }
    if (!Store.RequiresOwnedProjectExecution(Project, bOwnedPlan, Error)) return false;
    if (!bOwnedPlan) { Error = TEXT("Facility changes require the installed Project authority."); return false; }
    TArray<FOGProjectPhaseRecord> Phases;
    if (!Store.ListProjectPhases(State.Project, Phases, Error)) return false;
    const auto* Work = Phases.FindByPredicate([&](const auto& Row) { return Row.PhaseId == State.Phase; });
    TSharedPtr<FJsonObject> WorkPayload; FString Link;
    FOGProjectPhasePlan Plan;
    if (!Work || Work->ProjectId != State.Project || Work->ResolveWorldTick != State.Tick ||
        Work->Status != TEXT("completed") || Work->ProgressBps != 10000 ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Work->PayloadJson), WorkPayload) || !WorkPayload ||
        !WorkPayload->TryGetStringField(TEXT("phase_receipt_event_id"), Link) || Link != Id.ToString() ||
        !FOGProjectPhasePlan::ReadFrom(Work->PayloadJson, Plan, Error) ||
        !Plan.FacilityChange.IsConfigured() || Plan.FacilityChange.FacilityId != State.Facility ||
        Plan.FacilityChange.FacilityTypeId != State.Type ||
        !State.Operation.Equals(Plan.FacilityChange.OperationId(), ESearchCase::CaseSensitive))
    { Error = TEXT("Facility receipt disagrees with its immutable issued phase."); return false; }
    return true;
}

bool ReadFacilityHistory(IOGWorldStore& Store, const FOGEntityId& Facility, int64 Tick,
    bool& bExists, FFacilityWitness& At, FFacilityWitness& Latest, FString& Error)
{
    bExists = false; At = FFacilityWitness(); Latest = FFacilityWitness();
    if (!Facility.IsValid() || Tick < 0)
    { Error = TEXT("Facility observation needs an exact entity and tick."); return false; }
    // Prove all retained transitions belong to this projection's linked chain.
    // In particular, a stale but once valid commission cannot hide a withdrawal.
    TSet<FOGEntityId> Retained;
    FOGWorldEventCursor Before;
    do
    {
        TArray<FOGWorldEvent> Events; FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(Facility, TEXT("project.phase_resolved"), false, 128, Before, Events, Next, Error))
            return false;
        for (const auto& Event : Events)
        {
            TSharedPtr<FJsonObject> Payload;
            const TSharedPtr<FJsonObject>* Witness = nullptr;
            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson), Payload) || !Payload)
            { Error = TEXT("Unreadable retained facility-related phase history."); return false; }
            if (!Payload->HasField(TEXT("facility_state"))) continue;
            FFacilityWitness State;
            if (!Payload->TryGetObjectField(TEXT("facility_state"), Witness) || !Witness || !Witness->IsValid() ||
                !DecodeFacility(**Witness, State))
            { Error = TEXT("Malformed retained facility transition."); return false; }
            if (State.Facility != Facility) continue;
            if (!Event.RelatedEntities.Contains(Facility) || Retained.Contains(Event.EventId))
            { Error = TEXT("Contradictory facility transition index."); return false; }
            Retained.Add(Event.EventId);
        }
        if (Before.EventId.IsValid() && Next.EventId.IsValid() &&
            (Next.WorldTick > Before.WorldTick || (Next.WorldTick == Before.WorldTick &&
              Next.EventId.ToString() >= Before.EventId.ToString())))
        { Error = TEXT("Facility history pagination did not advance."); return false; }
        Before = Next;
    } while (Before.EventId.IsValid());

    bool Found = false; FName Kind; FString StateJson; int64 Revision = 0;
    if (!Store.TryReadEntity(Facility, Found, Kind, StateJson, Revision, Error)) return false;
    if (!Found)
    {
        if (Retained.IsEmpty()) return true;
        Error = TEXT("A retained facility lifecycle is missing its canonical entity."); return false;
    }
    TSharedPtr<FJsonObject> Projection;
    FFacilityWitness Saved;
    if (Kind != TEXT("production_facility") ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(StateJson), Projection) || !Projection ||
        !DecodeFacility(*Projection, Saved) || Saved.Facility != Facility ||
        !ReadFacilityReceipt(Store, Saved.Receipt, Latest, Error) || !SameFacilityWitness(Saved, Latest))
    { if (Error.IsEmpty()) Error = TEXT("Facility projection does not match its canonical receipt."); return false; }

    FFacilityWitness Cursor = Latest;
    for (;;)
    {
        if (!Retained.Remove(Cursor.Receipt))
        { Error = TEXT("Facility lifecycle receipt is absent, repeated or cyclic."); return false; }
        if (!bExists && Cursor.Tick <= Tick) { At = Cursor; bExists = true; }
        if (!Cursor.Previous.IsValid()) break;
        FFacilityWitness Prior;
        if (!ReadFacilityReceipt(Store, Cursor.Previous, Prior, Error)) return false;
        const bool bPhysicalRestoration = Cursor.Operation == TEXT("restore") &&
            Cursor.bOperational && Prior.bOperational &&
            FOGProjectService::VerifyFacilityRestorationReceipt(Store, Facility, Cursor.Receipt, Error);
        if (Prior.Facility != Cursor.Facility || Prior.Location != Cursor.Location ||
            Prior.Type != Cursor.Type || Prior.Tick > Cursor.Tick ||
            (Prior.bOperational == Cursor.bOperational && !bPhysicalRestoration))
        { Error = TEXT("Facility lifecycle receipt chain has contradictory identity or state."); return false; }
        Cursor = MoveTemp(Prior);
    }
    if (!Retained.IsEmpty())
    { Error = TEXT("Facility projection omits a retained transition."); return false; }
    return true;
}

bool PrepareFacilityChange(IOGWorldStore& Store, const FOGProjectRecord& Project,
    const FOGProjectPhaseRecord& Phase, const FOGProjectFacilityPlan& Change,
    FFacilityWitness& State, FString& Unmet, FString& Error)
{
    auto* Registry=UOGDefinitionLibrary::Get();
    if (Registry && Cast<UOGSettlementFacilityDefinition>(Registry->Resolve(
        UOGOperationalFacilityDefinition::DefinitionSystem(),Change.FacilityTypeId)))
    {
        TSharedPtr<FJsonObject> Source;
        if (!OGSovereigntyJson::Read(Project.PayloadJson,Source,Error)) return false;
        if (!Source->HasField(TEXT("settlement_charter_id")))
        { Unmet=TEXT("A settlement installation must be commissioned or changed by its own settlement order."); return true; }
    }
    bool bExists = false;
    FFacilityWitness At, Latest;
    if (!ReadFacilityHistory(Store, Change.FacilityId, Phase.ResolveWorldTick, bExists, At, Latest, Error)) return false;
    if (Latest.Receipt.IsValid() && Latest.Tick > Phase.ResolveWorldTick)
    { Error = TEXT("Facility transition cannot overwrite a later canonical lifecycle."); return false; }
    const bool Commission = Change.Operation == EOGProjectFacilityChange::Commission;
    if (Commission ? bExists : !bExists)
    { Unmet = Commission ? TEXT("Facility identity was already commissioned.") : TEXT("The exact facility has not been commissioned."); return true; }
    bool bActualOperational = At.bOperational;
    if (!Commission)
    {
        bool bHasPhysical = false, bPhysicalOperational = false; FOGEntityId PhysicalReceipt;
        if (!FOGProjectService::ReadFacilityPhysicalAt(Store, Change.FacilityId, Phase.ResolveWorldTick,
            bHasPhysical, bPhysicalOperational, PhysicalReceipt, Error)) return false;
        if (bHasPhysical) bActualOperational &= bPhysicalOperational;
    }
    if (!Commission && (At.Location != Project.LocationId || At.Type != Change.FacilityTypeId ||
        bActualOperational != (Change.Operation == EOGProjectFacilityChange::Withdraw)))
    { Unmet = TEXT("The exact facility is at a different site, has a different type, or is not in the required operational state."); return true; }
    State.Facility = Change.FacilityId; State.Type = Change.FacilityTypeId; State.Location = Project.LocationId;
    State.Project = Project.ProjectId; State.Phase = Phase.PhaseId; State.Tick = Phase.ResolveWorldTick;
    State.Operation = Change.OperationId(); State.bOperational = Change.Operation != EOGProjectFacilityChange::Withdraw;
    if (bExists) State.Previous = At.Receipt;
    return true;
}

bool AppendProjectPhaseReceipt(IOGWorldStore& Store, const FOGProjectRecord& Project,
    FOGProjectPhaseRecord& Phase, const FString& Unmet, const FOGContentId& TrainingSkillId,
    const TArray<FOGEntityId>& Learners, FOGEntityId& OutReceiptId, FString& Error,
    FFacilityWitness* Facility = nullptr, const TArray<FOGEntityId>* FacilityEvidence = nullptr)
{
    auto Receipt = MakeShared<FJsonObject>();
    Receipt->SetStringField(TEXT("phase_id"), Phase.PhaseId.ToString());
    Receipt->SetStringField(TEXT("status"), Phase.Status.ToString());
    Receipt->SetStringField(TEXT("reason"), Unmet);
    if (Phase.Status == TEXT("completed"))
    {
        FOGProjectPhasePlan Plan;
        if (!FOGProjectPhasePlan::ReadFrom(Phase.PayloadJson, Plan, Error)) return false;
        TArray<TSharedPtr<FJsonValue>> Territorial;
        FOGStrategicRuleContext Context;
        Context.ActorId = Project.OwnerEntityId; Context.SubjectId = Project.ProjectId;
        Context.TargetId = Project.LocationId; Context.LocationId = Project.LocationId; Context.WorldTick = Phase.ResolveWorldTick;
        if (!ReadProjectTerritory(Store, Project, Phase.ResolveWorldTick, Context, Error)) return false;
        if (!FOGStrategicOutcomeScope::ResolveArray(Plan.TerritorialOutcomesJson, Context, Territorial, Error)) return false;
        Receipt->SetArrayField(TEXT("territorial_outcomes"), Territorial);
    }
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
    if (FacilityEvidence && !FacilityEvidence->IsEmpty())
    {
        TArray<TSharedPtr<FJsonValue>> Proofs;
        for (const auto& Id : *FacilityEvidence) Proofs.Add(MakeShared<FJsonValueString>(Id.ToString()));
        Receipt->SetArrayField(TEXT("operational_facility_receipts"), MoveTemp(Proofs));
    }
    if (Facility)
    {
        if (Phase.Status != TEXT("completed") || !Store.IsWriteTransactionActive())
        { Error = TEXT("A facility change requires successful settlement in the owning transaction."); return false; }
        Facility->Receipt = Event.EventId;
        auto Witness = EncodeFacility(*Facility);
        // Commissioning history and later physical/production state occupy the
        // same facility entity. A new Project phase retains both histories.
        bool bPrior = false; FName PriorKind; FString PriorJson; int64 PriorRevision = 0;
        if (!Store.TryReadEntity(Facility->Facility, bPrior, PriorKind, PriorJson, PriorRevision, Error)) return false;
        if (bPrior)
        {
            TSharedPtr<FJsonObject> Prior;
            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(PriorJson), Prior) || !Prior) return false;
            for (const TCHAR* Field : {TEXT("physical_state"), TEXT("operating_state")})
                if (const auto* Value = Prior->Values.Find(Field)) Witness->SetField(Field, *Value);
        }
        FString Projection;
        if (!FJsonSerializer::Serialize(Witness, TJsonWriterFactory<>::Create(&Projection)) ||
            !Store.UpsertEntity(Facility->Facility, TEXT("production_facility"), Facility->Tick, Projection, Error)) return false;
        Receipt->SetObjectField(TEXT("facility_state"), Witness);
        Event.RelatedEntities.AddUnique(Facility->Facility);
        Event.RelatedEntities.AddUnique(Facility->Location);
    }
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
    if (Facility && !FOGProjectService::InitializeFacilityFromProject(Store, Event.EventId, Error)) return false;
    OutReceiptId = Event.EventId;
    return true;
}

bool SettleConditionalPhase(IOGWorldStore& Store, const FOGProjectRecord& Project,
    FOGProjectPhaseRecord& Phase, const FOGProjectPhasePlan& Plan,
    const TArray<FOGProjectPhaseRecord>& Phases, const TMap<FOGContentId, int32>& PhaseIndices,
    FOGEntityId& OutReceiptId, FString& Error)
{
    FString Unmet;
    FOGStrategicRuleContext StrategicContext;
    StrategicContext.ActorId = Project.OwnerEntityId; StrategicContext.SubjectId = Project.ProjectId;
    StrategicContext.TargetId = Project.LocationId; StrategicContext.LocationId = Project.LocationId;
    StrategicContext.WorldTick = Phase.ResolveWorldTick;
    if (!ReadProjectTerritory(Store, Project, Phase.ResolveWorldTick, StrategicContext, Error,&Unmet)) return false;
    FOGWorldSiteGround Site;
    if (!FOGWorldSurfaceService::ReadSupportAt(Store,Project.LocationId,Phase.ResolveWorldTick,Site,Error)) return false;
    StrategicContext.Facts=MakeShared<FJsonObject>();
    StrategicContext.Facts->SetBoolField(TEXT("site_supported"),Site.CanRealize());
    if (!OGWorldCatchment::Attach(Store,Project.LocationId,Phase.ResolveWorldTick,StrategicContext.Facts,TEXT("site_terrain"),Error)) return false;
    if (Site.Receipt.IsValid()) StrategicContext.Bindings.Add(TEXT("site_ground_receipt"),Site.Receipt);
    // Loss of support stops material production and installation, not
    // withdrawal, evacuation or an authored reconstruction consequence.
    if (!Site.CanRealize() && (!Plan.Produces.IsEmpty() || Plan.EcologyRestoration.IsConfigured() ||
        Plan.FacilityChange.Operation==EOGProjectFacilityChange::Commission ||
        Plan.FacilityChange.Operation==EOGProjectFacilityChange::Restore))
        Unmet=TEXT("The worksite has lost its physical support.");
    TArray<FOGProjectAssignmentRecord> StrategicAssignments;
    if (!Store.ListProjectAssignments(Project.ProjectId, StrategicAssignments, Error)) return false;
    for (const auto& Assignment : StrategicAssignments)
        if (FOGProjectService::IsActiveAssignment(Assignment))
        {
            if (StrategicContext.Bindings.Contains(TEXT("settlement_charter")) &&
                StrategicContext.Bindings.Contains(FName(*Assignment.RoleId.ToString())))
            { Unmet=TEXT("Project roles cannot replace the bound settlement or its geographic evidence."); continue; }
            StrategicContext.Bindings.Add(FName(*Assignment.RoleId.ToString()), Assignment.AssigneeEntityId);
        }
    if (!Plan.InterruptedWhenJson.IsEmpty())
    {
        bool Interrupted = false;
        if (!FOGStrategicRuleExecution::Evaluate(Store, Plan.InterruptedWhenJson, StrategicContext, Interrupted, Error)) return false;
        if (Interrupted) Unmet = TEXT("The authored physical or strategic interruption condition occurred.");
    }
    if (Unmet.IsEmpty() && !Plan.RequirementsJson.IsEmpty())
    {
        bool Requirements = false;
        if (!FOGStrategicRuleExecution::Evaluate(Store, Plan.RequirementsJson, StrategicContext, Requirements, Error)) return false;
        if (!Requirements) Unmet = TEXT("The work lacks its actual construction, knowledge or capability requirements.");
    }
    for (const FOGContentId& Prerequisite : Plan.RequiredEarlierPhases)
    {
        if (!Unmet.IsEmpty()) break;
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
    FFacilityWitness Facility;
    TArray<FOGEntityId> FacilityEvidence;
    if (Unmet.IsEmpty() && Plan.HasFacilityAuthority())
    {
        bool bSecured = false;
        if (!FOGTerritoryControlService(Store).HasSecuredControlAtLocation(
                Project.LocationId, Project.OwnerEntityId, FOGEntityId(), Phase.ResolveWorldTick,
                bSecured, Error)) return false;
        if (!bSecured) Unmet = TEXT("The exact facility site no longer has secured control.");
        for (const auto& Id : Plan.RequiredOperationalFacilities)
        {
            if (!Unmet.IsEmpty()) break;
            bool bOperational = false; FOGEntityId Receipt;
            if (!FOGProjectService::ReadOperationalFacilityAt(Store, Id, Project.LocationId,
                    Phase.ResolveWorldTick, bOperational, Receipt, Error)) return false;
            if (!bOperational) Unmet = TEXT("Requires the exact operational facility: ") + Id.ToString();
            else FacilityEvidence.Add(Receipt);
        }
        if (Unmet.IsEmpty() && Plan.FacilityChange.IsConfigured() &&
            !PrepareFacilityChange(Store, Project, Phase, Plan.FacilityChange, Facility, Unmet, Error)) return false;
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
            bool Commandable = false;
            if (!FOGSovereigntyService(Store).CanCommandManifestation(Project.OwnerEntityId,
                Assignment.AssigneeEntityId, Phase.ResolveWorldTick, NAME_None, Commandable, Error)) return false;
            if (Commandable && (!bFound || (Assigned.ManifestationId == Assignment.AssigneeEntityId &&
                Assigned.AcquisitionWorldTick >= 0 &&
                Assigned.AcquisitionWorldTick <= (bHasAssignmentTick ? AssignmentTick : Phase.ResolveWorldTick))))
            {
                bool bPhysical = false;
                if (!ReadProjectPhysicalAssignee(Store, Assignment.AssigneeEntityId, bPhysical, Error)) return false;
                if (!bPhysical) continue;
                TOptional<bool> LiveAtDeadline;
                if (bFound)
                { if (!ReadProjectAssigneeAtDeadline(Store, Assigned, Phase.ResolveWorldTick, LiveAtDeadline, Error)) return false; }
                else
                {
                    FOGWorldIndividualView Individual;
                    if (!FOGCharacterWorldStateService(Store).ReadIndividual(Assignment.AssigneeEntityId,Phase.ResolveWorldTick,Individual,Error)) return false;
                    LiveAtDeadline=Individual.bUniqueWorldIndividual && Individual.bAvailable;
                }
                if (!LiveAtDeadline.IsSet()) UnknownRoles.Add(Assignment.RoleId);
                else if (LiveAtDeadline.GetValue()) FilledRoles.Add(Assignment.RoleId);
            }
        }

        bool bUnprovedRole = false;
        for (const FOGContentId& Role : Plan.RequiredAssignmentRoles)
            if (!FilledRoles.Contains(Role))
            {
                if (UnknownRoles.Contains(Role)) { bUnprovedRole = true; continue; }
                Unmet = TEXT("Requires a current available character assignment for ") + Role.ToString();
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
    return AppendProjectPhaseReceipt(Store, Project, Phase, Unmet, TrainingSkillId, Learners, OutReceiptId, Error,
        Unmet.IsEmpty() && Plan.FacilityChange.IsConfigured() ? &Facility : nullptr,
        Unmet.IsEmpty() ? &FacilityEvidence : nullptr);
}
}


bool FOGProjectService::ReadOperationalFacilityAt(IOGWorldStore& Store, const FOGEntityId& Facility,
    const FOGEntityId& Location, int64 Tick, bool& bOperational, FOGEntityId& OutReceipt, FString& Error)
{
    TSet<FOGEntityId> Visiting;
    return ReadOperationalFacilityInternal(Store, Facility, Location, Tick, bOperational, OutReceipt, Visiting, Error);
}

bool FOGProjectService::ReadOperationalFacilityInternal(IOGWorldStore& Store, const FOGEntityId& Facility,
    const FOGEntityId& Location, int64 Tick, bool& bOperational, FOGEntityId& OutReceipt,
    TSet<FOGEntityId>& Visiting, FString& Error)
{
    bOperational = false; OutReceipt = FOGEntityId();
    if (!Location.IsValid())
    { Error = TEXT("Facility observation requires its exact physical site."); return false; }
    bool bExists = false;
    FFacilityWitness At, Latest;
    if (!ReadFacilityHistory(Store, Facility, Tick, bExists, At, Latest, Error)) return false;
    if (bExists && At.Location == Location && At.bOperational)
    { bOperational = true; OutReceipt = At.Receipt; }
    if (!bOperational) return true;
    FOGWorldSiteGround Ground;
    if (!FOGWorldSurfaceService::ReadSupportAt(Store,Location,Tick,Ground,Error)) return false;
    if (!Ground.CanRealize()) { bOperational=false; return true; }
    if (Visiting.Contains(Facility))
    { Error = TEXT("Operational facility dependency cycle."); return false; }
    Visiting.Add(Facility);
    bool bHasPhysical = false, bPhysicalOperational = false; FOGEntityId PhysicalReceipt;
    if (!ReadFacilityPhysicalAt(Store, Facility, Tick, bHasPhysical, bPhysicalOperational, PhysicalReceipt, Error)) return false;
    if (bHasPhysical) { bOperational &= bPhysicalOperational; OutReceipt = PhysicalReceipt; }
    auto* Library = UOGDefinitionLibrary::Get();
    const auto* Definition = Library ? Cast<UOGOperationalFacilityDefinition>(
        Library->Resolve(UOGOperationalFacilityDefinition::DefinitionSystem(), At.Type)) : nullptr;
    FOGSettlementEnrollment Local;
    if (bOperational && Cast<UOGSettlementFacilityDefinition>(Definition))
    {
        bool Enrolled=false; FOGSiteEnvironment Climate;
        if (!OGSettlementCharter::ReadEnrollment(Store,Location,Tick,Enrolled,Local,Error) ||
            !OGWorldCatchment::ReadSite(Store,Location,Tick,Climate,Error)) return false;
        bOperational=Enrolled && Climate.Suitable && bHasPhysical;
    }
    if (bOperational && Definition)
        for (const auto& Required : Definition->RequiredOperationalFacilities)
        {
            const auto Dependency=Local.Charter.IsValid()?Local.Facility(Required):Required;
            bool Found = false; FName Kind; FString Json; int64 Revision = 0;
            if (!Store.TryReadEntity(Dependency, Found, Kind, Json, Revision, Error)) return false;
            TSharedPtr<FJsonObject> State; FOGEntityId Site;
            if (!Found) { bOperational = false; break; }
            if (Kind != TEXT("production_facility") ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), State) || !State ||
                !ReadFacilityId(*State, TEXT("location_id"), Site))
            { Error = TEXT("Facility dependency has invalid physical identity."); return false; }
            if (Local.Charter.IsValid() && Site!=Location)
            { Error=TEXT("A charter-local dependency has moved to an unrelated settlement."); return false; }
            bool Available = false; FOGEntityId DependencyReceipt;
            if (!ReadOperationalFacilityInternal(Store, Dependency, Site, Tick, Available, DependencyReceipt, Visiting, Error)) return false;
            if (!Available) { bOperational = false; break; }
        }
    Visiting.Remove(Facility);
    return true;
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
    TSharedPtr<FJsonObject> ExecutionRoot;
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Project.PayloadJson),ExecutionRoot) && ExecutionRoot &&
        ExecutionRoot->HasTypedField<EJson::Object>(TEXT("object_action_execution")))
    {
        // Production completion requires its real recipe, escrow and authored outcome.
        // A generic lazy Project read never manufactures those consequences.
        OutProject=Project;
        if (!Store.CommitTransaction(OutError)) return Rollback();
        return true;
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
    if (Incoming.HasFacilityAuthority() && !bIssuedPlan)
    { OutError = TEXT("Operational facility plans require installed Project issuance."); return false; }
    TArray<FOGProjectPhaseRecord> Existing;
    if (!Store.ListProjectPhases(Phase.ProjectId, Existing, OutError)) return false;
    for (const auto& Row : Existing)
    {
        if (Row.PhaseId != Phase.PhaseId) continue;
        FOGProjectPhasePlan Previous;
        if (!FOGProjectPhasePlan::ReadFrom(Row.PayloadJson, Previous, OutError)) return false;
        if (Previous.Training.IsConfigured() || Incoming.Training.IsConfigured() ||
            Previous.HasFacilityAuthority() || Incoming.HasFacilityAuthority())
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

namespace
{
bool ReadIssuedProjects(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGEntityId& Location,
    TArray<FOGProjectRecord>& Out,FString& Error,const FOGEntityId& OnlyProject,
    TSet<FOGEntityId>* OutRequiresCompletionEvidence,FOGEntityId* OutProductionStart)
{
    Out.Reset();
    if (OutProductionStart) *OutProductionStart={};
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
                bool Diagnostic=true;
                if (OutProductionStart && OnlyProject==Id && Receipt->HasTypedField<EJson::Boolean>(TEXT("diagnostic")) &&
                    Receipt->TryGetBoolField(TEXT("diagnostic"),Diagnostic) && !Diagnostic)
                    *OutProductionStart=Event.EventId;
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

}

bool FOGProjectService::ListOwnedProjects(const FOGEntityId& Owner, const FOGEntityId& Location,
    TArray<FOGProjectRecord>& Out, FString& Error, const FOGEntityId& OnlyProject, TSet<FOGEntityId>* OutRequiresCompletionEvidence) const
{
    return ReadIssuedProjects(Store,Owner,Location,Out,Error,OnlyProject,OutRequiresCompletionEvidence,nullptr);
}

bool FOGProjectService::ReadCompletionAt(IOGWorldStore& Store, const FOGEntityId& ProjectId, const FOGEntityId& Owner,
    int64 Tick, bool& bRecognized, bool& bCompleted, FOGEntityId& TerminalReceipt, FString& Error)
{
    bRecognized=false; bCompleted=false; TerminalReceipt={}; Error.Reset();
    if (!ProjectId.IsValid() || !Owner.IsValid() || Tick<0)
    { Error=TEXT("Project feedback requires the actual order, sponsor and observation time."); return false; }
    TArray<FOGProjectRecord> Issued; FOGEntityId Start;
    if (!ReadIssuedProjects(Store,Owner,{},Issued,Error,ProjectId,nullptr,&Start)) return false;
    if (Issued.Num()!=1 || !Start.IsValid()) return true;
    const auto& Project=Issued[0];
    if (Project.StartWorldTick>Tick) return true;
    bRecognized=true;
    if (Project.ResolveWorldTick>Tick || Project.Status!=EOGProjectStatus::Completed || Project.ProgressBps!=10000) return true;
    TArray<FOGProjectPhaseRecord> Phases;
    if (!Store.ListProjectPhases(ProjectId,Phases,Error)) return false;
    TSet<FOGContentId> Seen; TSet<int32> Sequences;
    for (const auto& Phase:Phases)
    {
        if (!Phase.PhaseId.IsValid() || Seen.Contains(Phase.PhaseId) || Phase.Sequence<0 ||
            Phase.Sequence>=Phases.Num() || Sequences.Contains(Phase.Sequence) ||
            Phase.StartWorldTick<Project.StartWorldTick || Phase.ResolveWorldTick<Phase.StartWorldTick)
        { Error=TEXT("A Project phase lost its exact issued order or time window."); return false; }
        Seen.Add(Phase.PhaseId); Sequences.Add(Phase.Sequence);
        if (!ProjectPhaseFinishedBy(Phase,ProjectId,Project.ResolveWorldTick)) return true;
        TSharedPtr<FJsonObject> State;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Phase.PayloadJson),State) ||
            !State || !State->HasField(TEXT("phase_receipt_event_id"))) return true;
        if (!VerifyProjectPhaseReceipt(Store,Project,Phase,Error)) return false;
    }
    // A genuine immediate issue resolves in its issuance transaction and
    // has no later deadline. It still had to prove every actual phase.
    if (Project.StartWorldTick==Project.ResolveWorldTick)
    { TerminalReceipt=Start; bCompleted=true; return true; }
    return HasProjectCompletionReceipt(Store,Project,bCompleted,Error,&TerminalReceipt);
}

bool FOGProjectService::IsActiveAssignment(const FOGProjectAssignmentRecord& Assignment)
{
    TSharedPtr<FJsonObject> State;
    bool bAssigned = true;
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Assignment.StateJson), State) && State)
        State->TryGetBoolField(TEXT("assigned"), bAssigned);
    return bAssigned;
}

bool FOGProjectService::IsAssigneeCommitted(IOGWorldStore& Store, const FOGEntityId& Assignee,
    int64 StartTick, int64 EndTick, const FOGEntityId& ExcludedProject, bool& bCommitted, FString& Error)
{
    bCommitted = false;
    if (!Assignee.IsValid() || StartTick < 0 || EndTick < StartTick) return false;
    TArray<FOGEntityId> Projects;
    if (!Store.ListEntityIdsByKind(TEXT("project"), Projects, Error)) return false;
    for (const auto& Id : Projects)
    {
        if (Id == ExcludedProject) continue;
        bool Found = false; FOGProjectRecord Project;
        if (!Store.TryReadProject(Id, Found, Project, Error)) return false;
        if (!Found || Project.Status != EOGProjectStatus::Active || Project.ResolveWorldTick <= StartTick || Project.StartWorldTick >= EndTick) continue;
        TArray<FOGProjectAssignmentRecord> Assignments;
        TArray<FOGProjectPhaseRecord> Phases;
        if (!Store.ListProjectAssignments(Id, Assignments, Error) || !Store.ListProjectPhases(Id, Phases, Error)) return false;
        for (const auto& Assignment : Assignments)
        {
            if (Assignment.AssigneeEntityId != Assignee || !IsActiveAssignment(Assignment)) continue;
            TSharedPtr<FJsonObject> Payload;
            if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Project.PayloadJson),Payload) && Payload &&
                Payload->HasTypedField<EJson::Object>(TEXT("object_action_execution")))
            { bCommitted=true; return true; }
            for (const auto& Phase : Phases)
            {
                if ((Phase.Status != TEXT("active") && Phase.Status != TEXT("planned")) ||
                    Phase.ResolveWorldTick <= StartTick || Phase.StartWorldTick >= EndTick) continue;
                FOGProjectPhasePlan Plan;
                if (!FOGProjectPhasePlan::ReadFrom(Phase.PayloadJson, Plan, Error)) return false;
                if (Plan.ExclusiveAssignmentRoles.Contains(Assignment.RoleId)) { bCommitted = true; return true; }
            }
        }
    }
    return true;
}

bool FOGProjectService::SetOwnedPhaseAssignment(const FOGEntityId& Owner, const FOGEntityId& ProjectId,
    const FOGContentId& Role, const FOGEntityId& Assignee, bool bAssigned, int64 Tick, FString& Error,
    const FOGEntityId& ExpectedIssuedLocation)
{
    Error.Reset();
    if (!Owner.IsValid() || !ProjectId.IsValid() || !Role.IsValid() || !Assignee.IsValid() || Tick < 0)
    {
        Error = TEXT("Project assignment requires a real order, role and character.");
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
    if (!ReadProjectPhysicalAssignee(Store, Assignee, bPhysical, Error)) return Rollback();
    bool Commandable = !bAssigned; // The issuing owner may release an obsolete duty.
    if (bAssigned && !FOGSovereigntyService(Store).CanCommandManifestation(Owner,Assignee,
        Tick,NAME_None,Commandable,Error)) return Rollback();
    if (!Commandable || (!bFound && !bPhysical) ||
        (bAssigned && !bPhysical) ||
        (bFound && (Copy.ManifestationId!=Assignee || (bAssigned && (!Copy.IsLiveLifecycle() || Copy.AcquisitionWorldTick < 0 || Copy.AcquisitionWorldTick > Tick)))))
    {
        Error = TEXT("Select an available actual character under this Ruler's contract Authority.");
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
        if (bAssigned && Plan.ExclusiveAssignmentRoles.Contains(Role))
        {
            bool Busy = false;
            if (!IsAssigneeCommitted(Store, Assignee, FMath::Max(Tick, Phase.StartWorldTick),
                Phase.ResolveWorldTick, ProjectId, Busy, Error)) return Rollback();
            TSet<FOGEntityId> Reserved;
            if (!FOGGatheringDispatch::ReadAssignedExceptProject(Store,ProjectId,Reserved,Error)) return Rollback();
            Busy|=Reserved.Contains(Assignee);
            if (Busy) { Error = TEXT("This specialist is already committed to overlapping work or Dispatch recovery."); return Rollback(); }
        }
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

    if (IsActiveAssignment(Assignment))
    {
        FOGItemInstanceRecord Item;
        if (!Store.TryReadItemInstance(Assignment.AssigneeEntityId,bFound,Item,OutError)) return false;
        if (bFound)
        {
            bool Available=false; FString Reason;
            if (!FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,Available,Reason,OutError,Project.ProjectId)) return false;
            if (!Available) { OutError=MoveTemp(Reason); return false; }
        }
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
                if (Plan.HasFacilityAuthority())
                {
                    bool bIssued = false;
                    if (!bOwnsExecution || !Store.RequiresOwnedProjectExecution(Project, bIssued, OutError) || !bIssued)
                    { if (OutError.IsEmpty()) OutError = TEXT("Facility execution requires its installed Project resolver."); return Rollback(); }
                }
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

    for (const auto& ReceiptId : StagedPhaseReceipts)
    {
        bool Found = false; FOGWorldEvent Receipt; TSharedPtr<FJsonObject> Payload;
        if (!Store.TryReadWorldEvent(ReceiptId, Found, Receipt, OutError) || !Found ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson), Payload) || !Payload) return Rollback();
        const TArray<TSharedPtr<FJsonValue>>* Territorial = nullptr;
        if (Payload->TryGetArrayField(TEXT("territorial_outcomes"), Territorial) && Territorial)
            for (int32 Index = 0; Index < Territorial->Num(); ++Index)
            {
                FOGTerritoryClaimRecord Claim;
                if (!FOGTerritoryControlService(Store).ApplyResolvedOutcome(ReceiptId, Index, Receipt.WorldTick,
                    FOGStrategicRuleExecution::CalendarResolver(), Claim, OutError)) return Rollback();
            }
    }
    if (!Store.CommitTransaction(OutError)) return Rollback();
    if (OutPhaseReceipts) *OutPhaseReceipts = MoveTemp(StagedPhaseReceipts);
    return true;
}
