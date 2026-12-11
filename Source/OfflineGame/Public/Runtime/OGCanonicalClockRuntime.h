#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGCanonicalClockState.h"
#include "World/OGWorldDirectorService.h"
#include "World/OGWorldTimeService.h"

enum class EOGCanonicalClockMode : uint8 { World, Ruler };

/** Versioned authored tuning. Source quanta are milliseconds, never calendar days. */
struct OFFLINEGAME_API FOGCanonicalClockPolicy
{
    FString PolicyId;
    int64 Version = 0;
    int64 RateDenominator = 0;
    int64 WorldRateNumerator = 0;
    int64 RulerRateNumerator = 0;
    int64 OfflineRateNumerator = 0;
    int64 TurnLocalRateDivisor = 0;
    int32 MaxDueActionsPerPump = 0;
    FOGContentId CalendarId;
    int64 LocalTicksPerDay = 0;
    int64 DaysPerMonth = 0;

    static bool LoadJsonFile(const FString& Path, FOGCanonicalClockPolicy& OutPolicy, FString& OutError);
    bool Validate(FString& OutError) const;
    /** Resolve only this policy's exact authored calendar identity. */
    FOGCalendarElapsedResolver MakeCalendarElapsedResolver() const;
};

/** Content resolver owns idempotent domain consequences and persisted Reports.
 * The dispatcher owns the root transaction for approval, activation, consequences,
 * completion and removal of the durable due entry. Resolvers may use nested store
 * savepoints, but must not close the root or publish external side effects. Keep
 * ScheduleId idempotency for historical active schedules; project committed Reports.
 */
using FOGCanonicalDueActionResolver = TFunction<bool(
    IOGWorldStore&, const FOGWorldDirectorScheduleRecord&, int64, bool, FString&, FString&)>;

struct OFFLINEGAME_API FOGCanonicalDueActionRegistration
{
    FOGEntityId ScheduleId, ScopeId;
    FName ResolverKey;
    int32 RequestedLossBps=0, MaximumLossBps=0;
    bool bCausallyLocked=false, bProtectedCollapse=false;
};

/** Core-owned clock and bounded dispatcher. Uses the same canonical store and
 * existing Director; it does not implement content selection or time projection.
 * Clock entity and due registry travel with SQLite recovery/export/import.
 */
