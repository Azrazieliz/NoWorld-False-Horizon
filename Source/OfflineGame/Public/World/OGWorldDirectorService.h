#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGRealityTimeRecords.h"
#include "World/OGWorldStrategicEventDefinition.h"

class FJsonObject;

struct FOGWorldDirectorScheduleRequest
{
    FOGContentId ContentId;
    FOGContentId TemplateId;
    int64 EligibleSinceWorldTick = 0;
    int64 EarliestStartWorldTick = 0;
    int64 LatestStartWorldTick = 0;
    TOptional<int64> PreferredStartWorldTick;
    TOptional<int64> PreferredEndWorldTick;
    int64 ResolutionSeed = 0;
    FString DecisionProvenanceJson = TEXT("{}");
};

struct FOGOfflineCatchupGovernorRequest
{
    FOGEntityId ScopeEntityId;
    int64 CatchupWorldTick = 0;
    /** A boundary shared by all proposals for the same catch-up, even if a later pump evaluates them. */
    TOptional<int64> CatchupIntervalSequence;
    /** The clock supplies all still-pending intervals for this scope so settled budgets can be retired. */
    TOptional<TSet<int64>> PendingCatchupIntervals;
    int32 RequestedNewIrreversibleLossBps = 0;
    int32 MaxNewIrreversibleLossBps = 0;
    bool bCausallyLockedBeforeLogout = false;
    bool bWouldCauseProtectedCatastrophicCollapse = false;
    FString DecisionStateJson = TEXT("{}");
};

struct FOGOfflineCatchupGovernorResult
{
    bool bApproved = false;
    bool bDeferred = false;
    int32 ApprovedIrreversibleLossBps = 0;
    int32 CumulativeNewIrreversibleLossBps = 0;
    FOGEntityId DecisionEventId;
};

/**
 * Bounded deterministic World Director.
 *
 * All windows, calendars and safety-ceiling values are supplied by content or
 * tuning. The Director never invents a global cadence or promotes the current
 * tuning candidate into a C++ constant.
 */
class OFFLINEGAME_API FOGWorldDirectorService
{
public:
    explicit FOGWorldDirectorService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    bool ScheduleEligibleContent(
        const FOGWorldDirectorScheduleRequest& Request,
        FOGWorldDirectorScheduleRecord& OutSchedule,
        FString& OutError);

    /** Replay the original placement, not any later delay; legacy unversioned receipts are not exact proof. */
    bool ReplayInitialScheduleStart(const FOGEntityId& ScheduleId, int64& OutScheduledStart, FString& OutError) const;

    bool DelayScheduleWithinAuthoredBound(
        const FOGEntityId& ScheduleId,
        int64 NewStartWorldTick,
        int64 DecisionWorldTick,
        const FString& DecisionProvenanceJson,
        FString& OutError);

    bool ActivateDueContent(
        const FOGEntityId& ScheduleId,
        int64 ObservedWorldTick,
        FString& OutError,
        bool bActivateAtObservation = false);

    /** Validate the exact activation witness for a store-pinned active schedule. */
    bool ReadCanonicalActivation(const FOGWorldDirectorScheduleRecord& Schedule,
        int64 ObservedWorldTick, FOGWorldEvent& OutActivation, FString& OutError,
        bool bAllowCompleted=false) const;

    /** Prove terminal history before dismissing pending World work. */
    bool ReadCanonicalCompletion(const FOGWorldDirectorScheduleRecord& Schedule,
        int64 ObservedWorldTick, FOGWorldEvent& OutCompletion, FString& OutError) const;

    /** First release is historical; completion does not revoke its receipt. */
    bool HasCanonicalFirstReleaseWitness(const FOGContentId& ContentId,int64 ReleaseTick,
        int64 WorldTick,FString& OutError) const;

    bool CompleteSchedule(
        const FOGEntityId& ScheduleId,
        int64 WorldTick,
        const FString& OutcomeJson,
        FString& OutError);

    bool SetContentUnlockState(
        const FOGContentUnlockStateRecord& State,
        FString& OutError);

    bool RecordActiveSessionBoundary(
        const FOGEntityId& ScopeEntityId,
        int64 WorldTick,
        FString& OutError);

    bool EvaluateOfflineCatchupGovernor(
        const FOGOfflineCatchupGovernorRequest& Request,
        FOGOfflineCatchupGovernorResult& OutResult,
        FString& OutError);

    /** Autonomous approved-template selection over actual canonical scopes. */
    bool DiscoverStrategicEvents(int64 Tick,FOGOptionalPackageHost* Host,
        const FOGStrategicScheduleSink& Schedule,FString& Error,bool bOffline=false);
    /** Read actual due-phase eligibility and affected sovereigns before the clock governs it. */
    bool DescribeStrategicEventConsequences(const FOGEntityId& Instance,int64 Tick,
        TSharedPtr<FJsonObject>& Out,FString& Error) const;
    /** Persistent phase resolution; every effect uses a canonical gameplay executor. */
    bool AdvanceStrategicEvent(const FOGEntityId& Instance,int64 Tick,bool bOffline,
        const FOGStrategicScheduleSink& Schedule,const FOGWorldStrategicEffectExecutor& Execute,
        FString& OutcomeJson,FString& Error);

private:
    friend class FOGFoundationWorldSimulationRuntime;
    friend class FOGCanonicalClockRuntime;
    bool ActivateDueContentWithAuthority(const FOGEntityId& ScheduleId, int64 ObservedWorldTick,
        FString& OutError, bool bActivateAtObservation, FName AuthorityResolver, bool bPhysicalOwner);
    static FName NativeNavigationResolverKey();
    static FName NativeNavigationArrivalType();
    bool CompleteScheduleWithAuthority(const FOGEntityId& ScheduleId,int64 WorldTick,
        const FString& OutcomeJson,bool bPhysicalOwner,FString& OutError,FName HeadlessResolver = NAME_None);
    bool VerifyNativeNavigationArrival(const FOGWorldDirectorScheduleRecord& Schedule,int64 Tick,
        const FJsonObject& Outcome,const FJsonObject& Provenance,FString& OutError) const;

    static bool ValidateDecisionProvenance(
        const FString& Json,
        bool bComposedTemplate,
        FString& OutError,
        TArray<FOGContentId>* OutParticipants = nullptr);

    bool ReadStrategicParticipation(const FOGEntityId& Instance,const TSharedPtr<FJsonObject>& State,
        TSharedPtr<FJsonObject>& Selection,FString& Error) const;

    bool ReadInitialComposition(
        const FOGWorldDirectorScheduleRecord& Schedule,
        FString& OutProvenance,
        TArray<FOGContentId>& OutParticipants,
        FString& OutError) const;

    static bool ValidateJsonObject(
        const FString& Json,
        FString& OutError);

    IOGWorldStore& Store;
};
