#pragma once

#include "CoreMinimal.h"
#include "Combat/OGTurnBattle.h"
#include "HAL/ThreadSafeBool.h"
#include "World/OGWorldStateRecords.h"

class IOGWorldStore;

/** These are computational grants for a read-only inquiry, never encounter,
 * roster, skill, progression or authored-mechanic limits. */
struct OFFLINEGAME_API FOGCombatCandidateGrant
{
    int32 MaximumScenarios=16;
    int32 MaximumActions=128;
    int32 MaximumModelBytes=16*1024*1024;
    int64 MaximumExpansionUnits=1000000;
    int32 MaximumOutcomeBytes=16*1024*1024;
    int32 MaximumLogEvents=32768;
};

/** Intent selects an already admitted skill. It supplies no executable
 * resolution payload, damage, resource cost, action delay or reaction proof. */
struct OFFLINEGAME_API FOGCombatCandidateIntent
{
    FOGEntityId SourceUnitId;
    FOGContentId SkillId;
    TArray<FOGEntityId> TargetUnitIds;
};

/** One decision frontier: try the supplied intents in order against the
 * actual conditional state. An illegal command is not executed. The first
 * legal command settles through the ordinary native executor, without
 * retrying another alternative after a real execution failure. */
struct OFFLINEGAME_API FOGCombatCandidatePlanStep
{
    TArray<FOGCombatCandidateIntent> Alternatives;
};

struct OFFLINEGAME_API FOGCombatCandidateScenario
{
    FName Id;
    /** Independent sample identity. Never the live encounter/action RNG seed. */
    FOGEntityId SampleId;
    TArray<FOGCombatCandidateIntent> Actions;
    /** Optional adaptive plan, mutually exclusive with the legacy action list.
     * Every alternative is an explicit assumption, including opponent choices. */
    TArray<FOGCombatCandidatePlanStep> Plan;
};

struct OFFLINEGAME_API FOGCombatCandidateSelection
{
    int32 StepIndex=INDEX_NONE;
    int32 AlternativeIndex=INDEX_NONE;
    FOGCombatCandidateIntent Intent;
    bool bLegal=false;
    FString RejectionReason;
};

enum class EOGCombatCandidateAvailability : uint8
{
    Available,
    IncompleteKnowledge,
    UnsupportedModel,
    GrantExhausted,
    Cancelled
};

struct OFFLINEGAME_API FOGCombatCandidateOutcome
{
    FName ScenarioId;
    FOGEntityId SampleId;
    FOGEntityId BranchId;
    int32 ResolvedActions=0;
    bool bEntireSequenceResolved=false;
    /** A rejection describes this conditional branch, not the live future. */
    FString StopReason;
    FOGTurnBattleState ConditionalState;
    TArray<FOGResolvedCombatAction> ResolvedIntents;
    TArray<FOGCombatLogEvent> ConditionalEvents;
    TArray<FOGNativeReactionRecord> ConditionalReactions;
    /** No claim of future opponent decisions: these are actual conditional
     * command preflights under the independently sampled branch state. */
    TArray<FOGCombatCandidateSelection> ConsideredAlternatives;
};

struct OFFLINEGAME_API FOGCombatCandidateEvaluationResult
{
    EOGCombatCandidateAvailability Availability=EOGCombatCandidateAvailability::IncompleteKnowledge;
    FString Detail;
    /** Original subjective evidence is retained without increasing confidence
     * or promoting a belief to canonical truth. */
    FOGKnowledgeFactRecord ModelKnowledge;
    FString ModelFingerprint;
    int64 ReservedExpansionUnits=0;
    TArray<FOGCombatCandidateOutcome> Outcomes;
    /** Bounded structured evidence for the existing intelligence input path.
     * The same conditional/subjective labels are carried into every consumer. */
    FString EvidenceJson;
};

/** Executes the existing native declarative Turn resolver on isolated copies.
 * No rollback-only WorldStore transaction, native actor mutation, canonical
 * write, recovery constructor, AI preset change or live RNG step is involved.
 * All calls run on the game thread while the source battle remains settled. */
class OFFLINEGAME_API FOGCombatCandidateEvaluation
{
public:
    /** Produces an exact model for an ALREADY AUTHORIZED observation producer.
     * This method does not grant knowledge or write a fact. The producer owns
     * whether an individual actually perceived this complete model and why.
     * Output uses noworld.known-combat-model.v1 and includes frozen read-only
     * skill/rank authority, not executable callbacks. */
    static bool CaptureObservation(const FOGTurnBattle& Battle,const FOGCombatCandidateGrant& Grant,
        FString& ModelJson,EOGCombatCandidateAvailability& Availability,FString& Error,
        const FThreadSafeBool* Cancellation=nullptr);

    /** Only an existing canonical fact owned by Perspective, about this battle,
     * with the exact complete current model can authorize an individual inquiry.
     * Missing/stale/partial knowledge produces no estimate. Opponent intents
     * are explicit scenario assumptions, never claims about opponent policy.
     * A true return can mean unsupported/incomplete/cancelled; inspect Availability.
     * Outcome samples carry no win probability, certainty or automatic ranking. */
    static bool EvaluateKnown(IOGWorldStore& Store,const FOGTurnBattle& Battle,
        const FOGEntityId& Perspective,FName ModelFactKey,int64 WorldTick,
        const TArray<FOGCombatCandidateScenario>& Scenarios,const FOGCombatCandidateGrant& Grant,
        FOGCombatCandidateEvaluationResult& Out,FString& Error,const FThreadSafeBool* Cancellation=nullptr);

    /** Recheck a settled recommendation without executing another branch.
     * Both observation and exact model must still belong to this participant
     * at the current decision frontier; unavailable is not an implicit grant. */
    static bool IsCurrentKnownModel(IOGWorldStore& Store,const FOGTurnBattle& Battle,
        const FOGEntityId& Perspective,FName ModelFactKey,const FOGEntityId& ObservationReceipt,
        const FString& ModelFingerprint,int64 WorldTick,const FOGCombatCandidateGrant& Grant,
        bool& IsCurrent,FString& Error);

    /** In the SAME source-stamped contact transaction, reject a previously
     * admitted decision if canonical HP/rank, field or Domain reconciliation
     * changed its boundary. Not a substitute for IsCurrentKnownModel. */
    static bool MatchesReconciledFrontier(const FOGTurnBattle& Admitted,const FOGTurnBattle& Candidate);

private:
    struct FModel;
    static bool IsolatedProjection(const FOGTurnBattle& Battle);
    static bool AdmitKnownModel(IOGWorldStore& Store,const FOGTurnBattle& Battle,
        const FOGEntityId& Perspective,FName ModelFactKey,int64 WorldTick,
        const FOGCombatCandidateGrant& Grant,FModel& Model,FOGCombatCandidateEvaluationResult& Out,
        FString& Error,const FThreadSafeBool* Cancellation);
    static bool PrepareModel(const FOGTurnBattle& Battle,const FOGCombatCandidateGrant& Grant,
        FModel& Out,EOGCombatCandidateAvailability& Availability,FString& Error,
        const FThreadSafeBool* Cancellation);
};
