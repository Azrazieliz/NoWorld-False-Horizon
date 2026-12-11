#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "Progression/OGProgressionRecords.h"

/**
 * Data-driven Existence/Power Rank state.
 *
 * Rank ordering/coefficients live in validated content/tuning data. This service
 * deliberately does not compare Rank content IDs lexically or encode the named
 * ladder as a C++ enum.
 */
class OFFLINEGAME_API FOGRankService
{
public:
    explicit FOGRankService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    bool SetRankState(
        const FOGEntityRankStateRecord& State,
        FString& OutError);

    bool ResolveEffectiveRank(
        const FOGEntityId& EntityId,
        bool& bOutFound,
        FOGResolvedRankProjection& OutProjection,
        FString& OutError) const;

    /** Validate the same observation clock for a Rank row already acquired in a scoped projection. */
    static bool ValidateObservationTick(const FOGEntityRankStateRecord& State,int64 Tick,FString& OutError);

    bool ResolveEffectiveRankAt(const FOGEntityId& EntityId, int64 WorldTick, bool& bOutFound,
        FOGResolvedRankProjection& OutProjection, FString& OutError) const;

private:
    bool ResolveEffectiveRankImpl(const FOGEntityId& EntityId, const int64* WorldTick, bool& bOutFound,
        FOGResolvedRankProjection& OutProjection, FString& OutError) const;
    IOGWorldStore& Store;
};
