#include "Combat/OGTurnBattle.h"

// Authorized Base/Alter resurrection handlers enter this scope only AFTER
// the native Soul/Authority gate, required resources, one-use ledger and
// occupied-lane proof have succeeded. General healing cannot revive.
bool FOGTurnBattle::ApplyAuthorizedRevivalHealing(
    const FOGEntityId& SourceId,
    const FOGEntityId& DefeatedTargetId,
    const FOGLargeNumber& Amount,
    const FOGContentId& ResurrectionSkill,
    FString& OutError)
{
    OutError.Reset();
    const FOGCombatUnitState* Target=FindUnit(DefeatedTargetId);
    if(!Target ||
       Target->Presence!=EOGCombatPresence::Defeated ||
       Target->OccupiedLaneIndex==INDEX_NONE ||
       bAuthorizedRevivalHealInProgress)
    {
        OutError=TEXT("Revival healing requires one valid defeated occupant and an unoccupied approved restoration scope.");
        return false;
    }
    TGuardValue<bool> Restoration(bAuthorizedRevivalHealInProgress,true);
    return ApplyHealingMutating(SourceId,DefeatedTargetId,Amount,ResurrectionSkill,OutError);
}
