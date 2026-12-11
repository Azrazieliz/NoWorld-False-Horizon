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

bool FOGWorldTimeService::BuildDomainChain(
    const FOGEntityId& TimeDomainId,
    TArray<FOGTimeDomainRecord>& OutRootToLeaf,
    FString& OutError) const
{
    OutRootToLeaf.Reset();
    OutError.Reset();

    if (!TimeDomainId.IsValid())
    {
        OutError =
            TEXT("Time projection requires a valid Time Domain ID.");
        return false;
    }

    TSet<FOGEntityId> Visited;
    FOGEntityId Cursor =
        TimeDomainId;

    while (Cursor.IsValid())
    {
        if (Visited.Contains(Cursor))
        {
            OutError =
                TEXT("Time Domain hierarchy contains a cycle.");
            OutRootToLeaf.Reset();
            return false;
        }

        Visited.Add(Cursor);

        bool bFound = false;
        FOGTimeDomainRecord Domain;
        if (!Store.TryReadTimeDomain(
                Cursor,
                bFound,
                Domain,
                OutError))
        {
            OutRootToLeaf.Reset();
            return false;
        }

        if (!bFound)
        {
            OutError =
                TEXT("Time projection references an unknown Time Domain.");
            OutRootToLeaf.Reset();
            return false;
        }

        OutRootToLeaf.Add(
            Domain);
        Cursor =
            Domain.ParentTimeDomainId;
    }

    Algo::Reverse(
        OutRootToLeaf);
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
    if (!BuildDomainChain(
            TimeDomainId,
            Chain,
            OutError))
    {
        return false;
    }

    int64 CurrentTick =
        CanonicalWorldTick;

    for (const FOGTimeDomainRecord& Domain :
         Chain)
    {
        if (Domain.CreatedWorldTick < 0 || Domain.CreatedWorldTick > CanonicalWorldTick)
        {
            OutError = TEXT("Local time cannot be projected before this canonical Time Domain hierarchy existed.");
            return false;
        }
        int64 NextTick = 0;
        if (!ProjectOneDomain(
                Domain,
                CurrentTick,
                NextTick,
                OutError))
        {
            return false;
        }

        CurrentTick =
            NextTick;
    }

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

    FOGLocalTimeProjection Start;
    FOGLocalTimeProjection End;

    if (!ProjectCanonicalTick(
            TimeDomainId,
            StartCanonicalWorldTick,
            Start,
            OutError) ||
        !ProjectCanonicalTick(
            TimeDomainId,
            EndCanonicalWorldTick,
            End,
            OutError))
    {
        return false;
    }

    if (!Start.CalendarId.IsValid() ||
        Start.CalendarId !=
            End.CalendarId)
    {
        OutError =
            TEXT("Calendar-duration query requires one stable authored calendar.");
        return false;
    }

    FOGCalendarElapsedQuery Query;
    Query.CalendarId =
        Start.CalendarId;
    Query.StartLocalTick =
        Start.LocalTick;
    Query.EndLocalTick =
        End.LocalTick;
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
