#include "UI/OGGate12NativeRulerWidget.h"

#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGTerritoryProjectDefinition.h"
#include "World/OGProjectService.h"

namespace
{
const FLinearColor ProjectGold(.72f, .62f, .44f, 1.f);
const FLinearColor ProjectWarning(.88f, .57f, .43f, 1.f);

struct FProjectOrdersRuntime
{
    IOGWorldStore* Store = nullptr;
    FOGFoundationStrategicRuntime* Strategy = nullptr;
    FOGCanonicalClockRuntime* Clock = nullptr;
    int64 Tick = -1;

    explicit FProjectOrdersRuntime(UGameInstance* Game)
    {
        auto* Core = Game ? Game->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
        if (!Core || !Core->IsCoreReady()) return;
        Store = Core->GetWorldStore();
        Strategy = Core->GetFoundationStrategicRuntime();
        Clock = Core->GetCanonicalClockRuntime();
        Tick = Core->GetCanonicalWorldTick();
    }
    bool IsReady() const { return Store && Store->IsOpen() && Strategy && Clock && Tick >= 0; }
};

FString SavedOrderLabel(const FString& Json, const FOGContentId& Fallback)
{
    TSharedPtr<FJsonObject> Payload;
    FString Label;
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Payload) && Payload &&
        Payload->TryGetStringField(TEXT("display_name"), Label) && !Label.IsEmpty())
        return Label;
    return Fallback.ToString();
}

const TCHAR* ProjectStatus(EOGProjectStatus Status)
{
    switch (Status)
    {
    case EOGProjectStatus::Planned: return TEXT("Planned");
    case EOGProjectStatus::Active: return TEXT("Active");
    case EOGProjectStatus::Completed: return TEXT("Completed");
    case EOGProjectStatus::Failed: return TEXT("Failed");
    case EOGProjectStatus::Cancelled: return TEXT("Cancelled");
    }
    return TEXT("Unknown");
}

bool CanIssueProject(const FProjectOrdersRuntime& Runtime, const FOGEntityId& RulerId,
    const FOGTerritorySummaryViewModel& Holding, FString& Error)
{
    FOGTerritoryEffectiveControlResult Control;
    if (!FOGTerritoryControlService(*Runtime.Store).EvaluateEffectiveControl(Holding.TerritoryId,
            Runtime.Tick, Control, Error))
        return false;
    if (Control.EffectiveRulerIds.Contains(RulerId))
    {
        TArray<FOGTerritoryClaimRecord> Claims;
        if (!Runtime.Store->ListActiveClaimsForLocation(Holding.RootLocationId, Claims, Error, Runtime.Tick))
            return false;
        if (Claims.ContainsByPredicate([&](const FOGTerritoryClaimRecord& Claim)
            { return Claim.TerritoryId == Holding.TerritoryId && Claim.RulerId == RulerId; }))
            return true;
    }
    Error = TEXT("You need effective control of this location to issue an order.");
    return false;
}

bool RegisterProjectDeadline(FProjectOrdersRuntime& Runtime, FOGFoundationStrategicContext& Context,
    const FOGProjectRecord& Project, FString& Error)
{
    if (Project.Status != EOGProjectStatus::Active) return true;
    FOGWorldDirectorScheduleRecord Schedule;
    return Runtime.Strategy->ScheduleDueAction(Context, Project.ProjectId, FName(TEXT("project")),
            Runtime.Tick, Project.ResolveWorldTick, Schedule, Error) &&
        Runtime.Clock->RegisterDueAction(Schedule.ScheduleId, FOGFoundationStrategicRuntime::DueResolverKey(),
            Context.OwnerId, 0, 0, false, false, Error);
}
}

void UOGGate12NativeRulerWidget::ClearTerritoryProjectReview()
{
    PendingProjectDefinitionId = FOGContentId();
    PendingProjectReviewId.Invalidate();
    PendingProjectLibraryRevision = -1;
}

void UOGGate12NativeRulerWidget::ResetTerritoryProjectOrders()
{
    ClearTerritoryProjectReview();
    ProjectOrdersRulerId = FOGEntityId();
    ProjectOrdersTerritoryId = FOGEntityId();
    bProjectOrdersOpen = false;
    ProjectOrderFeedback.Reset();
}

