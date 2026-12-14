#pragma once

#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"
#include "Combat/OGNativeMechanicalCondition.h"

struct FOGNativeBattleCommand;
struct FOGNativeBattleCommandSet;
struct FOGResolvedCombatAction;
struct FOGCombatUnitState;
class FOGTurnBattle;
class IOGWorldStore;

/** Private native selection provenance; a conditional sample is never an action receipt. */
struct OFFLINEGAME_API FOGAdaptiveTurnDecisionWitness
{
    FGuid Policy;
    FOGEntityId Battle,Participant,Action,PriorReceipt,ObservationReceipt,Sample;
    FOGContentId Skill;
    TArray<FOGEntityId> Targets;
    FString Resolution;
    int64 Delay=0;
    FName ModelFactKey,Scenario;
    FString ModelFingerprint;
    int64 Sequence=-1,AbilityRevision=-1;
    int32 Alternative=INDEX_NONE;
    bool Matches(const FOGTurnBattle& Live,const FOGEntityId& Receipt,const FOGResolvedCombatAction& Requested) const;
    bool Annotate(class FJsonObject& Payload) const;
};

/** Volatile read set for one local Auto decision, not a queued action or permission to play later. */
struct OFFLINEGAME_API FOGTurnAutoSelectionBasis
{
    FGuid Grant,PolicyGeneration;
    FOGEntityId Battle,Participant,PriorReceipt;
    TArray<FOGEntityId> Team;
    int32 TeamIndex=INDEX_NONE;
    int64 Sequence=-1,AbilityRevision=-1;
};

enum class EOGPlayerTurnPreset : uint8
{
    Balanced,
    Pressure,
    Recovery
};

enum class EOGPlayerTurnFocus : uint8
{
    Any,
    Self,
    Ally,
    Opponent,
    DefeatedAlly
};

enum class EOGPlayerTurnParticipantSet : uint8
{
    LivingField,
    LivingReserves,
    DefeatWindow,
    AllPresent
};

enum class EOGPlayerTurnCommitmentScope : uint8
{
    ActiveCasts,
    IndependentDeliveries,
    CastsAndIndependentDeliveries
};

/** Count actual participants satisfying a shared mechanical condition. The
 * condition's Source is the deciding unit and Target is each counted unit. */
struct OFFLINEGAME_API FOGPlayerTurnGroupCondition
{
    EOGPlayerTurnFocus Relation=EOGPlayerTurnFocus::Ally;
    EOGPlayerTurnParticipantSet Participants=EOGPlayerTurnParticipantSet::LivingField;
    FOGNativeMechanicalCondition Condition;
    int32 Minimum=1;
    int32 Maximum=-1;
    bool Validate(FString& Error) const;
    bool operator==(const FOGPlayerTurnGroupCondition& Other) const
    { return Relation==Other.Relation && Participants==Other.Participants && Condition==Other.Condition && Minimum==Other.Minimum && Maximum==Other.Maximum; }
};

/** An exact, owned setup preference. Completion is an existing ordinary
 * skill witness (any branch); the command names the preferred Auto branch. */
struct OFFLINEGAME_API FOGPlayerTurnSetup
{
    FOGEntityId Participant;
    FOGContentId Skill,Version;
    FName Command;
    bool bRequireAble=false;
    /** A current, not predicted relationship: setup actor -> finishing actor. */
    FOGNativeMechanicalCondition Formation;
    bool operator==(const FOGPlayerTurnSetup& Other) const
    {
        return Participant==Other.Participant && Skill==Other.Skill && Version==Other.Version &&
            Command==Other.Command && bRequireAble==Other.bRequireAble && Formation==Other.Formation;
    }
};

enum class EOGTeamSequenceState : uint8
{
    Inactive, Waiting, Reconsider, Ready, Absent, FormChanged, KitChanged, Held, FormationLost
};

/** Reconstructed only from the present team and settled skill witnesses.
 * The UI doesn't own or advance a cursor and cannot issue a later command. */
struct OFFLINEGAME_API FOGTeamSequenceReview
{
    EOGTeamSequenceState State=EOGTeamSequenceState::Inactive;
    int32 Completed=0;
    FOGEntityId Role;
    bool WantsSetup() const { return State==EOGTeamSequenceState::Waiting || State==EOGTeamSequenceState::Reconsider; }
};

