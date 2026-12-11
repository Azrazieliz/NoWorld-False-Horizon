#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGStrategyExpansionRecords.h"
#include "World/OGTerritoryStateRecords.h"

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

    /** Receipt-backed physical facility observation, distinct from Project completion.
     * Missing or withdrawn is a negative; inconsistent evidence is an error. */
    static bool ReadOperationalFacilityAt(IOGWorldStore& Store, const FOGEntityId& Facility,
        const FOGEntityId& Location, int64 Tick, bool& bOperational, FOGEntityId& OutReceipt, FString& Error);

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