void UOGGate12NativeRulerWidget::RestoreTerritoryProjectDeadlines(const UOGGate12RulerSessionSubsystem& Session)
{
    if (bProjectOrderInFlight) return;
    TGuardValue<bool> InFlight(bProjectOrderInFlight, true);
    FProjectOrdersRuntime Runtime(GetGameInstance());
    if (!Runtime.IsReady()) return;

    FString Error;
    TArray<FOGProjectRecord> Orders;
    if (!FOGProjectService(*Runtime.Store).ListOwnedProjects(Session.BoundRulerId, FOGEntityId(), Orders, Error))
    {
        UE_LOG(LogTemp, Warning, TEXT("Territory project restore: %s"), *Error);
        return;
    }

    FOGFoundationStrategicContext Context;
    Context.OwnerId = Session.BoundRulerId;
    for (const FOGProjectRecord& Order : Orders)
    {
        if (Order.Status != EOGProjectStatus::Active) continue;
        if (Runtime.Tick < Order.ResolveWorldTick)
        {
            if (RegisterProjectDeadline(Runtime, Context, Order, Error)) continue;
        }
        else
        {
            FOGFoundationStrategicCommand Command;
            Command.Action = EOGFoundationStrategicAction::RefreshProject;
            Command.SubjectId = Order.ProjectId;
            Command.WorldTick = Runtime.Tick;
            FOGFoundationStrategicCommandResult Result;
            if (Runtime.Strategy->Execute(Context, Command, Result, Error)) continue;
        }
        UE_LOG(LogTemp, Warning, TEXT("Territory project restore: %s"), *Error);
    }
}