/** A player preference matched against the complete existing command, including its branch. */
struct OFFLINEGAME_API FOGPlayerTurnRule
{
    FOGContentId Skill;
    FName Command;
    FString Label;
    int32 MaximumOwnHpPercent = 100;
    EOGPlayerTurnFocus Focus = EOGPlayerTurnFocus::Any;
    int32 MaximumFocusHpPercent = 100;
    FOGNativeMechanicalCondition Condition;
    TArray<FOGPlayerTurnGroupCondition> GroupConditions;
    /** Authored scope of accepted allied World actions directed at this
     * focus. One original action is counted once even when several of its
     * deliveries remain. These are commitments, never promised contacts. */
    EOGPlayerTurnCommitmentScope CommitmentScope=EOGPlayerTurnCommitmentScope::ActiveCasts;
    FOGContentId CommittedSkill;
    int32 MinimumOtherAllyCommitments=0;
    int32 MaximumOtherAllyCommitments=-1;
    /** Optional exact team bindings. A global policy remains portable.
     * Neither participant gets to issue commands for the other. */
    FOGEntityId Participant;
    FOGEntityId PrecedingAlly;
    TArray<FOGPlayerTurnSetup> Setups;
    FOGContentId FinisherVersion;
    /** Off means observe the sequence, never direct any setup choice. */
    bool bPreferSetups=false;

    bool Matches(const FOGNativeBattleCommand& Candidate) const;
    bool ValidateConditions(FString& Error) const;
    bool operator==(const FOGPlayerTurnRule& Other) const
    {
        return Skill == Other.Skill && Command == Other.Command && Label == Other.Label &&
            MaximumOwnHpPercent == Other.MaximumOwnHpPercent && Focus == Other.Focus &&
            MaximumFocusHpPercent == Other.MaximumFocusHpPercent && Condition==Other.Condition && GroupConditions==Other.GroupConditions &&
            CommitmentScope==Other.CommitmentScope && CommittedSkill==Other.CommittedSkill && MinimumOtherAllyCommitments==Other.MinimumOtherAllyCommitments &&
            MaximumOtherAllyCommitments==Other.MaximumOtherAllyCommitments &&
            Participant==Other.Participant && PrecedingAlly==Other.PrecedingAlly &&
            Setups==Other.Setups && FinisherVersion==Other.FinisherVersion && bPreferSetups==Other.bPreferSetups;
    }
};

struct OFFLINEGAME_API FOGPlayerTurnPolicy
{
    FGuid Id;
    FString Label;
    /** Empty for global use. Otherwise these are the real owned participants, including reserves. */
    TArray<FOGEntityId> Team;
    TArray<FOGPlayerTurnRule> Rules;
    /** Optional explicit owner-authored adaptive scenarios. No scenarios are generated from hidden battle state. */
    FString AdaptivePlanJson;

    bool operator==(const FOGPlayerTurnPolicy& Other) const
    {
        return Id == Other.Id && Label == Other.Label && Team == Other.Team && Rules == Other.Rules && AdaptivePlanJson==Other.AdaptivePlanJson;
    }
};

struct OFFLINEGAME_API FOGPlayerTurnTactics
{
    EOGPlayerTurnPreset Preset = EOGPlayerTurnPreset::Balanced;
    int32 PlaybackRate = 1;
    TArray<FOGPlayerTurnPolicy> Policies;

    void CollectRules(const TArray<FOGEntityId>& Team, const TArray<FOGNativeBattleCommand>& Commands,
        TArray<FOGPlayerTurnRule>& Out,const FOGTurnBattle* Battle=nullptr,const FOGEntityId& Actor={}) const;

    static bool ValidateAdaptivePlan(const FString& Json,FString& Error);
    /** Read-only, subjectively authorized candidate inquiry followed by a fresh native command preflight.
     * Only the first live intent can be returned. Later participants remain scenario assumptions. */
    bool SelectKnownAdaptiveAction(IOGWorldStore& Store,const FOGTurnBattle& Battle,const FOGCombatUnitState& Source,
        const TArray<FOGEntityId>& Team,const FOGNativeBattleCommandSet& Commands,int64 Tick,const FOGEntityId& PriorReceipt,
        FOGResolvedCombatAction& Out,FOGAdaptiveTurnDecisionWitness& Witness,FString& Error) const;

    /** Exact relevant policy references in the same team/global order as Auto. */
    TSharedRef<class FJsonObject> EncodeApplicableRules(const TArray<FOGEntityId>& Team) const;
    static bool Read(const FString& Preset, FOGPlayerTurnTactics& Out);
    /** Preserve unrelated preferences and refuse to overwrite a library revised since it was displayed. */
    static bool Save(const FOGPlayerTurnTactics& Displayed, const FOGPlayerTurnTactics& Replacement,
        FString& Error);

    bool operator==(const FOGPlayerTurnTactics& Other) const
    {
        return Preset == Other.Preset && PlaybackRate == Other.PlaybackRate && Policies == Other.Policies;
    }

private:
    void ApplicablePolicies(const TArray<FOGEntityId>& Team,
        TFunctionRef<void(const FOGPlayerTurnPolicy&)> Visit) const;
};
