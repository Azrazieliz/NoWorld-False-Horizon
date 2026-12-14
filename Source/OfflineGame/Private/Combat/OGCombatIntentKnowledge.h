#pragma once

#include "Combat/OGCombatTypes.h"

class IOGWorldStore;
struct FOGTurnBattleState;
struct FOGWorldEvent;
class FJsonObject;

namespace OGCombatIntentKnowledge
{
/** Typed addressing and projection of one actual committed action. No
 * inferred perception of other units or private combat authority. */
void CollectParticipants(const FOGWorldEvent& Event,const TSharedPtr<FJsonObject>& Payload,TArray<FOGEntityId>& Participants);
bool ProjectParticipant(const FOGWorldEvent& Event,const TSharedPtr<FJsonObject>& Payload,
    const FOGEntityId& Participant,TSharedPtr<FJsonObject>& Out);

/** Learn from resolved actions that reach the Ruler's own combatants. */
bool RecordObservedAction(IOGWorldStore& Store, const FOGTurnBattleState& Before, const FOGEntityId& Ruler,
    const FOGResolvedCombatAction& Action, const FOGWorldEvent& Event, FString& Error);

/** Empty when the specific staged skill and branch have no confirmed observation. */
FString ReadKnownIntent(const IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGCombatUnitState& Source,
    const FOGResolvedCombatAction& Action);
}
