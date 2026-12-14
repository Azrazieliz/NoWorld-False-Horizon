#include "World/OGWorldTimeService.h"

#include "Algo/Reverse.h"

#include "Math/OGCheckedTimeProjection.h"
#include "World/OGFixedDayCalendarDefinition.h"

namespace OGWorldTimeDeadlines
{
// Back-project a lower bound through one positive-rate mapping. Do not combine
// ratios: every intermediate domain truncates towards zero, even before its epoch.
// A lower bound below the signed range includes all representable parents. A
// bound above it has no witness in this mapping, but a later mapping may have one.
bool ParentLowerBound(const FOGTimeDomainRecord& Domain,int64 Local,int64& Parent)
{
    using U=std::uint64_t;
    constexpr U Bias=U(1)<<63;
    constexpr U Max=std::numeric_limits<U>::max();
    const U Numerator=static_cast<U>(Domain.RateNumerator);
    const U Denominator=static_cast<U>(Domain.RateDenominator);
    const U Epoch=static_cast<U>(Domain.ParentEpochTick)^Bias;
    const bool Positive=Local>Domain.LocalEpochTick;
    const U Gap=Positive ? static_cast<U>(Local)-static_cast<U>(Domain.LocalEpochTick)
                         : static_cast<U>(Domain.LocalEpochTick)-static_cast<U>(Local);
    // For a non-positive target offset -m all negative offsets satisfying
    // floor(abs(delta)*N/D) <= m qualify. The first *excluded* magnitude is
    // ceil((m+1)*D/N); this is what preserves the whole plateau around zero.
    if (!Positive && Gap==Max) { Parent=MIN_int64; return true; }
    const U Units=Positive ? Gap : Gap+1;
    U Magnitude=0;
    if (!OGCheckedTimeProjection::TryMulDiv(Units,Denominator,Numerator,Magnitude))
    {
        if (Positive) return false;
        Parent=MIN_int64; return true;
    }
    const bool Exact=Units%(Numerator/std::gcd(Numerator,Denominator))==0;
    U Position=0;
    if (Positive)
    {
        if (Magnitude>Max-Epoch || (!Exact && Magnitude==Max-Epoch)) return false;
        Position=Epoch+Magnitude+(Exact?0:1);
    }
    else
    {
        if (Exact) --Magnitude; // ceil(x)-1 without an overflowing intermediate.
        Position=Magnitude>Epoch ? 0 : Epoch-Magnitude;
    }
    Parent=Position>=Bias ? static_cast<int64>(Position-Bias) : MIN_int64+static_cast<int64>(Position);
    return true;
}
}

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
            // A child can move to a known lineage sooner than its current
            // missing parent becomes observable. Only resume at a recorded
            // change; the unknown interval contributes no elapsed time.
            for (const auto& Child:OutRootToLeaf)
            {
                TOptional<int64> Change;
                if (!Store.TryReadNextTimeDomainMappingTick(Child.TimeDomainId,CanonicalTick,Change,OutError))
                { OutRootToLeaf.Reset(); return false; }
                if (Change.IsSet() && (NextKnownTick==INDEX_NONE || Change.GetValue()<NextKnownTick))
                    NextKnownTick=Change.GetValue();
            }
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

