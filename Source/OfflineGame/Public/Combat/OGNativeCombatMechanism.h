#pragma once
#include "CoreMinimal.h"
#include "Combat/OGCombatTypes.h"

class FOGTurnBattle;
class IOGWorldStore;

/** Installed, exact-Version native execution mechanism. Unlike command
 * presentation, this is executable authority. A registered kit alone does
 * not confer execution authority. No content JSON or save may register code.
 * These factories are installed on the game thread before gameplay and are
 * retained for the application's lifetime (except isolated development tests). */
struct OFFLINEGAME_API FOGNativeCombatMechanism
{
    FOGContentId Identity;
    FOGContentId Version;
    FName AuthorityId;
    TFunction<bool(const FOGResolvedSkillSet&,FString&)> ValidateKit;
    TFunction<bool(const FOGCombatUnitState&,const FOGContentId&,FString&)> SupportsAction;
    TFunction<bool(const FOGTurnBattle&,const FOGResolvedCombatAction&,const FOGCombatUnitState&,FString&)> Preflight;
    TFunction<bool(FOGTurnBattle&,const FOGResolvedCombatAction&,FOGCombatUnitState&,FString&)> Execute;
    TFunction<bool(const FOGTurnBattle&,const FOGResolvedCombatAction&,FOGResolvedCombatAction&,bool&,FString&)> ExpandTargets;
};

class OFFLINEGAME_API FOGNativeCombatMechanisms
{
public:
    static bool Register(FOGNativeCombatMechanism Mechanism);
    static bool Unregister(const FOGContentId& Identity,const FOGContentId& Version);
    static const FOGNativeCombatMechanism* Find(const FOGContentId& Identity,const FOGContentId& Version);
    static const FOGNativeCombatMechanism* Find(const FOGCombatUnitState& Unit)
    { return Find(Unit.IdentityId,Unit.SkillSet.CurrentForm); }
    static bool Has(const FOGCombatUnitState& Unit) { return Find(Unit)!=nullptr; }
    static bool MatchesKit(const FOGResolvedSkillSet& Actual,const FOGResolvedSkillSet& Expected);
};
