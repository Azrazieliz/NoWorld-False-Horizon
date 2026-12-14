#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGRealityTimeRecords.h"

struct FOGCalendarElapsedQuery
{
    FOGContentId CalendarId;
    int64 StartLocalTick = 0;
    int64 EndLocalTick = 0;
    FName DurationKind = NAME_None;
    int32 DurationCount = 1;
    bool bStrictlyMoreThan = true;
};

using FOGCalendarElapsedResolver =
    TFunction<bool(
        const FOGCalendarElapsedQuery& Query,
        bool& bOutElapsed,
        FString& OutError)>;

/**
 * Deterministic canonical->local world-time projection.
 *
 * Calendar lengths and time ratios are content data. This service owns only
 * rational projection, hierarchy/cycle validation and resolver handoff.
 */
class OFFLINEGAME_API FOGWorldTimeService
{
public:
    explicit FOGWorldTimeService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    bool SaveTimeDomain(
        const FOGTimeDomainRecord& Domain,
        int64 CreatedWorldTick,
        FString& OutError);

    bool ProjectCanonicalTick(
        const FOGEntityId& TimeDomainId,
        int64 CanonicalWorldTick,
        FOGLocalTimeProjection& OutProjection,
        FString& OutError) const;

    enum class EDeadlineBasis : uint8 { ElapsedTicks, AbsoluteTick };

    /** First representable canonical tick at or after Start whose projected local
     * coordinate reaches the target. A duration is relative to the exact starting
     * coordinate; this is deliberately not the calendar-continuity predicate. */
    bool ResolveLocalDeadline(const FOGEntityId& TimeDomainId,int64 Start,EDeadlineBasis Basis,
        int64 LocalValue,int64& OutCanonicalTick,FString& OutError) const;

    /** Binds one exact authored identity and fixed-day descriptor. Other
     * calendar grammars may supply their own existing resolver callback. */
    static FOGCalendarElapsedResolver MakeFixedDayCalendarResolver(
        const FOGContentId& CalendarId, int64 LocalTicksPerDay, int64 DaysPerMonth);

    /** Prove elapsed local calendar time from exact retained ancestry and continuous mapping history. */
    bool HasCalendarDuration(
        const FOGEntityId& TimeDomainId, int64 StartCanonicalWorldTick, int64 EndCanonicalWorldTick,
        FName DurationKind, int32 DurationCount, bool bStrictlyMoreThan,
        const FOGCalendarElapsedResolver& Resolver, bool& bOutElapsed, FString& OutError) const;

    /** First provable elapsed boundary no earlier than Earliest. The start
     * still owns the history; Earliest cannot manufacture a new origin. */
    bool ResolveCalendarDeadline(const FOGEntityId& TimeDomainId,int64 Start,int64 Earliest,
        FName DurationKind,int32 DurationCount,bool bStrictlyMoreThan,
        const FOGCalendarElapsedResolver& Resolver,int64& OutDeadline,FString& OutError) const;

    bool HasStrictlyMoreThanCalendarDuration(
        const FOGEntityId& TimeDomainId,
        int64 StartCanonicalWorldTick,
        int64 EndCanonicalWorldTick,
        FName DurationKind,
        int32 DurationCount,
        const FOGCalendarElapsedResolver& Resolver,
        bool& bOutElapsed,
        FString& OutError) const;

private:
    bool FindProvenCalendarTick(const FOGEntityId& TimeDomainId,int64 StartCanonicalWorldTick,
        int64 Earliest,int64 EndCanonicalWorldTick,FName DurationKind,int32 DurationCount,bool bStrictlyMoreThan,
        const FOGCalendarElapsedResolver& Resolver,TOptional<int64>& OutTick,FString& OutError) const;
    static bool EvaluateCalendar(const FOGCalendarElapsedQuery& Query,const FOGCalendarElapsedResolver& Resolver,
        bool& bOutElapsed,FString& OutError);
    bool BuildHistoricalDomainChain(const FOGEntityId& TimeDomainId,int64 CanonicalTick,
        TArray<FOGTimeDomainRecord>& OutRootToLeaf,int64& NextKnownTick,FString& OutError) const;
    static bool ProjectDomainChain(const TArray<FOGTimeDomainRecord>& Chain,int64 CanonicalTick,
        int64& OutLocalTick,FString& OutError);

    static bool ProjectOneDomain(
        const FOGTimeDomainRecord& Domain,
        int64 ParentTick,
        int64& OutLocalTick,
        FString& OutError);

    IOGWorldStore& Store;
};
