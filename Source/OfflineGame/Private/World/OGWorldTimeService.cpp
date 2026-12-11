#include "World/OGWorldTimeService.h"

#include "Algo/Reverse.h"

#include "Math/OGCheckedTimeProjection.h"
#include "World/OGFixedDayCalendarDefinition.h"

bool FOGWorldTimeService::SaveTimeDomain(
    const FOGTimeDomainRecord& Domain,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!Domain.TimeDomainId.IsValid() ||
        Domain.RateNumerator <= 0 ||
        Domain.RateDenominator <= 0 ||
        CreatedWorldTick < 0)
    {
        OutError =
            TEXT("Time Domain save request is invalid.");
        return false;
    }

    if (Domain.ParentTimeDomainId.IsValid())
    {
        TSet<FOGEntityId> Visited;
        FOGEntityId Cursor =
            Domain.ParentTimeDomainId;

        while (Cursor.IsValid())
        {
            if (Cursor ==
                Domain.TimeDomainId)
            {
                OutError =
                    TEXT("Time Domain hierarchy would create a cycle.");
                return false;
            }

            if (Visited.Contains(Cursor))
            {
                OutError =
                    TEXT("Existing Time Domain hierarchy already contains a cycle.");
                return false;
            }

            Visited.Add(Cursor);

            bool bFound = false;
            FOGTimeDomainRecord Parent;
            if (!Store.TryReadTimeDomain(
                    Cursor,
                    bFound,
                    Parent,
                    OutError))
            {
                return false;
            }

            if (!bFound)
            {
                OutError =
                    TEXT("Time Domain parent does not exist.");
                return false;
            }

            Cursor =
                Parent.ParentTimeDomainId;
        }
    }

    return Store.UpsertTimeDomain(
        Domain,
        CreatedWorldTick,
        OutError);
}

bool FOGWorldTimeService::BuildHistoricalDomainChain(const FOGEntityId& TimeDomainId,int64 CanonicalTick,
    TArray<FOGTimeDomainRecord>& OutRootToLeaf,int64& NextKnownTick,FString& OutError) const
{
    OutRootToLeaf.Reset(); NextKnownTick=INDEX_NONE; OutError.Reset();
    if (!TimeDomainId.IsValid() || CanonicalTick<0)
    { OutError=TEXT("Time projection requires an exact Time Domain and canonical tick."); return false; }
    TSet<FOGEntityId> Visited;
    auto Cursor=TimeDomainId;
    while (Cursor.IsValid())
    {
        if (Visited.Contains(Cursor))
        { OutError=TEXT("Historical Time Domain hierarchy contains a cycle."); OutRootToLeaf.Reset(); return false; }
        Visited.Add(Cursor);
        FOGTimeDomainRecord Domain; int64 MappingTick=INDEX_NONE;
        if (!Store.TryReadTimeDomainMappingAt(Cursor,CanonicalTick,Domain,MappingTick,OutError))
        { OutRootToLeaf.Reset(); return false; }
        if (MappingTick==INDEX_NONE || MappingTick>CanonicalTick)
        {
            NextKnownTick=MappingTick;
            OutRootToLeaf.Reset();
            return true;
        }
        if (Domain.TimeDomainId!=Cursor)
        { OutError=TEXT("Historical Time Domain mapping lost its exact authority."); OutRootToLeaf.Reset(); return false; }
        Cursor=Domain.ParentTimeDomainId;
        OutRootToLeaf.Add(MoveTemp(Domain));
    }
    Algo::Reverse(OutRootToLeaf);
    return true;
}

bool FOGWorldTimeService::ProjectDomainChain(const TArray<FOGTimeDomainRecord>& Chain,int64 CanonicalTick,
    int64& OutLocalTick,FString& OutError)
{
    OutLocalTick=CanonicalTick;
    for (const auto& Domain:Chain)
    {
        int64 Next=0;
        if (!ProjectOneDomain(Domain,OutLocalTick,Next,OutError)) return false;
        OutLocalTick=Next;
    }
    return true;
}

bool FOGWorldTimeService::ProjectOneDomain(
    const FOGTimeDomainRecord& Domain,
    int64 ParentTick,
    int64& OutLocalTick,
    FString& OutError)
{
    if (Domain.RateNumerator <= 0 ||
        Domain.RateDenominator <= 0)
    {
        OutError =
            TEXT("Time Domain has an invalid rational rate.");
        return false;
    }

    if (!OGCheckedTimeProjection::TryProject(ParentTick,Domain.ParentEpochTick,
            Domain.LocalEpochTick,Domain.RateNumerator,Domain.RateDenominator,OutLocalTick))
    {
        OutError=TEXT("Exact local Time Domain tick exceeds the current persisted signed representation.");
        return false;
    }

    return true;
}

