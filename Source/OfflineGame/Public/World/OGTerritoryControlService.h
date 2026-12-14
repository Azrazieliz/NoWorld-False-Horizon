#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGTerritoryStateRecords.h"
#include "World/OGWorldTimeService.h"

/**
 * Authoritative Territory-claim control operations.
 *
 * Physical ownership/control is resolved from normalized claims. Legacy
 * Territory ruler/control fields are presentation caches only after schema 0008.
 * The five-day deadline is supplied in canonical world ticks by the authoritative
 * calendar/time layer; this service never invents a day-to-tick ratio.
 */
class OFFLINEGAME_API FOGTerritoryControlService
{
public:
    explicit FOGTerritoryControlService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    bool EvaluateEffectiveControl(
        const FOGEntityId& TerritoryId,
        int64 WorldTick,
        FOGTerritoryEffectiveControlResult& OutResult,
        FString& OutError) const;

    /** Direct effective holdings and still-reclaimable claims only. A
     * personal designation is not the shared Territory's ownership cache.
     * Active claims precede any older grace claim for the same place. */
    bool ListRetainedHoldings(const FOGEntityId& RulerId,int64 WorldTick,
        TArray<FOGTerritoryClaimRecord>& OutClaims,FOGEntityId& OutMainTerritory,FString& OutError) const;

    bool BeginDisplacement(
        const FOGEntityId& ClaimId,
        int64 WorldTick,
        int64 FiveDayReclaimDeadlineWorldTick,
        FString& OutError);

    bool ExpireReclamationIfDue(
        const FOGEntityId& ClaimId,
        int64 WorldTick,
        bool& bOutExpired,
        FString& OutError);

    bool ListActiveClaimsForLocation(
        const FOGEntityId& LocationId,
        TArray<FOGTerritoryClaimRecord>& OutClaims,
        FString& OutError, int64 AsOfWorldTick = MAX_int64) const;

    /** Prove effective, uncontested Location control across every current
     * Territory membership. A valid RequiredTerritoryId binds the owned holding. */
    bool HasSecuredControlAtLocation(
        const FOGEntityId& LocationId, const FOGEntityId& RulerId,
        const FOGEntityId& RequiredTerritoryId, int64 WorldTick, bool& bOutSecured, FString& OutError) const;

    /** Resolve explicit current Location membership only. Missing, foreign
     * or ambiguous effective control is not an error and grants no proof. */
    bool FindUniqueEffectiveTerritoryAtLocation(
        const FOGEntityId& LocationId, const FOGEntityId& RulerId,
        int64 WorldTick, FOGEntityId& OutTerritoryId, FString& OutError) const;

    /**
     * Deterministically chooses one currently effective Territory for World Mode
     * anchoring. Main Territory wins, then oldest claim, then stable ID.
     * No result is not an error: permanent gacha access can outlive all Territory.
     */
    bool FindPreferredEffectiveTerritoryForRuler(
        const FOGEntityId& RulerId,
        int64 WorldTick,
        FOGEntityId& OutTerritoryId,
        FString& OutError) const;

    /**
     * Performs the explicit first World Mode roster-anchoring step after the
     * owning Ruler has reached effective controlled Territory. Acquisition alone
     * never anchors/spawns a Manifestation.
     */
    bool AnchorManifestationForWorldMode(
        const FOGEntityId& RulerId,
        const FOGEntityId& ManifestationId,
        int64 WorldTick,
        FOGEntityId& OutTerritoryId,
        FString& OutError);

    // Use this for a physical return route; the exact published Location
    // must independently prove first anchoring. Existing anchors are retained.
    bool AnchorManifestationAtWorldLocation(
        const FOGEntityId& RulerId, const FOGEntityId& ManifestationId,
        const FOGEntityId& LocationId, int64 WorldTick,
        FOGEntityId& OutTerritoryId, FString& OutError);

    /** Applies only an actual persisted engagement, mission, Project, diplomacy
     * or authored strategic outcome. UI ownership declarations are not evidence. */
    bool ApplyResolvedOutcome(const FOGEntityId& SourceEventId,int32 OutcomeOrdinal,
        int64 WorldTick,const FOGCalendarElapsedResolver& CalendarResolver,
        FOGTerritoryClaimRecord& OutClaim,FString& OutError);
    bool ResolveAcquisition(const FOGEntityId& RulerId,const FOGEntityId& TerritoryId,
        const FOGContentId& DefinitionId,const FOGEntityId& SourceEventId,const FOGEntityId& RequestId,
        int64 WorldTick,FOGTerritoryClaimRecord& OutClaim,FString& OutError);
    bool RefreshReclamationWindows(int64 WorldTick,const FOGCalendarElapsedResolver& CalendarResolver,
        TArray<FOGEntityId>& OutAffectedRulers,FString& OutError);

private:
    bool RefreshTerritoryProjection(const FOGEntityId& TerritoryId,int64 WorldTick,FString& OutError);
    friend class FOGFoundationStrategicRuntime;
    friend class FOGVerticalSliceScenarioHarness;
#if WITH_DEV_AUTOMATION_TESTS
    friend class FOGTerritoryReclamationAndSovereigntyTest;
#endif
    // Fixture-only deadline transition. Production reclamation will require
    // its actual regained-control producer, not ownership plus elapsed time.
    bool ReclaimTerritory(
        const FOGEntityId& ClaimId,
        int64 WorldTick,
        FString& OutError);

    bool AnchorManifestation(
        const FOGEntityId& RulerId, const FOGEntityId& ManifestationId,
        const FOGEntityId* PhysicalLocationId, int64 WorldTick,
        FOGEntityId& OutTerritoryId, FString& OutError);

    static bool IsEffectiveState(FName ControlState);

    IOGWorldStore& Store;
};
