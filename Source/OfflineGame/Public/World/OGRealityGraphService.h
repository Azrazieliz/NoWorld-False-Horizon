#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGRealityTimeRecords.h"
#include "World/OGWorldTimeService.h"

/**
 * Persistent reality graph and Junction lifecycle.
 *
 * World Rank identities/order and Junction requirements remain content data.
 * This service preserves causal graph integrity without inventing progression
 * gates or a fixed final cosmological hierarchy.
 */
class OFFLINEGAME_API FOGRealityGraphService
{
public:
    explicit FOGRealityGraphService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    bool SaveRealityNode(
        const FOGRealityNodeRecord& Reality,
        int64 CreatedWorldTick,
        FString& OutError);

    bool SaveJunction(
        const FOGJunctionRecord& Junction,
        int64 CreatedWorldTick,
        FString& OutError);

    bool SetWorldRank(
        const FOGEntityId& RealityId,
        const FOGContentId& NewWorldRankId,
        int64 WorldTick,
        const FString& ProvenanceJson,
        FString& OutError);

    bool OpenJunction(
        const FOGEntityId& JunctionId,
        int64 WorldTick,
        bool bRequirementsSatisfied,
        FString& OutError);

    bool CloseJunction(
        const FOGEntityId& JunctionId,
        int64 WorldTick,
        FName Reason,
        FString& OutError);

    /** Independent installed geography admission never grants sovereignty. */
    bool AdmitTerritorialGeography(const FOGContentId& DefinitionId,int64 WorldTick,FString& OutError);
    bool BindLocationRealityTime(const FOGEntityId& LocationId,const FOGEntityId& RealityId,
        const FOGEntityId& TimeDomainId,const FOGEntityId& ProvenanceEventId,int64 WorldTick,FString& OutError);
    bool ResolveLocationRealityTime(const FOGEntityId& LocationId,int64 WorldTick,
        FOGEntityId& OutRealityId,FOGEntityId& OutTimeDomainId,FString& OutError) const;
    bool ResolveLocalDurationDeadline(const FOGEntityId& LocationId,int64 StartWorldTick,
        FName DurationKind,int32 DurationCount,bool bStrictlyMoreThan,
        const FOGCalendarElapsedResolver& CalendarResolver,int64& OutDeadline,FString& OutError) const;
    /** Expansion, contraction, division and consolidation consume geographical
     * changes from a canonical producer's receipt, preserving prior history. */
    bool ApplyGeographyOutcome(const FOGEntityId& SourceEventId,int32 OutcomeOrdinal,
        int64 WorldTick,FString& OutError);

private:
    IOGWorldStore& Store;
};
