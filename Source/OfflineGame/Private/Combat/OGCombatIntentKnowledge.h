#pragma once

#include "Combat/OGCombatTypes.h"

class IOGWorldStore;
struct FOGTurnBattleState;
struct FOGWorldEvent;

namespace OGCombatIntentKnowledge
{
/** Learn from resolved actions that reach the Ruler's own combatants. */
bool RecordObservedAction(IOGWorldStore& Store, const FOGTurnBattleState& Before, const FOGEntityId& Ruler,
    const FOGResolvedCombatAction& Action, const FOGWorldEvent& Event, FString& Error);

/** Empty when the specific staged skill and branch have no confirmed observation. */
FString ReadKnownIntent(const IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGCombatUnitState& Source,
    const FOGResolvedCombatAction& Action);
}
