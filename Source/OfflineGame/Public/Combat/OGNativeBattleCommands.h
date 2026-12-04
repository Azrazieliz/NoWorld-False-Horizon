#pragma once
#include "CoreMinimal.h"
#include "Combat/OGCombatTypes.h"
#include "Combat/OGPlayerTurnTactics.h"

class FOGTurnBattle;

/** Presentation choices for existing approved abilities; never a second executor. */
struct OFFLINEGAME_API FOGNativeBattleCommand
{
    FName Id;
    FString Label;
    FString Hint;
    FOGContentId SkillId;
    int32 ActiveSlot = INDEX_NONE;
    FName Branch;
    FName Mode;
    FName AuthoredMotion;
    bool bFantasm = false;
    bool bSelfTarget = false;

    void BuildAction(const FOGCombatUnitState& Source,
        const TArray<FOGEntityId>& Selected, FOGResolvedCombatAction& Out) const;
    FName MotionSemantic() const;
};
struct OFFLINEGAME_API FOGNativeBattleCommandSet
{
    FOGResolvedSkillSet ApprovedSkills;
    TArray<FOGNativeBattleCommand> Commands;
    FString ResourceLabel;
    int32 ResourceCap = 0;
    int32 ChargeCap = 0;
};
class OFFLINEGAME_API FOGNativeBattleCommands
{
public:
    /** Exact frozen kit identity and full owned skill set are verified before exposure. */
    static bool BuildFor(const FOGCombatUnitState& Source, FOGNativeBattleCommandSet& Out, FString& Error);

    /** Read-only fallback ranking. Never rolls combat RNG or spends resources.
     * Only actions validated by the live canonical battle can enter Out. */
    static void RankLegalAutoActions(const FOGTurnBattle& Battle,
        const FOGCombatUnitState& Source,const FOGNativeBattleCommandSet& Set,
        TArray<FOGResolvedCombatAction>& Out,
        const TArray<FOGPlayerTurnRule>& Rules = {},
        EOGPlayerTurnPreset Preset = EOGPlayerTurnPreset::Balanced);

    /** Exact branch/mode motion route for a resolved canonical action.
     * UnbranchedFallback is never applied to a different Ultimate branch. */
    static FName MotionForResolvedAction(const FOGCombatUnitState& Source,
        const FOGResolvedCombatAction& Action, FName UnbranchedFallback = NAME_None);
};
