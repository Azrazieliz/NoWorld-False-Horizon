// Gate00 director correction 2026-10-23:
// Field-wide authored abilities always affect EVERY eligible embodied
// active field unit. Only primary/center selection is player-directed;
// the player cannot reduce an AoE to a manually picked subset.
// This is a pure, read-only preparation step before the battle's atomic copy.
#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeCombatMechanism.h"

bool FOGTurnBattle::ExpandApprovedFieldTargets(
    const FOGResolvedCombatAction& Original,
    FOGResolvedCombatAction& Expanded, bool& bOutArea,
    FString& OutError) const
{
    Expanded=Original;
    bOutArea=false;
    OutError.Reset();
    bool Handled=false;
    if (!ExpandNativeAbilityTargets(Original,Expanded,Handled,bOutArea,OutError)) return false;
    if (Handled) return true;
    const FOGCombatUnitState* Source=State.Units.FindByPredicate(
        [&Original](const FOGCombatUnitState& Unit)
        { return Unit.UnitEntityId==Original.SourceUnitId; });
    if (!Source || (!Source->CanAct() && !AllowsNativeReactionSource(*Source,Original)))
        return true; // Normal action validator retains its own error.

    const auto* Mechanism=FOGNativeCombatMechanisms::FindForSkill(*Source,Original.SkillId);
    return !Mechanism || !Mechanism->ExpandTargets ||
        Mechanism->ExpandTargets(*this,Original,Expanded,bOutArea,OutError);
}

