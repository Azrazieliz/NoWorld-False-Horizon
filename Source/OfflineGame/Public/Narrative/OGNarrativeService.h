#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGWorldStrategicEventDefinition.h"

class FOGCanonicalClockRuntime;

struct OFFLINEGAME_API FOGNarrativeContext
{
    FOGEntityId RulerId;
    FOGEntityId InteractorEntityId; // optional: defaults to ruler; otherwise active owned manifestation
    FOGEntityId SubjectId;
    FOGEntityId LocationId;
};

/** Exactly one selector: canonical entities.state_json.narrative_actor_id,
 * or character_manifestations.identity_content_id. Never an Actor pointer. */
struct OFFLINEGAME_API FOGNarrativeSubjectRule
{
    FName EntityKind;
    FOGContentId ActorId;
    FOGContentId IdentityId;
    FName LifecycleState; // optional exact manifestation lifecycle state
    TMap<FString, FString> StateEquals; // exact canonical entity JSON strings
};

struct OFFLINEGAME_API FOGNarrativeEventRule
{
    FName EventType;
    bool bSubjectIsRuler = true;
    /** Optional exact authored fields on the retained canonical event itself. */
    TMap<FString,FString> PayloadStringEquals;
    /** Opt in when the actual principal World actor, not a related entity, is the evidence. */
    bool bRequirePrimarySubject = false;
};

struct OFFLINEGAME_API FOGNarrativeBranch
{
    FOGContentId BranchId;
    FOGContentId ValueId;
};

/** An authored fact the resident knows about the character they interacted with. */
struct OFFLINEGAME_API FOGNarrativeSubjectFact
{
    FOGContentId FactId;
    FOGContentId ValueId;
};

struct OFFLINEGAME_API FOGNarrativeLanguageCondition
{
    FOGContentId LanguageId;
    bool bWritten = false;
    int32 MinimumProficiencyBps = 0;
};

struct OFFLINEGAME_API FOGNarrativeConditions
{
    /** Authored canonical capabilities, relationships, circumstances and world rules. */
    FString PredicateJson;
    TArray<FOGContentId> CompletedQuests;
    TArray<FOGNarrativeEventRule> RequiredEvents;
    TArray<FOGNarrativeEventRule> ExcludedEvents;
    TArray<FOGNarrativeBranch> RequiredBranches;
    TArray<FOGContentId> RequiredDiscoveries;
    TMap<FString, FString> InteractorStateEquals;
    TArray<FOGNarrativeSubjectFact> RequiredSubjectFacts;
    TArray<FOGNarrativeLanguageCondition> RequiredLanguages;
};

struct OFFLINEGAME_API FOGNarrativeResource
{
    FOGContentId ResourceId;
    FString DisplayName;
    int64 Amount = 0;
};

/** Player-facing reference knowledge explicitly disclosed by a committed effect. */
struct OFFLINEGAME_API FOGNarrativeDiscovery
{
    FOGContentId EntryId;
    FName Category;
    FString DisplayName;
    FString Summary;
    FName BeliefState;
    int32 ConfidenceBps = 0;
};

struct OFFLINEGAME_API FOGNarrativeLanguageTeaching
{
    FOGContentId LanguageId;
    int32 AuthoredSpokenBps = 0;
    int32 AuthoredWrittenBps = 0;
};

struct OFFLINEGAME_API FOGNarrativeEffects
{
    TArray<FOGNarrativeResource> Costs;
    TArray<FOGNarrativeResource> Rewards;
    TArray<FOGNarrativeBranch> BranchLocks; // immutable, shared per ruler
    TArray<FOGNarrativeDiscovery> Discoveries;
    TArray<FOGNarrativeSubjectFact> WitnessedFacts;
    TArray<FOGNarrativeLanguageTeaching> LanguageTeaching;
    TArray<FOGWorldStrategicEventEffect> GameplayEffects;
    int32 RequestedIrreversibleLossBps = 0;
    int32 MaximumOfflineLossBps = 0;
    bool bProtectedCatastrophicOutcome = false;
};

struct OFFLINEGAME_API FOGNarrativeObjective
{
    FOGContentId ObjectiveId;
    FString DisplayName;
    FOGNarrativeEventRule Event;
    int32 RequiredCount = 1;
    bool bAllowHistoricalEvents = false;
    bool bOptional = false;
    TArray<FOGContentId> RequiredEarlierObjectives;
    /** Evaluated against canonical state and the actual candidate event payload. */
    FString EligibilityJson;
};

