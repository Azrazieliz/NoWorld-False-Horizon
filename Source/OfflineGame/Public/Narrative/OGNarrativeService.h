#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"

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
};

struct OFFLINEGAME_API FOGNarrativeObjective
{
    FOGContentId ObjectiveId;
    FString DisplayName;
    FOGNarrativeEventRule Event;
    int32 RequiredCount = 1;
    bool bAllowHistoricalEvents = false;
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
};

struct OFFLINEGAME_API FOGNarrativeChoiceDefinition
{
    FOGContentId ChoiceId;
    FString Text;
    FOGContentId NextNodeId;
    FOGNarrativeConditions Conditions;
    FOGNarrativeEffects Effects;
};

struct OFFLINEGAME_API FOGNarrativeNodeDefinition
{
    FOGContentId NodeId;
    FString Text;
    bool bTerminal = false;
    TArray<FOGNarrativeChoiceDefinition> Choices;
};

struct OFFLINEGAME_API FOGNarrativeDialogueDefinition
{
    FOGContentId DialogueId;
    FString DisplayName;
    FOGNarrativeSubjectRule Subject; // mandatory authored canonical selector
    FOGNarrativeConditions Conditions;
    FOGContentId EntryNodeId;
    TArray<FOGNarrativeNodeDefinition> Nodes;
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
    AcceptQuest, AdvanceQuest, CompleteQuest, StartDialogue, ChooseDialogue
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
    FOGEntityId SubjectId;
    /** Exact accepted command receipt; older quests can lack this witness. */
    FOGEntityId AcceptanceEventId;
    int64 StartedWorldTick = 0;
    int64 UpdatedWorldTick = 0;
    TMap<FOGContentId, TArray<FOGEntityId>> CreditedEvents;
    /** Canonical events already present at acceptance's exact tick. These do
     * not count as new evidence; later appends at that same tick can count. */
    TMap<FOGContentId, TArray<FOGEntityId>> AcceptanceBaseline;
};

struct OFFLINEGAME_API FOGNarrativeDialogueState
{
    bool bExists = false;
    bool bCompleted = false;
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

    /** Same exact evidence rule for candidate discovery and canonical settlement. */
    static bool MatchesQuestObjectiveEvidence(const FOGWorldEvent& Event, const FOGNarrativeObjective& Objective,
        const FOGEntityId& Ruler, const FOGNarrativeQuestState& State, int64 AsOf);
    bool Preview(const FOGNarrativeCatalog& Catalog, const FOGNarrativeCommand& Command,
        int64 WorldTick, FOGNarrativePreview& Out, FString& Error) const;
    bool Apply(const FOGNarrativeCatalog& Catalog, const FOGNarrativeCommand& Command,
        const FString& ConfirmationToken, const FOGEntityId& RequestId, int64 WorldTick,
        bool& bAlreadyApplied, FString& Error);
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
    /** Materialize an authored closing event once, without applying quest completion effects. */
    bool ReconcileQuestLifecycle(const FOGNarrativeQuestDefinition& Quest, const FOGEntityId& Ruler,
        int64 WorldTick, FOGNarrativeQuestState& Out, bool& bMissed, FString& Error);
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
    IOGWorldStore& Store;
};
