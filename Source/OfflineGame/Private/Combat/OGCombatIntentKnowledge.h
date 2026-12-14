#pragma once

#include "Combat/OGCombatTypes.h"

class IOGWorldStore;
struct FOGTurnBattleState;
struct FOGWorldEvent;
class FJsonObject;
class FOGTurnBattle;

namespace OGCombatIntentKnowledge
{
/** Typed addressing and projection of one actual committed action. No
 * inferred perception of other units or private combat authority. */
void CollectParticipants(const FOGWorldEvent& Event,const TSharedPtr<FJsonObject>& Payload,TArray<FOGEntityId>& Participants);
bool ProjectParticipant(const FOGWorldEvent& Event,const TSharedPtr<FJsonObject>& Payload,
    const FOGEntityId& Participant,TSharedPtr<FJsonObject>& Out);

/** An absent/stale/ambiguous suggestion succeeds with an invalid Preferred.
 * Only one existing current live preflight can be selected. No mutation. */
bool TryRecommendKnownTurn(IOGWorldStore& Store,const FOGTurnBattle& Battle,
    const FOGEntityId& Participant,const FOGEntityId& PriorReceipt,int64 Tick,
    const TArray<FOGResolvedCombatAction>& Preflighted,FOGEntityId& Preferred,FString& DecisionJson,FString& Error);

/** Learn from resolved actions that reach the Ruler's own combatants. */
bool RecordObservedAction(IOGWorldStore& Store, const FOGTurnBattleState& Before, const FOGEntityId& Ruler,
    const FOGResolvedCombatAction& Action, const FOGWorldEvent& Event, FString& Error);

/** Empty when the specific staged skill and branch have no confirmed observation. */
FString ReadKnownIntent(const IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGCombatUnitState& Source,
    const FOGResolvedCombatAction& Action);
}