struct OFFLINEGAME_API FOGNarrativeQuestOutcome
{
    FOGContentId OutcomeId;
    FName Status = FName(TEXT("completed")); // completed, failed, resolved_by_world
    FString Summary;
    int32 Priority = 0;
    bool bAutomatic = false;
    bool bRequireMandatoryObjectives = true;
    FOGNarrativeConditions Conditions;
    FOGNarrativeEffects Effects;
    /** Optional public player decision. Summary describes a settled result
     * only; it is never substituted for an undisclosed action name. */
    FString ChoiceText;
};

struct OFFLINEGAME_API FOGNarrativeQuestGuidance
{
    FOGEntityId ExactLocationId;
    FString ExactLocationLabel;
    FString Clue;
};

struct OFFLINEGAME_API FOGNarrativeQuestDefinition
{
    FOGContentId QuestId;
    FString DisplayName;
    FString Description;
    FOGNarrativeSubjectRule Subject; // empty permits ruler-only quest commands
    bool bAllowRemoteCompletion = false; // acceptance remains local when subject-bound
    FOGNarrativeConditions Conditions;
    FOGNarrativeEffects AcceptEffects;
    FOGNarrativeEffects CompletionEffects;
    TArray<FOGNarrativeObjective> Objectives;
    /** An already committed world event may close this opportunity without player action. */
    FOGNarrativeEventRule ExpirationEvent;
    /** This closure was resolved by the World rather than failed by the player. */
    bool bWorldResolvesOnExpiration = false;
    FOGNarrativeQuestGuidance Guidance;
    bool bAutomaticProgress = false;
    bool bAutomaticCompletion = false;
    int64 AutomaticReviewWorldTicks = 0;
    int64 DeadlineWorldTicks = 0;
    FOGContentId DeadlineOutcomeId;
    TArray<FOGNarrativeQuestOutcome> Outcomes;
    bool bAllowAbandon = false;
    FOGNarrativeEffects AbandonEffects;
    /** Authored alternatives may be the only endings; legacy quests keep
     * the existing ordinary completion command. */
    bool bAllowStandardCompletion=true;
};

struct OFFLINEGAME_API FOGNarrativeChoiceDefinition
{
    FOGContentId ChoiceId;
    FString Text;
    FOGContentId NextNodeId;
    FOGNarrativeConditions Conditions;
    FOGNarrativeEffects Effects;
    FString AutonomousWhenJson;
    int32 AutonomousPriority = 0;
};

struct OFFLINEGAME_API FOGNarrativeNodeDefinition
{
    FOGContentId NodeId;
    FString Text;
    bool bTerminal = false;
    TArray<FOGNarrativeChoiceDefinition> Choices;
    bool bSubjectDecides = false;
    int64 DecisionDelayWorldTicks = 0;
    int64 RetryDecisionWorldTicks = 0;
};

struct OFFLINEGAME_API FOGNarrativeDialogueDefinition
{
    FOGContentId DialogueId;
    FString DisplayName;
    FOGNarrativeSubjectRule Subject; // mandatory authored canonical selector
    FOGNarrativeConditions Conditions;
    FOGContentId EntryNodeId;
    TArray<FOGNarrativeNodeDefinition> Nodes;
    FString InterruptedWhenJson;
    FOGNarrativeEffects InterruptionEffects;
    int64 AutomaticReviewWorldTicks = 0;
};

struct OFFLINEGAME_API FOGNarrativeCatalog
{
    TArray<FOGNarrativeQuestDefinition> Quests;
    TArray<FOGNarrativeDialogueDefinition> Dialogues;

    static bool LoadInstalled(FOGNarrativeCatalog& Out, FString& Error);
    static bool Parse(const FString& Json, FOGNarrativeCatalog& Out, FString& Error);
    static bool Validate(const FOGNarrativeCatalog& Catalog, FString& Error);
};

enum class EOGNarrativeCommand : uint8
{
    AcceptQuest, AdvanceQuest, CompleteQuest, StartDialogue, ChooseDialogue,
    ResolveQuestOutcome, AbandonQuest, ResolveDialogueDecision, InterruptDialogue
};

struct OFFLINEGAME_API FOGNarrativeCommand
{
    FOGNarrativeContext Context;
    EOGNarrativeCommand Kind = EOGNarrativeCommand::AcceptQuest;
    FOGContentId ContentId;
    FOGContentId ChoiceId;
    /** AdvanceQuest only: up to 256 IDs of events already in WorldStore.
     * Evidence is checked against persisted acceptance time and bound subject. */
    TArray<FOGEntityId> EvidenceEventIds;
};

