#pragma once

#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"
#include "Combat/OGNativeMechanicalCondition.h"

struct FOGNativeBattleCommand;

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

    bool Matches(const FOGNativeBattleCommand& Candidate) const;
    bool ValidateConditions(FString& Error) const;
    bool operator==(const FOGPlayerTurnRule& Other) const
    {
        return Skill == Other.Skill && Command == Other.Command && Label == Other.Label &&
            MaximumOwnHpPercent == Other.MaximumOwnHpPercent && Focus == Other.Focus &&
            MaximumFocusHpPercent == Other.MaximumFocusHpPercent && Condition==Other.Condition && GroupConditions==Other.GroupConditions &&
            CommitmentScope==Other.CommitmentScope && CommittedSkill==Other.CommittedSkill && MinimumOtherAllyCommitments==Other.MinimumOtherAllyCommitments &&
            MaximumOtherAllyCommitments==Other.MaximumOtherAllyCommitments;
    }
};

struct OFFLINEGAME_API FOGPlayerTurnPolicy
{
    FGuid Id;
    FString Label;
    /** Empty for global use. Otherwise these are the real owned participants, including reserves. */
    TArray<FOGEntityId> Team;
    TArray<FOGPlayerTurnRule> Rules;

    bool operator==(const FOGPlayerTurnPolicy& Other) const
    {
        return Id == Other.Id && Label == Other.Label && Team == Other.Team && Rules == Other.Rules;
    }
};

struct OFFLINEGAME_API FOGPlayerTurnTactics
{
    EOGPlayerTurnPreset Preset = EOGPlayerTurnPreset::Balanced;
    int32 PlaybackRate = 1;
    TArray<FOGPlayerTurnPolicy> Policies;

    void CollectRules(const TArray<FOGEntityId>& Team, const TArray<FOGNativeBattleCommand>& Commands,
        TArray<FOGPlayerTurnRule>& Out) const;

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
