#include "Progression/OGRankService.h"

bool FOGRankService::SetRankState(
    const FOGEntityRankStateRecord& State,
    FString& OutError)
{
    // Ordering and historical-peak correctness require content Rank metadata;
    // callers provide the already-resolved attained/effective/peak identities.
    return Store.UpsertEntityRankState(
        State,
        OutError);
}

bool FOGRankService::ResolveEffectiveRank(
    const FOGEntityId& EntityId,
    bool& bOutFound,
    FOGResolvedRankProjection& OutProjection,
    FString& OutError) const
{
    return ResolveEffectiveRankImpl(EntityId, nullptr, bOutFound, OutProjection, OutError);
}

bool FOGRankService::ResolveEffectiveRankAt(const FOGEntityId& EntityId, int64 WorldTick, bool& bOutFound,
    FOGResolvedRankProjection& OutProjection, FString& OutError) const
{
    return ResolveEffectiveRankImpl(EntityId, &WorldTick, bOutFound, OutProjection, OutError);
}

bool FOGRankService::ResolveEffectiveRankImpl(const FOGEntityId& EntityId, const int64* WorldTick, bool& bOutFound,
    FOGResolvedRankProjection& OutProjection, FString& OutError) const
{
    bOutFound = false;
    OutProjection =
        FOGResolvedRankProjection();
    if (WorldTick && *WorldTick < 0)
    { OutError = TEXT("Rank projection requires a nonnegative canonical World tick."); return false; }

    FOGEntityRankStateRecord State;
    if (!Store.TryReadEntityRankState(
            EntityId,
            bOutFound,
            State,
            OutError))
    {
        return false;
    }

    if (!bOutFound)
    {
        return true;
    }

    if (WorldTick && (State.UpdatedWorldTick < 0 || State.UpdatedWorldTick > *WorldTick))
    {
        bOutFound = false;
        OutError = TEXT("Current Rank state cannot supply authority before its retained update.");
        return false;
    }

    if (State.EffectiveRankId.IsValid())
    {
        OutProjection.RankId =
            State.EffectiveRankId;
        OutProjection.Level =
            State.EffectiveLevel;
        OutProjection.bUsingEffectiveOverride =
            true;
    }
    else
    {
        OutProjection.RankId =
            State.AttainedRankId;
        OutProjection.Level =
            State.AttainedLevel;
        OutProjection.bUsingEffectiveOverride =
            false;
    }

    return true;
}