struct OFFLINEGAME_API FOGNarrativeQuestState
{
    bool bExists = false;
    bool bCompleted = false;
    bool bFailed = false;
    bool bResolvedByWorld = false;
    bool bAbandoned = false;
    FOGContentId OutcomeId;
    FName OutcomeState;
    FOGEntityId SubjectId;
    /** Exact accepted command receipt; older quests can lack this witness. */
    FOGEntityId AcceptanceEventId;
    int64 StartedWorldTick = 0;
    int64 UpdatedWorldTick = 0;
    TMap<FOGContentId, TArray<FOGEntityId>> CreditedEvents;
    /** Canonical events already present at acceptance's exact tick. These do
     * not count as new evidence; later appends at that same tick can count. */
    TMap<FOGContentId, TArray<FOGEntityId>> AcceptanceBaseline;
    // Derived only from the retained record and verified receipts. These
    // are not new serialized flags or authority for a completion.
    FString RetainedDefinition;
    FString RetainedTitle;
    FString CommittedOutcomeSummary;
    bool bReviewedOffer=false;
    bool bClosurePending=false;
};

struct OFFLINEGAME_API FOGNarrativeDialogueState
{
    bool bExists = false;
    bool bCompleted = false;
    bool bInterrupted = false;
    FOGContentId NodeId;
    int64 UpdatedWorldTick = 0;
};

struct OFFLINEGAME_API FOGNarrativeResourcePreview
{
    FOGContentId ResourceId;
    FString DisplayName;
    int64 BalanceBefore = 0;
    int64 Cost = 0;
    int64 Reward = 0;
    int64 BalanceAfter = 0;
};

struct OFFLINEGAME_API FOGNarrativeQuestAction
{
    FOGEntityId RulerId;
    FOGContentId QuestId;
    FOGContentId OutcomeId;
    EOGNarrativeCommand Kind=EOGNarrativeCommand::AcceptQuest;
    FString Text;
    FString SnapshotToken;
};

struct OFFLINEGAME_API FOGNarrativePreview
{
    bool bCanApply = false;
    FString DisplayName;
    FString ConfirmationToken;
    TArray<FString> MissingRequirements;
    FOGNarrativeQuestState Quest; // proposed state
    FOGNarrativeDialogueState Dialogue; // proposed state
    TArray<FOGNarrativeResourcePreview> Resources;
    TArray<FOGEntityLanguageRecord> LanguageTeaching;
    FString ReviewedAction;
    TArray<FString> ReviewedProgress;
};

struct OFFLINEGAME_API FOGNarrativeChoiceView
{
    FOGContentId ChoiceId;
    FString Text;
    bool bEligible = false;
    FString ConfirmationToken;
    TArray<FString> MissingRequirements;
};

struct FOGNarrativeDialogueMenuEntry
{
    FOGContentId DialogueId;
    FString DisplayName;
};

struct OFFLINEGAME_API FOGNarrativeConversationView
{
    FString DisplayName;
    FString Text;
    FOGNarrativeDialogueState State;
    TArray<FOGNarrativeChoiceView> Choices;
};

/** No Actors, UI, migrations or secondary database. Commands atomically update
 * existing projects, resources and knowledge, with request-ID receipts in world_events.
 * Read-only previews are re-evaluated under the write transaction. */
class OFFLINEGAME_API FOGNarrativeService
{
public:
    explicit FOGNarrativeService(IOGWorldStore& InStore) : Store(InStore) {}

    static bool VerifyNarrativeKnowledgeFact(IOGWorldStore& Store,const FOGKnowledgeFactRecord& Fact,
        int64 Tick,bool& bVisible,FString& Error);