void UOGGate12NativeRulerWidget::BuildTerritoryProjectOrders(const UOGGate12RulerSessionSubsystem& Session,
    const FOGTerritorySummaryViewModel& Holding)
{
    if (ProjectOrdersRulerId != Session.BoundRulerId || ProjectOrdersTerritoryId != Holding.TerritoryId)
    {
        ResetTerritoryProjectOrders();
        ProjectOrdersRulerId = Session.BoundRulerId;
        ProjectOrdersTerritoryId = Holding.TerritoryId;
    }

    AddAction(Content, bProjectOrdersOpen ? TEXT("CLOSE PROJECT ORDERS") : TEXT("PROJECT ORDERS"),
        TEXT("project-orders/toggle"));
    if (!bProjectOrdersOpen) return;

    if (!ProjectOrderFeedback.IsEmpty())
        AddMessage(Content, ProjectOrderFeedback, 16);
    FProjectOrdersRuntime Runtime(GetGameInstance());
    if (!Runtime.IsReady() || !Holding.RootLocationId.IsValid())
    {
        ClearTerritoryProjectReview();
        AddMessage(Content, TEXT("Project orders are unavailable for this location."), 16, ProjectWarning);
        return;
    }

    AddAction(Content, TEXT("REFRESH PROJECT PROGRESS"), TEXT("project-orders/refresh"));
    FString Error;
    TArray<FOGProjectRecord> Orders;
    if (FOGProjectService(*Runtime.Store).ListOwnedProjects(Session.BoundRulerId, Holding.RootLocationId, Orders, Error))
    {
        AddMessage(Content, TEXT("ISSUED ORDERS"), 18, ProjectGold);
        if (Orders.IsEmpty()) AddMessage(Content, TEXT("No orders have been issued here."), 16);
        for (const FOGProjectRecord& Project : Orders)
        {
            AddMessage(Content, FString::Printf(TEXT("%s / %s / %.2f%%"),
                *SavedOrderLabel(Project.PayloadJson, Project.ProjectTypeId),
                ProjectStatus(Project.Status), Project.ProgressBps / 100.0), 17);
            TArray<FOGProjectPhaseRecord> Phases;
            if (!Runtime.Store->ListProjectPhases(Project.ProjectId, Phases, Error))
            {
                AddMessage(Content, Error, 15, ProjectWarning);
                continue;
            }
            TSet<FOGContentId> OpenRoles;
            for (const FOGProjectPhaseRecord& Phase : Phases)
            {
                if (Project.Status == EOGProjectStatus::Active && Runtime.Tick < Phase.ResolveWorldTick &&
                    (Phase.Status == TEXT("planned") || Phase.Status == TEXT("active")))
                {
                    FOGProjectPhasePlan Plan;
                    if (FOGProjectPhasePlan::ReadFrom(Phase.PayloadJson, Plan, Error))
                        for (const FOGContentId& Role : Plan.RequiredAssignmentRoles) OpenRoles.Add(Role);
                }
                AddMessage(Content, FString::Printf(TEXT("%s / %s / %.2f%%"),
                    *SavedOrderLabel(Phase.PayloadJson, Phase.PhaseId), *Phase.Status.ToString(),
                    Phase.ProgressBps / 100.0), 15);
                TSharedPtr<FJsonObject> Details;
                FString Reason;
                if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Phase.PayloadJson), Details) && Details)
                {
                    if (Details->TryGetStringField(TEXT("outcome_reason"), Reason) && !Reason.IsEmpty())
                        AddMessage(Content, Reason, 15, ProjectWarning);
                    FString Summary;
                    if (Details->TryGetStringField(TEXT("outcome_summary"), Summary) && !Summary.IsEmpty())
                        AddMessage(Content, Summary, 15, ProjectGold);
                }
            }
            if (!OpenRoles.IsEmpty())
            {
                TArray<FOGProjectAssignmentRecord> Assignments;
                if (!Runtime.Store->ListProjectAssignments(Project.ProjectId, Assignments, Error))
                {
                    AddMessage(Content, Error, 15, ProjectWarning);
                    continue;
                }
                auto Roles = OpenRoles.Array();
                Roles.Sort([](const FOGContentId& A, const FOGContentId& B) { return A.ToString() < B.ToString(); });
                for (const FOGContentId& Role : Roles)
                {
                    int32 AssignedCount = 0;
                    bool bSelectedAssigned = false;
                    for (const auto& Assignment : Assignments)
                    {
                        if (Assignment.RoleId != Role || !FOGProjectService::IsActiveAssignment(Assignment)) continue;
                        ++AssignedCount;
                        bSelectedAssigned |= Assignment.AssigneeEntityId == Session.SelectedManifestationId;
                    }
                    AddMessage(Content, FString::Printf(TEXT("%s · %d assigned"), *Role.ToString(), AssignedCount), 15);
                    if (Session.SelectedManifestationId.IsValid())
                    {
                        AddAction(Content, bSelectedAssigned ? TEXT("Remove selected Manifestation from role") :
                            TEXT("Assign selected Manifestation"), TEXT("project-orders/") +
                            FString(bSelectedAssigned ? TEXT("unassign/") : TEXT("assign/")) +
                            Project.ProjectId.ToString() + TEXT("/") + Session.SelectedManifestationId.ToString() +
                            TEXT("/") + Role.ToString());
                    }
                    else AddMessage(Content, TEXT("Select a Manifestation in the Roster to assign this role."), 15);
                }
            }
        }
    }
    else AddMessage(Content, Error, 16, ProjectWarning);

    AddMessage(Content, TEXT("AVAILABLE ORDERS"), 18, ProjectGold);
    Error.Reset();
    if (!CanIssueProject(Runtime, Session.BoundRulerId, Holding, Error))
    {
        ClearTerritoryProjectReview();
        AddMessage(Content, Error, 16, ProjectWarning);
        return;
    }

    auto* Library = UOGDefinitionLibrary::Get();
    TArray<UDataAsset*> Assets;
    if (Library)
        Library->List(UOGTerritoryProjectDefinition::DefinitionSystem(),
            UOGTerritoryProjectDefinition::StaticClass(), Assets);
    if (PendingProjectReviewId.IsValid() &&
        (!Library || PendingProjectLibraryRevision != Library->GetRevision()))
    {
        ClearTerritoryProjectReview();
        AddMessage(Content, TEXT("Installed project definitions changed. Review the order again."), 16, ProjectWarning);
    }

    bool bHasOrder = false;
    bool bHasReviewedOrder = false;
    for (UDataAsset* Asset : Assets)
    {
        const auto* Definition = Cast<UOGTerritoryProjectDefinition>(Asset);
        if (!Definition || Definition->LocationId != Holding.RootLocationId) continue;
        bHasOrder = true;
        const bool bReviewed = PendingProjectReviewId.IsValid() && PendingProjectDefinitionId == Definition->DefinitionId;
        bHasReviewedOrder |= bReviewed;
        AddMessage(Content, Definition->DisplayName.ToString(), 17);
        if (!bReviewed)
        {
            AddAction(Content, TEXT("REVIEW ORDER"), TEXT("project-orders/review/") + Definition->DefinitionId.ToString());
            continue;
        }

        AddMessage(Content, FString::Printf(TEXT("Duration / %lld world ticks"),
            static_cast<long long>(Definition->DurationWorldTicks)), 15);
        bool bAffordable = true;
        for (const auto& Cost : Definition->ResourceCosts)
        {
            bool bFound = false;
            int64 Balance = 0;
            if (!Runtime.Store->TryReadResourceBalance(Session.BoundRulerId, Cost.ResourceId, bFound, Balance, Error))
            {
                bAffordable = false;
                AddMessage(Content, Error, 15, ProjectWarning);
                continue;
            }
            const bool bCovered = bFound && Balance >= Cost.Amount;
            bAffordable &= bCovered;
            AddMessage(Content, FString::Printf(TEXT("%s / cost %lld / available %lld"),
                *Cost.ResourceId.ToString(), static_cast<long long>(Cost.Amount),
                static_cast<long long>(bFound ? Balance : 0)), 15, bCovered ? ProjectGold : ProjectWarning);
        }
        if (Definition->bExplicitNoCost)
            AddMessage(Content, TEXT("No resource cost."), 15);
        for (const auto& Phase : Definition->Phases)
        {
            AddMessage(Content, FString::Printf(TEXT("%s / ticks %lld–%lld after issuance"),
                *Phase.DisplayName.ToString(), static_cast<long long>(Phase.StartOffsetWorldTicks),
                static_cast<long long>(Phase.ResolveOffsetWorldTicks)), 15);
            if (!Phase.Plan.IsConfigured()) continue;
            for (const FOGContentId& Prerequisite : Phase.Plan.RequiredEarlierPhases)
            {
                const auto* Previous = Definition->Phases.FindByPredicate(
                    [&](const auto& Row) { return Row.PhaseId == Prerequisite; });
                const FString Label = Previous ? Previous->DisplayName.ToString() : Prerequisite.ToString();
                AddMessage(Content, TEXT("Requires completion of ") + Label, 15);
            }
            auto AddAmounts = [&](const TCHAR* Label, const TArray<FOGProjectResourceCost>& Amounts)
            {
                for (const auto& Row : Amounts)
                    AddMessage(Content, FString::Printf(TEXT("%s %lld %s"), Label,
                        static_cast<long long>(Row.Amount), *Row.ResourceId.ToString()), 15);
            };
            for (const FOGContentId& Facility : Phase.Plan.RequiredFacilityOrders)
            {
                const auto* Installed = Library ? Cast<UOGTerritoryProjectDefinition>(
                    Library->Resolve(UOGTerritoryProjectDefinition::DefinitionSystem(), Facility)) : nullptr;
                AddMessage(Content, TEXT("Requires a completed local facility: ") +
                    (Installed ? Installed->DisplayName.ToString() : Facility.ToString()), 15);
            }
            for (const FOGContentId& Role : Phase.Plan.RequiredAssignmentRoles)
                AddMessage(Content, TEXT("Requires a Manifestation assigned to ") + Role.ToString(), 15);
            AddAmounts(TEXT("Minimum balance"), Phase.Plan.MinimumBalances);
            AddAmounts(TEXT("Consumes at resolution"), Phase.Plan.Consumes);
            AddAmounts(TEXT("Produces at resolution"), Phase.Plan.Produces);
            if (Phase.Plan.Training.IsConfigured())
            {
                const auto& Training = Phase.Plan.Training;
                AddMessage(Content, TEXT("Training technique: ") + Training.SkillId.ToString(), 15);
                AddMessage(Content, TEXT("Learner role: ") + Training.LearnerRoleId.ToString(), 15);
                for (const auto& Skill : Training.RequiredLearnerSkills)
                    AddMessage(Content, TEXT("Learner requires technique: ") + Skill.ToString(), 15);
                if (Training.MinimumAssignmentWorldTicks > 0)
                    AddMessage(Content, TEXT("Minimum assigned world ticks: ") + LexToString(Training.MinimumAssignmentWorldTicks), 15);
            }
            if (Phase.Plan.EcologyRestoration.IsConfigured())
                AddMessage(Content, Phase.Plan.EcologyRestoration.ReviewText(), 15);
            AddMessage(Content, Phase.Plan.bOptional ? TEXT("Skipped if requirements are unmet at its deadline.") :
                TEXT("Order fails if requirements are unmet at this deadline."), 15);
        }
        AddAction(Content, TEXT("ISSUE ORDER"), TEXT("project-orders/confirm/") + PendingProjectReviewId.ToString(), bAffordable);
        AddAction(Content, TEXT("CANCEL REVIEW"), TEXT("project-orders/cancel"));
    }
    if (PendingProjectReviewId.IsValid() && !bHasReviewedOrder) ClearTerritoryProjectReview();
    if (!bHasOrder)
        AddMessage(Content, TEXT("No authored project orders are installed for this location."), 16);
}

