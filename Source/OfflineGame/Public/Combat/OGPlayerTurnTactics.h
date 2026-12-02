#pragma once

#include "Content/OGContentId.h"

struct FOGNativeBattleCommand;

/** Global player preference. Match the complete source command, including its branch. */
struct OFFLINEGAME_API FOGPlayerTurnRule
{
    FOGContentId Skill;
    FName Command;
    FString Label;
    int32 MaximumOwnHpPercent = 100;

    bool Matches(const FOGNativeBattleCommand& Candidate) const;
    bool operator==(const FOGPlayerTurnRule& Other) const
    {
        return Skill == Other.Skill && Command == Other.Command &&
            MaximumOwnHpPercent == Other.MaximumOwnHpPercent && Label == Other.Label;
    }
};

struct OFFLINEGAME_API FOGPlayerTurnTactics
{
    static bool Read(const FString& Preset, TArray<FOGPlayerTurnRule>& Rules);
    /** Edits only the rules displayed to the player. Preserve other profile preferences. */
    static bool Save(const TArray<FOGPlayerTurnRule>& Displayed,
        const TArray<FOGPlayerTurnRule>& Replacement, FString& Error);
};
