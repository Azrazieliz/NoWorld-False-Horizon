#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGStrategyExpansionRecords.h"
#include "World/OGTerritoryStateRecords.h"

class FJsonObject;

/**
 * Generic lazy/event-driven Project service.
 *
 * Project timing/resource spending is independent from Domain Core semantics.
 * Optional complex phases are introduced by migration 0012 only where needed.
 */
class OFFLINEGAME_API FOGProjectService
{
public:
    explicit FOGProjectService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    /** Lazy display only; never credits completion or runs a phase at/after its deadline. */
    static int32 ObservedPendingProgress(int64 Start, int64 Due, int64 Tick, int32 StoredBps);
    /** Capture the authored phase consequences and their actual affected
     * sovereigns in the immutable existing Director deadline provenance. */
    static bool BuildDeadlineGovernor(IOGWorldStore& Store, const FOGEntityId& ProjectId,
        int64 DueTick, int64 ObservationTick, TSharedPtr<FJsonObject>& Out, FString& Error);

    bool StartProject(
        const FOGEntityId& OwnerEntityId,
        const FOGEntityId& LocationId,
        const FOGContentId& ProjectTypeId,
        const TArray<FOGProjectResourceCost>& Costs,
        int64 StartWorldTick,
        int64 ResolveWorldTick,
        const FString& PayloadJson,
        FOGEntityId& OutProjectId,
        FString& OutError);

    bool RefreshProject(
        const FOGEntityId& ProjectId,
        int64 CurrentWorldTick,
        FOGProjectRecord& OutProject,
        FString& OutError,
        TArray<FOGEntityId>* OutPhaseReceipts = nullptr);

    /** Strict, read-only production feedback. No legacy projection, generic
     * header progress, pending phase or diagnostic start attests success. */
    static bool ReadCompletionAt(IOGWorldStore& Store, const FOGEntityId& ProjectId, const FOGEntityId& Owner,
        int64 Tick, bool& bRecognized, bool& bCompleted, FOGEntityId& TerminalReceipt, FString& Error);

    /** Receipt-backed physical facility observation, distinct from Project completion.
     * Missing or withdrawn is a negative; inconsistent evidence is an error. */
    static bool ReadOperationalFacilityAt(IOGWorldStore& Store, const FOGEntityId& Facility,
        const FOGEntityId& Location, int64 Tick, bool& bOperational, FOGEntityId& OutReceipt, FString& Error);

    /** Project custody initializes or restores physical state from the exact
     * successful existing phase receipt. It never replaces commissioning history. */
    static bool InitializeFacilityFromProject(IOGWorldStore& Store, const FOGEntityId& PhaseReceipt, FString& Error);
    static bool ReadFacilityPhysicalAt(IOGWorldStore& Store, const FOGEntityId& Facility,
        int64 Tick, bool& bHasPhysicalState, bool& bOperational, FOGEntityId& Receipt, FString& Error);
    static bool VerifyFacilityRestorationReceipt(IOGWorldStore& Store, const FOGEntityId& Facility,
        const FOGEntityId& PhaseReceipt, FString& Error);
    /** Consume a persisted producer's facility_outcomes element exactly once. */
    bool ApplyFacilityOutcome(const FOGEntityId& CauseEventId, int32 OutcomeOrdinal,
        int64 Tick, FOGEntityId& ReceiptId, FString& Error);
    bool AdvanceOperationalFacility(const FOGEntityId& Facility, int64 Tick,
        int64& OutNextDue, FString& Error);
    bool AdvanceOperationalFacilities(int64 Tick, FString& Error);

    /** Interruption and cancellation retain the issued work, consumed resources,
     * assignments and exact causal receipt instead of replacing the Project. */
    bool InterruptProject(const FOGEntityId& ProjectId, const FOGEntityId& CauseEventId,
        int64 Tick, bool bCancel, const FString& Reason, FString& Error);

    bool SetProjectPhase(
        const FOGProjectPhaseRecord& Phase,
        FString& OutError);

    bool ListOwnedProjects(const FOGEntityId& Owner, const FOGEntityId& Location,
        TArray<FOGProjectRecord>& Out, FString& Error, const FOGEntityId& OnlyProject = FOGEntityId(),
        TSet<FOGEntityId>* OutRequiresCompletionEvidence = nullptr) const;
    bool SetOwnedPhaseAssignment(const FOGEntityId& Owner, const FOGEntityId& ProjectId,
        const FOGContentId& Role, const FOGEntityId& Assignee, bool bAssigned, int64 Tick, FString& Error,
        const FOGEntityId& ExpectedIssuedLocation = FOGEntityId());
    static bool IsActiveAssignment(const FOGProjectAssignmentRecord& Assignment);
    static bool IsAssigneeCommitted(IOGWorldStore& Store, const FOGEntityId& Assignee,
        int64 StartTick, int64 EndTick, const FOGEntityId& ExcludedProject,
        bool& bCommitted, FString& Error);

    bool AssignProjectRole(
        const FOGProjectAssignmentRecord& Assignment,
        FString& OutError);

    /**
     * Refreshes authored phases lazily. Simple Projects may have no phase rows
     * and continue using RefreshProject directly.
     */
    bool RefreshProjectPhases(
        const FOGEntityId& ProjectId,
        int64 CurrentWorldTick,
        TArray<FOGProjectPhaseRecord>& OutPhases,
        FString& OutError,
        TArray<FOGEntityId>* OutPhaseReceipts = nullptr);

private:
    static bool ReadOperationalFacilityInternal(IOGWorldStore& Store, const FOGEntityId& Facility,
        const FOGEntityId& Location, int64 Tick, bool& bOperational, FOGEntityId& OutReceipt,
        TSet<FOGEntityId>& Visiting, FString& Error);
    friend class UOGTerritoryProjectDefinition;
    friend class FOGFoundationStrategicRuntime;
    bool RefreshProjectInternal(const FOGEntityId& ProjectId, int64 CurrentWorldTick,
        FOGProjectRecord& OutProject, FString& OutError, TArray<FOGEntityId>* OutPhaseReceipts, bool bOwnsExecution);
    bool RefreshProjectPhasesInternal(const FOGEntityId& ProjectId, int64 CurrentWorldTick,
        TArray<FOGProjectPhaseRecord>& OutPhases, FString& OutError,
        TArray<FOGEntityId>* OutPhaseReceipts, bool bOwnsExecution);
    bool SetProjectPhaseInternal(const FOGProjectPhaseRecord& Phase, FString& OutError, bool bIssuedPlan);
    IOGWorldStore& Store;
};