bool FOGWorldTimeService::ResolveLocalDeadline(const FOGEntityId& TimeDomainId,int64 Start,
    EDeadlineBasis Basis,int64 LocalValue,int64& OutCanonicalTick,FString& OutError) const
{
    OutError.Reset();
    if (Start<0 || (Basis==EDeadlineBasis::ElapsedTicks && LocalValue<0) ||
        (Basis!=EDeadlineBasis::ElapsedTicks && Basis!=EDeadlineBasis::AbsoluteTick))
    { OutError=TEXT("Local deadline requires canonical chronology and an exact nonnegative duration or absolute coordinate."); return false; }
    int64 Cursor=Start,Target=LocalValue;
    TArray<FOGTimeDomainRecord> Chain;
    for (;;)
    {
        int64 KnownTick=INDEX_NONE;
        if (!BuildHistoricalDomainChain(TimeDomainId,Cursor,Chain,KnownTick,OutError)) return false;
        if (Chain.IsEmpty())
        { OutError=TEXT("No retained Time Domain mapping proves this requested canonical tick."); return false; }
        for (const auto& Domain:Chain)
            if (Domain.CreatedWorldTick<0 || Domain.CreatedWorldTick>Cursor)
            { OutError=TEXT("Local time cannot precede creation of its canonical Time Domain hierarchy."); return false; }
        int64 Here=0;
        if (!ProjectDomainChain(Chain,Cursor,Here,OutError)) return false;
        if (Cursor==Start && Basis==EDeadlineBasis::ElapsedTicks)
        {
            if (Here>MAX_int64-LocalValue)
            { OutError=TEXT("Local deadline exceeds its persisted signed time representation."); return false; }
            Target=Here+LocalValue;
        }
        if (Here>=Target) { OutCanonicalTick=Cursor; return true; }

        // Only the current root-to-leaf chain is stable up to the first change
        // in any ancestor. Never binary-search across a reparent or epoch jump.
        TOptional<int64> Boundary;
        for (const auto& Domain:Chain)
        {
            TOptional<int64> Change;
            if (!Store.TryReadNextTimeDomainMappingTick(Domain.TimeDomainId,Cursor,Change,OutError)) return false;
            if (!Change.IsSet()) continue;
            if (Change.GetValue()<=Cursor)
            { OutError=TEXT("Retained Time Domain history is not strictly ordered."); return false; }
            if (!Boundary.IsSet() || Change.GetValue()<Boundary.GetValue()) Boundary=Change.GetValue();
        }
        int64 Candidate=Target;
        bool Representable=true;
        for (int32 I=Chain.Num()-1;I>=0;--I)
        {
            if (!OGWorldTimeDeadlines::ParentLowerBound(Chain[I],Candidate,Candidate))
            { Representable=false; break; }
        }
        if (Representable && (!Boundary.IsSet() || Candidate<Boundary.GetValue()))
        {
            if (Candidate<=Cursor)
            { OutError=TEXT("The projected local deadline is inconsistent with its initial coordinate."); return false; }
            // A rapid intermediate clock can skip a coordinate or overflow.
            // Require the actual first crossing, never a saturated estimate.
            int64 Before=0,Reached=0;
            if (!ProjectDomainChain(Chain,Candidate-1,Before,OutError) ||
                !ProjectDomainChain(Chain,Candidate,Reached,OutError)) return false;
            if (Before>=Target || Reached<Target)
            { OutError=TEXT("The Time Domain chain did not witness the first deadline crossing."); return false; }
            OutCanonicalTick=Candidate; return true;
        }
        if (!Boundary.IsSet())
        { OutError=TEXT("The current local time mapping cannot reach the authored deadline."); return false; }
        // Reject an unrepresentable interval rather than jumping over it to a
        // replacement mapping which happens to admit the requested coordinate.
        int64 Last=0;
        if (!ProjectDomainChain(Chain,Boundary.GetValue()-1,Last,OutError)) return false;
        if (Last>=Target)
        { OutError=TEXT("A local deadline was crossed before its proposed mapping boundary."); return false; }
        Cursor=Boundary.GetValue();
    }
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
    TOptional<int64> Boundary;
    if (!FindProvenCalendarTick(TimeDomainId,StartCanonicalWorldTick,EndCanonicalWorldTick,EndCanonicalWorldTick,
        DurationKind,DurationCount,bStrictlyMoreThan,Resolver,Boundary,OutError)) return false;
    bOutElapsed=Boundary.IsSet();
    return true;
}

bool FOGWorldTimeService::ResolveCalendarDeadline(const FOGEntityId& TimeDomainId,int64 Start,int64 Earliest,
    FName DurationKind,int32 DurationCount,bool bStrictlyMoreThan,
    const FOGCalendarElapsedResolver& Resolver,int64& OutDeadline,FString& OutError) const
{
    TOptional<int64> Boundary;
    if (!FindProvenCalendarTick(TimeDomainId,Start,Earliest,MAX_int64,DurationKind,DurationCount,
        bStrictlyMoreThan,Resolver,Boundary,OutError)) return false;
    if (!Boundary.IsSet())
    { OutError=TEXT("Local calendar duration has no representable proven canonical deadline."); return false; }
    OutDeadline=Boundary.GetValue(); return true;
}