bool FOGWorldTimeService::ProjectCanonicalTick(
    const FOGEntityId& TimeDomainId,
    int64 CanonicalWorldTick,
    FOGLocalTimeProjection& OutProjection,
    FString& OutError) const
{
    OutProjection =
        FOGLocalTimeProjection();
    OutError.Reset();

    if (CanonicalWorldTick < 0)
    {
        OutError =
            TEXT("Canonical world tick cannot be negative.");
        return false;
    }

    TArray<FOGTimeDomainRecord> Chain;
    int64 NextKnownTick=INDEX_NONE;
    if (!BuildHistoricalDomainChain(TimeDomainId,CanonicalWorldTick,Chain,NextKnownTick,OutError)) return false;
    if (Chain.IsEmpty())
    { OutError=TEXT("No retained Time Domain mapping proves this requested canonical tick."); return false; }
    for (const auto& Domain:Chain)
        if (Domain.CreatedWorldTick < 0 || Domain.CreatedWorldTick > CanonicalWorldTick)
        { OutError=TEXT("Local time cannot precede creation of its canonical Time Domain hierarchy."); return false; }
    int64 CurrentTick=0;
    if (!ProjectDomainChain(Chain,CanonicalWorldTick,CurrentTick,OutError)) return false;

    OutProjection.TimeDomainId =
        TimeDomainId;
    OutProjection.CanonicalWorldTick =
        CanonicalWorldTick;
    OutProjection.LocalTick =
        CurrentTick;

    if (!Chain.IsEmpty())
    {
        OutProjection.CalendarId =
            Chain.Last().CalendarId;
    }

    return true;
}

bool FOGWorldTimeService::HasStrictlyMoreThanCalendarDuration(
    const FOGEntityId& TimeDomainId,
    int64 StartCanonicalWorldTick,
    int64 EndCanonicalWorldTick,
    FName DurationKind,
    int32 DurationCount,
    const FOGCalendarElapsedResolver& Resolver,
    bool& bOutElapsed,
    FString& OutError) const
{
    return HasCalendarDuration(TimeDomainId, StartCanonicalWorldTick, EndCanonicalWorldTick,
        DurationKind, DurationCount, true, Resolver, bOutElapsed, OutError);
}