void UOGGate12NativeRulerWidget::HandleTerritoryProjectAction(const FString& Action,
    UOGGate12RulerSessionSubsystem& Session)
{
    if (bProjectOrderInFlight || !Session.IsBoundToStoredRuler() ||
        Session.CurrentDestination != EOGRulerPrimaryDestination::Territory ||
        Session.BoundRulerId != ProjectOrdersRulerId || SelectedTerritoryId != ProjectOrdersTerritoryId)
        return;
    const auto* Holding = Session.TerritoryProjection.Territories.FindByPredicate(
        [&](const auto& Entry) { return Entry.TerritoryId == ProjectOrdersTerritoryId; });
    if (!Holding) return;

    const FString ConfirmPrefix = TEXT("project-orders/confirm/");
    const bool bConfirm = Action.StartsWith(ConfirmPrefix);
    if (bConfirm && (!PendingProjectReviewId.IsValid() ||
        Action != ConfirmPrefix + PendingProjectReviewId.ToString()))
        return;

    TGuardValue<bool> InFlight(bProjectOrderInFlight, true);
    if (Action == TEXT("project-orders/toggle"))
    {
        bProjectOrdersOpen = !bProjectOrdersOpen;
        ClearTerritoryProjectReview();
        ProjectOrderFeedback.Reset();
        if (!bProjectOrdersOpen) { BuildCurrentPage(); return; }
    }
    else if (!bProjectOrdersOpen) return;

    ProjectOrderFeedback.Reset();
    FString Error;
    FProjectOrdersRuntime Runtime(GetGameInstance());
    if (!Runtime.IsReady() || !Holding->RootLocationId.IsValid())
    {
        ClearTerritoryProjectReview();
        ProjectOrderFeedback = TEXT("Project orders are unavailable for this location.");
        BuildCurrentPage();
        return;
    }

    FOGFoundationStrategicContext Context;
    Context.OwnerId = Session.BoundRulerId;
    Context.TerritoryId = Holding->TerritoryId;
    Context.LocationId = Holding->RootLocationId;
    const FString ReviewPrefix = TEXT("project-orders/review/");
    auto* Library = UOGDefinitionLibrary::Get();
    const FString AssignPrefix = TEXT("project-orders/assign/");
    const FString RemovePrefix = TEXT("project-orders/unassign/");
    if (Action.StartsWith(AssignPrefix) || Action.StartsWith(RemovePrefix))
    {
        const bool bAssign = Action.StartsWith(AssignPrefix);
        FString ProjectString, Assignment, AssigneeString, RoleString;
        FGuid ProjectGuid, AssigneeGuid;
        if (!Action.Mid(bAssign ? AssignPrefix.Len() : RemovePrefix.Len()).Split(TEXT("/"), &ProjectString, &Assignment) ||
            !Assignment.Split(TEXT("/"), &AssigneeString, &RoleString) ||
            !FGuid::Parse(ProjectString, ProjectGuid) || !FGuid::Parse(AssigneeString, AssigneeGuid) ||
            FOGEntityId(AssigneeGuid) != Session.SelectedManifestationId)
            Error = TEXT("The chosen Project role or Manifestation changed.");
        else if (CanIssueProject(Runtime, Context.OwnerId, *Holding, Error) &&
            FOGProjectService(*Runtime.Store).SetOwnedPhaseAssignment(Context.OwnerId, FOGEntityId(ProjectGuid),
                FOGContentId(RoleString), FOGEntityId(AssigneeGuid), bAssign, Runtime.Tick, Error))
            ProjectOrderFeedback = bAssign ? TEXT("Manifestation assigned.") : TEXT("Manifestation assignment removed.");
    }
    else if (Action == TEXT("project-orders/cancel"))
    {
        ClearTerritoryProjectReview();
    }
    else if (Action.StartsWith(ReviewPrefix))
    {
        ClearTerritoryProjectReview();
        const FOGContentId Id(Action.Mid(ReviewPrefix.Len()));
        const auto* Definition = Library ? Cast<UOGTerritoryProjectDefinition>(
            Library->Resolve(UOGTerritoryProjectDefinition::DefinitionSystem(), Id)) : nullptr;
        if (Definition && Definition->LocationId == Context.LocationId &&
            CanIssueProject(Runtime, Context.OwnerId, *Holding, Error))
        {
            PendingProjectDefinitionId = Id;
            PendingProjectReviewId = FGuid::NewGuid();
            PendingProjectLibraryRevision = Library->GetRevision();
        }
        else if (Error.IsEmpty()) Error = TEXT("This authored order is unavailable at the selected location.");
    }
    else if (bConfirm)
    {
        const FOGContentId Id = PendingProjectDefinitionId;
        const int64 Revision = PendingProjectLibraryRevision;
        ClearTerritoryProjectReview();
        const auto* Definition = Library ? Cast<UOGTerritoryProjectDefinition>(
            Library->Resolve(UOGTerritoryProjectDefinition::DefinitionSystem(), Id)) : nullptr;
        if (!Definition || Library->GetRevision() != Revision || Definition->LocationId != Context.LocationId)
        {
            Error = TEXT("The authored order changed. Review it again.");
        }
        else
        {
            const FString Name = Definition->DisplayName.ToString();
            FOGEntityId ProjectId, ScheduleId;
            if (Definition->Issue(*Runtime.Store, *Runtime.Strategy, Context.OwnerId, Context.TerritoryId,
                    Runtime.Tick, ProjectId, ScheduleId, Error, Runtime.Clock))
            {
                ProjectOrderFeedback = Name + TEXT(" order saved.");
            }
        }
    }
    else if (Action == TEXT("project-orders/refresh") || Action == TEXT("project-orders/toggle"))
    {
        ClearTerritoryProjectReview();
        TArray<FOGProjectRecord> Orders;
        if (FOGProjectService(*Runtime.Store).ListOwnedProjects(Context.OwnerId, Context.LocationId, Orders, Error))
        {
            TArray<FString> Warnings;
            for (const FOGProjectRecord& Order : Orders)
            {
                if (Order.Status != EOGProjectStatus::Active && Order.Status != EOGProjectStatus::Completed)
                    continue;
                FString Warning;
                FOGFoundationStrategicCommand Command;
                Command.Action = EOGFoundationStrategicAction::RefreshProject;
                Command.SubjectId = Order.ProjectId;
                Command.WorldTick = Runtime.Tick;
                FOGFoundationStrategicCommandResult Result;
                FOGProjectRecord Current;
                bool bFound = false;
                if (!Runtime.Strategy->Execute(Context, Command, Result, Warning) ||
                    !Runtime.Store->TryReadProject(Order.ProjectId, bFound, Current, Warning) || !bFound ||
                    !RegisterProjectDeadline(Runtime, Context, Current, Warning))
                {
                    Warnings.Add(Warning.IsEmpty() ? TEXT("A saved order could not refresh.") : Warning);
                }
            }
            ProjectOrderFeedback = FString::Join(Warnings, TEXT(" "));
        }
    }
    if (!Error.IsEmpty()) ProjectOrderFeedback = Error;
    BuildCurrentPage();
}