class OFFLINEGAME_API FOGCanonicalClockRuntime
{
public:
    explicit FOGCanonicalClockRuntime(IOGWorldStore& InStore) : Store(InStore), Director(InStore) {}
    bool LoadOrCreate(const FOGCanonicalClockPolicy& Policy, int64 NowUtcMilliseconds, FString& OutError);
    bool PumpOnline(double NowMonotonicSeconds, int64 NowUtcMilliseconds, FString& OutError);
    bool CatchupOffline(int64 NowUtcMilliseconds, FString& OutError);
    bool RecordBoundary(int64 NowUtcMilliseconds, FString& OutError);
    void ResetOnlineAnchor(double NowMonotonicSeconds);
    void SetMode(EOGCanonicalClockMode InMode) { Mode = InMode; }
    void SetPaused(bool bInPaused) { bPaused = bInPaused; }
    /** True only for the exact canonical store this runtime can commit. */
    bool IsBoundToStore(const IOGWorldStore& InStore) const { return &Store == &InStore; }
    int64 GetCanonicalWorldTick() const { return bLoaded ? State.CurrentWorldTick : -1; }
    /** Existing clock observation for the currently owned historical due transaction. */
    int64 GetGameplayObservationTick() const { return bResolvingGameplayAction ? GameplayObservationTick : GetCanonicalWorldTick(); }
    bool IsResolvingGameplayAction() const { return bResolvingGameplayAction; }
    const FOGCanonicalClockPolicy& GetPolicy() const { return Policy; }
    static FOGEntityId ClockEntityId();
    void RegisterResolver(FName Key, FOGCanonicalDueActionResolver Resolver);
    /** Commits the caller's root WorldStore write and its no-new-loss due registrations together. */
    bool CommitTransactionWithDueActions(const TArray<FOGEntityId>& ScheduleIds, FName ResolverKey,
        const FOGEntityId& ScopeId, FString& OutError);
    bool CommitTransactionWithDueActions(const TArray<FOGCanonicalDueActionRegistration>& Actions,FString& OutError);
    /** A nested gameplay issuer commits its own savepoint; the dispatcher retains the root. */
    bool CommitNestedTransactionWithDueActions(const TArray<FOGEntityId>& ScheduleIds,FName ResolverKey,
        const FOGEntityId& ScopeId,FString& OutError);
    bool CommitNestedTransactionWithDueActions(const TArray<FOGCanonicalDueActionRegistration>& Actions,FString& OutError);
    /** Standalone registration owns the root transaction; use the batch API for an originating transaction. */
    bool RegisterDueAction(const FOGEntityId& ScheduleId, FName ResolverKey,
        const FOGEntityId& ScopeId, int32 RequestedLossBps, int32 MaximumLossBps,
        bool bCausallyLocked, bool bProtectedCollapse, FString& OutError);
    bool SetLocalTurnBattle(const FOGEntityId& DomainId, bool bActive, FString& OutError);

private:
    struct FDueAction
    {
        FOGEntityId ScheduleId;
        FName ResolverKey;
        FOGEntityId ScopeId;
        int32 RequestedLossBps = 0;
        int32 MaximumLossBps = 0;
        bool bCausallyLocked = false;
        bool bProtectedCollapse = false;
        /** Sequence zero identifies pending records which predate cumulative budgets. */
        TOptional<int64> OfflineCatchupInterval;
        bool bDeferredUntilActive = false;
    };
    bool StageDueAction(TArray<FDueAction>& Candidate,const FOGEntityId& ScheduleId,FName Key,
        const FOGEntityId& ScopeId,int32 Loss,int32 MaxLoss,bool bLocked,bool bProtected,FString& OutError);
    bool PersistClockRecord(const FOGCanonicalClockState& Candidate, int64 UtcAnchor,
        const TArray<FDueAction>& Actions, FString& OutError);
    bool Save(const FOGCanonicalClockState& Candidate, int64 UtcAnchor, FString& OutError);
    bool AdvanceSource(int64 Milliseconds, int64 Numerator, int64 UtcAnchor, bool bOffline, FString& OutError);
    bool DrainDueActions(bool bCanResolveDeferred, FString& OutError);
    friend class UOGTerritoryProjectDefinition;
    friend class UOGGameCoreSubsystem;
    friend class FOGWorldStrategicRuntime;
    bool StageGameplayDueAction(const FOGCanonicalDueActionRegistration& Action,FString& OutError);
    TFunction<bool(int64,bool,FString&)> OnStrategicBoundary;
    TFunction<bool(const FOGWorldDirectorScheduleRecord&,int64,FOGCanonicalDueActionRegistration&,
        TSharedPtr<FJsonObject>&,FString&)> OnStrategicConsequenceAssessment;
    // Core-owned publication at a completed root commit, not a due resolver.
    TFunction<void()> OnCommittedDirectorActivation;
    IOGWorldStore& Store;
    FOGWorldDirectorService Director;
    FOGCanonicalClockPolicy Policy;
    FOGCanonicalClockState State;
    TArray<FDueAction> DueActions;
    TArray<FDueAction> PendingGameplayDueActions;
    TMap<FName, FOGCanonicalDueActionResolver> Resolvers;
    int64 LastUtcMilliseconds = 0;
    int64 LastCatchupIntervalSequence = 0;
    uint64 CommitRevision = 0;
    double LastMonotonicSeconds = 0;
    double OnlineFractionalMilliseconds = 0;
    EOGCanonicalClockMode Mode = EOGCanonicalClockMode::World;
    bool bHasOnlineAnchor = false;
    bool bActiveSessionHasAdvanced = false;
    bool bLoaded = false;
    bool bPaused = false;
    bool bHasOpenCatchupInterval = false;
    bool bDrainingDueActions = false;
    bool bResolvingGameplayAction = false;
    bool bActiveGameplayTransaction = false;
    int64 GameplayObservationTick = -1;
    TOptional<int64> GameplayCatchupInterval;
};