bool FOGWorldTimeService::HasCalendarDuration(
    const FOGEntityId& TimeDomainId, int64 StartCanonicalWorldTick, int64 EndCanonicalWorldTick,
    FName DurationKind, int32 DurationCount, bool bStrictlyMoreThan,
    const FOGCalendarElapsedResolver& Resolver, bool& bOutElapsed, FString& OutError) const
{
    bOutElapsed = false;
    OutError.Reset();

    if (StartCanonicalWorldTick < 0 ||
        EndCanonicalWorldTick <
            StartCanonicalWorldTick ||
        DurationKind.IsNone() ||
        DurationCount <= 0)
    {
        OutError =
            TEXT("Calendar-duration query is invalid.");
        return false;
    }

    auto ReadProvenChain=[&](int64& Cursor,TArray<FOGTimeDomainRecord>& Chain)
    {
        for (;;)
        {
            int64 NextKnownTick=INDEX_NONE;
            if (!BuildHistoricalDomainChain(TimeDomainId,Cursor,Chain,NextKnownTick,OutError)) return false;
            if (!Chain.IsEmpty() || NextKnownTick==INDEX_NONE || NextKnownTick>EndCanonicalWorldTick) return true;
            if (NextKnownTick<=Cursor)
            { OutError=TEXT("Retained Time Domain history cannot establish a causal frontier."); return false; }
            Cursor=NextKnownTick;
        }
    };
    int64 Cursor=StartCanonicalWorldTick;
    TArray<FOGTimeDomainRecord> Chain;
    if (!ReadProvenChain(Cursor,Chain)) return false;
    if (Chain.IsEmpty()) return true; // No duration can be proved yet; do not reset territory continuity.
    int64 StartLocalTick=0;
    if (!ProjectDomainChain(Chain,Cursor,StartLocalTick,OutError)) return false;
    FOGContentId CalendarId=Chain.Last().CalendarId;
    while (Cursor<EndCanonicalWorldTick)
    {
        TOptional<int64> Boundary;
        for (const auto& Domain:Chain)
        {
            TOptional<int64> Change;
            if (!Store.TryReadNextTimeDomainMappingTick(Domain.TimeDomainId,Cursor,Change,OutError)) return false;
            if (Change.IsSet() && Change.GetValue()<=EndCanonicalWorldTick &&
                (!Boundary.IsSet() || Change.GetValue()<Boundary.GetValue())) Boundary=Change.GetValue();
        }
        if (!Boundary.IsSet()) break;
        const int64 OldBoundary=Boundary.GetValue();
        if (OldBoundary<=Cursor)
        { OutError=TEXT("Retained Time Domain history is not strictly ordered."); return false; }
        int64 BoundaryLocal=0,ReopenedLocal=0;
        if (!ProjectDomainChain(Chain,OldBoundary,BoundaryLocal,OutError)) return false;
        TArray<FOGTimeDomainRecord> Reopened;
        Cursor=OldBoundary;
        if (!ReadProvenChain(Cursor,Reopened)) return false;
        if (Reopened.IsEmpty()) return true;
        if (!ProjectDomainChain(Reopened,Cursor,ReopenedLocal,OutError)) return false;
        // A coordinate jump, unknown interval or different calendar cannot
        // supply elapsed qualification time. Retain the proven suffix only.
        if (Cursor!=OldBoundary || BoundaryLocal!=ReopenedLocal || Reopened.Last().CalendarId!=CalendarId)
        {
            StartLocalTick=ReopenedLocal;
            CalendarId=Reopened.Last().CalendarId;
        }
        Chain=MoveTemp(Reopened);
    }
    if (!CalendarId.IsValid())
    { OutError=TEXT("Calendar-duration query requires an authored calendar."); return false; }
    int64 EndLocalTick=0;
    if (!ProjectDomainChain(Chain,EndCanonicalWorldTick,EndLocalTick,OutError)) return false;

    FOGCalendarElapsedQuery Query;
    Query.CalendarId=CalendarId;
    Query.StartLocalTick=StartLocalTick;
    Query.EndLocalTick=EndLocalTick;
    Query.DurationKind =
        DurationKind;
    Query.DurationCount =
        DurationCount;
    Query.bStrictlyMoreThan = bStrictlyMoreThan;

    if (Resolver) return Resolver(Query, bOutElapsed, OutError);

    // Reuse the installed immutable definition for this exact projected ID.
    // No static default or diagnostic calendar may replace missing world data.
    auto* Library = IsInGameThread() ? UOGDefinitionLibrary::Get() : nullptr;
    const auto* Definition = Library ? Cast<UOGFixedDayCalendarDefinition>(
        Library->Resolve(UOGFixedDayCalendarDefinition::SystemId(), Query.CalendarId)) : nullptr;
    if (!Definition || Definition->DefinitionId != Query.CalendarId)
    {
        OutError = TEXT("The selected Time Domain has no admitted native fixed-day calendar definition.");
        return false;
    }
    if (!Definition->ValidateDefinition(OutError)) return false;
    const auto InstalledResolver = MakeFixedDayCalendarResolver(
        Query.CalendarId, Definition->LocalTicksPerDay, Definition->DaysPerMonth);
    return InstalledResolver(Query, bOutElapsed, OutError);
}


FOGCalendarElapsedResolver FOGWorldTimeService::MakeFixedDayCalendarResolver(
    const FOGContentId& CalendarId, int64 LocalTicksPerDay, int64 DaysPerMonth)
{
    return [CalendarId, LocalTicksPerDay, DaysPerMonth](const FOGCalendarElapsedQuery& Query,
        bool& bElapsed, FString& Error)
    {
        bElapsed = false;
        Error.Reset();
        if (!CalendarId.IsValid() || Query.CalendarId != CalendarId ||
            LocalTicksPerDay <= 0 || DaysPerMonth <= 0 || Query.DurationCount <= 0 ||
            Query.EndLocalTick < Query.StartLocalTick ||
            (Query.DurationKind != TEXT("day") && Query.DurationKind != TEXT("month")))
        {
            Error = TEXT("The bound fixed-day calendar cannot resolve this duration.");
            return false;
        }

        // Two signed local epochs can span the whole unsigned range. A
        // duration larger than that range cannot have elapsed.
        const uint64 Elapsed = static_cast<uint64>(Query.EndLocalTick) - static_cast<uint64>(Query.StartLocalTick);
        const uint64 TicksPerDay = static_cast<uint64>(LocalTicksPerDay);
        const uint64 DaysPerUnit = Query.DurationKind == TEXT("month") ? static_cast<uint64>(DaysPerMonth) : 1;
        const uint64 Count = static_cast<uint64>(Query.DurationCount);
        if (DaysPerUnit > MAX_uint64 / TicksPerDay) return true;
        const uint64 TicksPerUnit = DaysPerUnit * TicksPerDay;
        if (Count > MAX_uint64 / TicksPerUnit) return true;
        const uint64 Threshold = Count * TicksPerUnit;
        bElapsed = Query.bStrictlyMoreThan ? Elapsed > Threshold : Elapsed >= Threshold;
        return true;
    };
}
