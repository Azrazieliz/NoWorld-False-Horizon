#pragma once
#include "CoreMinimal.h"
#include "Combat/OGCombatTypes.h"
#include "Combat/OGPlayerTurnTactics.h"

class FOGTurnBattle;
class AActor;

/** Presentation-only tap witness. No action identity or mutable battle is
 * retained. The command service reconstructs the proposed action itself. */
struct OFFLINEGAME_API FOGPlayerBattleChoiceReview
{
    FOGEntityId Battle,Source,Cast;
    FOGContentId Version,Skill;
    FName Command,Branch,Mode;
    bool bWorld=false;
    int64 Revision=-1,TurnSequence=-1;
    FString Choice;
    TWeakObjectPtr<AActor> SourceBody;
    TArray<FOGEntityId> Targets;
    TArray<FOGContentId> TargetVersions;

    bool Matches(const FOGTurnBattle& Encounter,const AActor* Body,
        const FOGResolvedCombatAction& Request,bool bRequireOriginalCast) const;
};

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
    /** Authored preparation behavior for read-only tactical ranking. */
    bool bPreparation = false;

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
/** Registered native command projection; it never replaces canonical action validation/execution.
 * Installed native modules register/unregister on the game thread, outside command dispatch. */
using FOGNativeBattleCommandProvider = TFunction<bool(const FOGCombatUnitState&,FOGNativeBattleCommandSet&,FString&)>;

class OFFLINEGAME_API FOGNativeBattleCommands
{
public:
    /** Unique Version ownership, with exact Identity matching; absent providers use installed declarative kits. */
    static bool RegisterNativeProvider(const FOGContentId& Identity,const FOGContentId& Version,
        FOGNativeBattleCommandProvider Provider);
    static bool UnregisterNativeProvider(const FOGContentId& Identity,const FOGContentId& Version);

    /** Exact frozen kit identity and full owned skill set are verified before exposure. */
    static bool BuildFor(const FOGCombatUnitState& Source, FOGNativeBattleCommandSet& Out, FString& Error);

    /** Read-only fallback ranking. Never rolls combat RNG or spends resources.
     * Only actions validated by the live canonical battle can enter Out.
     * The optional boundary separates applicable explicit orders from
     * unmatched alternatives. No advisory preference crosses it. */
    static void RankLegalAutoActions(const FOGTurnBattle& Battle,
        const FOGCombatUnitState& Source,const FOGNativeBattleCommandSet& Set,
        TArray<FOGResolvedCombatAction>& Out,
        const TArray<FOGPlayerTurnRule>& Rules = {},
        EOGPlayerTurnPreset Preset = EOGPlayerTurnPreset::Balanced,int32* FirstUnprioritized=nullptr);

    /** Exact branch/mode motion route for a resolved canonical action.
     * UnbranchedFallback is never applied to a different Ultimate branch. */
    static FName MotionForResolvedAction(const FOGCombatUnitState& Source,
        const FOGResolvedCombatAction& Action, FName UnbranchedFallback = NAME_None);
};