    /** Same exact evidence rule for candidate discovery and canonical settlement. */
    static bool MatchesQuestObjectiveEvidence(const FOGWorldEvent& Event, const FOGNarrativeObjective& Objective,
        const FOGEntityId& Ruler, const FOGNarrativeQuestState& State, int64 AsOf);
    /** One read-only, eligibility-checked batch. The command still goes
     * through Preview and transactional revalidation before any credit. */
    bool CollectQuestEvidence(const FOGNarrativeQuestDefinition& Quest,const FOGNarrativeContext& Context,
        const FOGNarrativeQuestState& State,int64 Tick,bool bEarliestFirst,TArray<FOGEntityId>& Out,FString& Error) const;
    bool Preview(const FOGNarrativeCatalog& Catalog, const FOGNarrativeCommand& Command,
        int64 WorldTick, FOGNarrativePreview& Out, FString& Error) const;
    bool Apply(const FOGNarrativeCatalog& Catalog, const FOGNarrativeCommand& Command,
        const FString& ConfirmationToken, const FOGEntityId& RequestId, int64 WorldTick,
        bool& bAlreadyApplied, FString& Error,
        const FOGWorldStrategicEffectExecutor& Effects = {}, FOGCanonicalClockRuntime* Clock = nullptr,
        bool* bGameplayBlocked = nullptr);
    /** Existing narrative Project rows supply lifecycle identity and exact
     * authored boundaries to the one World Director and canonical clock. */
    bool AdvanceLifecycle(const FOGEntityId& ProjectId,int64 Tick,bool bOffline,
        const FOGWorldStrategicEffectExecutor& Effects,FOGCanonicalClockRuntime* Clock,
        int64& OutNextDue,FString& OutcomeJson,FString& Error);
    bool DescribeLifecycleConsequences(const FOGEntityId& ProjectId,int64 Tick,
        TSharedPtr<FJsonObject>& Out,FString& Error) const;
    static bool WatchesEventType(FName EventType,bool& bWatches,FString& Error);
    bool ObserveReceipt(const FOGEntityId& SourceEventId,int64 Tick,FString& Error);
    bool ReadQuest(const FOGEntityId& RulerId, const FOGContentId& QuestId,
        FOGNarrativeQuestState& Out, FString& Error) const;
    bool ReadQuestGuidance(const FOGNarrativeQuestDefinition& Quest,const FOGEntityId& Ruler,
        int64 Tick,FString& Text,FOGEntityId& ExactLocation,FString& Error) const;
    /** The tracked quest is a per-Ruler journal preference in this WorldStore. */
    bool ReadTrackedQuestId(const FOGEntityId& RulerId, FOGContentId& OutQuestId, FString& Error,
        int64 AsOfWorldTick = MAX_int64) const;
    bool SetTrackedQuest(const FOGNarrativeCatalog& Catalog, const FOGEntityId& RulerId,
        const FOGContentId& QuestId, bool bTrack, int64 WorldTick, FString& Error);
    /** Remember an actually reviewed offer so later missed outcomes reveal only known quests. */
    bool RememberReviewedQuestOffer(const FOGNarrativeCatalog& Catalog, const FOGNarrativeCommand& Command,
        const FString& ReviewToken, int64 WorldTick, FString& Error);
    /** Materialize a closing event once. A journal read may project its
     * presence pending settlement, but must never write from a UI rebuild. */
    bool ReconcileQuestLifecycle(const FOGNarrativeQuestDefinition& Quest, const FOGEntityId& Ruler,
        int64 WorldTick, FOGNarrativeQuestState& Out, bool& bMissed, FString& Error,
        FOGCanonicalClockRuntime* Clock = nullptr,bool bProjectionOnly=false);
    bool ReadQuestExpiration(const FOGNarrativeQuestDefinition& Quest, const FOGEntityId& Ruler,
        const FOGEntityId& Subject, int64 WorldTick, bool& bExpired, FString& Error) const;
    bool ReadDialogue(const FOGNarrativeContext& Context, const FOGContentId& DialogueId,
        FOGNarrativeDialogueState& Out, FString& Error) const;
    bool ListVisibleDialogues(const FOGNarrativeCatalog& Catalog, const FOGNarrativeContext& Context,
        int64 WorldTick, TArray<FOGNarrativeDialogueMenuEntry>& Out, FString& Error) const;
    bool GetConversation(const FOGNarrativeCatalog& Catalog, const FOGNarrativeContext& Context,
        const FOGContentId& DialogueId, int64 WorldTick,
        FOGNarrativeConversationView& Out, FString& Error) const;

private:
    friend class UOGNarrativeSessionSubsystem;
    friend class FOGNarrativeAuthorshipService;
    // Private batch reads use a definition within the just-validated merged
    // catalog. They never cache permission or bypass live World checks.
    bool PreviewLoaded(const FOGNarrativeQuestDefinition* Quest,const FOGNarrativeDialogueDefinition* Dialogue,
        const FOGNarrativeCommand& Command,int64 Tick,FOGNarrativePreview& Out,FString& Error) const;
    bool InspectLoadedDialogue(const FOGNarrativeDialogueDefinition& Dialogue,const FOGNarrativeContext& Context,
        int64 Tick,FOGNarrativeDialogueState& State,const FOGNarrativeNodeDefinition*& Node,
        TArray<FString>& Missing,FString& Error) const;
    // Attribution is supplied by the actual command entry point only. It
    // neither changes the approved command nor grants permission to apply it.
    enum class EOrigin : uint8 { Unattributed, NativeReview, AuthoredChoice, World };
    bool ApplyResolved(EOrigin Origin,const FOGNarrativeCatalog& Catalog,const FOGNarrativeCommand& Command,
        const FString& ConfirmationToken,const FOGEntityId& RequestId,int64 WorldTick,
        bool& bAlreadyApplied,FString& Error,const FOGWorldStrategicEffectExecutor& Effects,
        FOGCanonicalClockRuntime* Clock,bool* bGameplayBlocked=nullptr);
    bool ConfigureLifecycle(const FOGNarrativeCatalog& Catalog,const FOGNarrativeCommand& Command,
        const FOGEntityId& Receipt,int64 Tick,int64 Sequence,FString& Error);
    IOGWorldStore& Store;
};
