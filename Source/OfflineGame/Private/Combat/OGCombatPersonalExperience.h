#pragma once
#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Events/OGWorldEvent.h"

class IOGWorldStore;
class FOGTurnBattle;
class FJsonObject;
struct FOGAdvancementCombatExperience;

/** A participant's own evidence only. A published result is not itself a
 * grant; learned practice, breakthroughs, costs and live-body changes still
 * require the normal progression service and its retained qualification. */
class FOGCombatPersonalExperience
{
public:
    static FName EventType() { return TEXT("combat.personal_experience"); }
    static FOGEntityId IdFor(const FOGEntityId& Battle,const FOGEntityId& Subject);
    static bool Seal(IOGWorldStore& Store,const FOGTurnBattle& Battle,const FOGWorldEvent& Terminal,
        FJsonObject& Payload,FString& Error);
    static bool Publish(IOGWorldStore& Store,const FOGTurnBattle& Battle,const FOGWorldEvent& Terminal,
        const FJsonObject& Payload,TSet<FOGEntityId>& Issued,FString& Error);
    static bool Verify(IOGWorldStore& Store,const FOGWorldEvent& Event,const FOGEntityId& Subject,
        const TSharedPtr<FJsonObject>& Payload,FString& Error);
    static bool Satisfies(const FOGAdvancementCombatExperience& Terms,const FJsonObject& Evidence,
        bool& Eligible,FString& Error);
private:
    static bool Gather(IOGWorldStore& Store,const FOGTurnBattle& Battle,const FOGWorldEvent& Terminal,
        TArray<FOGWorldEvent>& Rows,FString& Error);
};