bool FOGWorldTimeService::FindProvenCalendarTick(const FOGEntityId& TimeDomainId,int64 StartCanonicalWorldTick,
    int64 Earliest,int64 EndCanonicalWorldTick,FName DurationKind,int32 DurationCount,bool bStrictlyMoreThan,
    const FOGCalendarElapsedResolver& Resolver,TOptional<int64>& OutTick,FString& OutError) const
{
    OutTick.Reset();
    OutError.Reset();

    if (StartCanonicalWorldTick < 0 || Earliest<StartCanonicalWorldTick || EndCanonicalWorldTick<Earliest ||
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
    for (;;)
    {
        TOptional<int64> Boundary;
        if (Cursor<EndCanonicalWorldTick) for (const auto& Domain:Chain)
        {
            TOptional<int64> Change;
            if (!Store.TryReadNextTimeDomainMappingTick(Domain.TimeDomainId,Cursor,Change,OutError)) return false;
            if (Change.IsSet() && Change.GetValue()<=EndCanonicalWorldTick &&
                (!Boundary.IsSet() || Change.GetValue()<Boundary.GetValue())) Boundary=Change.GetValue();
        }
        if (Boundary.IsSet() && Boundary.GetValue()<=Cursor)
        { OutError=TEXT("Retained Time Domain history is not strictly ordered."); return false; }
        const int64 Last=Boundary.IsSet()?Boundary.GetValue()-1:EndCanonicalWorldTick;
        if (Last>=Earliest)
        {
            if (!CalendarId.IsValid())
            { OutError=TEXT("Calendar-duration query requires an authored calendar."); return false; }
            FOGCalendarElapsedQuery Query;
            Query.CalendarId=CalendarId; Query.StartLocalTick=StartLocalTick;
            Query.DurationKind=DurationKind; Query.DurationCount=DurationCount;
            Query.bStrictlyMoreThan=bStrictlyMoreThan;
            // A calendar predicate is monotone only inside one retained
            // mapping. No SQL or mutable ancestry is re-read by the probes.
            const auto Probe=[&](int64 At,bool& Reached,FString& ProjectionError)
            {
                ProjectionError.Reset(); Reached=false;
                if (!ProjectDomainChain(Chain,At,Query.EndLocalTick,ProjectionError)) return true;
                return EvaluateCalendar(Query,Resolver,Reached,OutError);
            };
            int64 Low=FMath::Max(Cursor,Earliest);
            bool Reached=false; FString ProjectionError;
            if (!Probe(Low,Reached,ProjectionError)) return false;
            if (!ProjectionError.IsEmpty()) { OutError=MoveTemp(ProjectionError); return false; }
            if (Reached) { OutTick=Low; return true; }
            int64 Step=1;
            while (Low<Last)
            {
                int64 High=Step>Last-Low ? Last : Low+Step;
                if (!Probe(High,Reached,ProjectionError)) return false;
                if (!Reached && ProjectionError.IsEmpty())
                {
                    Low=High; Step=Step>MAX_int64/2 ? MAX_int64 : Step*2;
                    continue;
                }
                // An overflowing probe can bracket a valid earlier result.
                // Narrow it, but never accept overflow as elapsed time.
                FString UpperError=MoveTemp(ProjectionError);
                while (High-Low>1)
                {
                    const int64 Middle=Low+(High-Low)/2;
                    if (!Probe(Middle,Reached,ProjectionError)) return false;
                    if (Reached || !ProjectionError.IsEmpty())
                    { High=Middle; UpperError=MoveTemp(ProjectionError); }
                    else Low=Middle;
                }
                if (!UpperError.IsEmpty()) { OutError=MoveTemp(UpperError); return false; }
                OutTick=High; return true;
            }
        }
        if (!Boundary.IsSet()) return true;
        const int64 OldBoundary=Boundary.GetValue();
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
}

bool FOGWorldTimeService::EvaluateCalendar(const FOGCalendarElapsedQuery& Query,const FOGCalendarElapsedResolver& Resolver,
    bool& bOutElapsed,FString& OutError)
{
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
