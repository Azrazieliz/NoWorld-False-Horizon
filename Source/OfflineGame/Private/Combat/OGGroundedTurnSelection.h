#pragma once

#include "Combat/OGCombatTypes.h"
#include "Persistence/OGWorldStore.h"

class FOGTurnBattle;
class UOGGameCoreSubsystem;
class AActor;

/** A transient choice between already legal commands. Neither a grant to
 * operate the actor nor a queued action. Only the matching fallback carries
 * this through the existing physical contact and owning transaction. */
struct FOGGroundedTurnSelection
{
    bool Prioritize(const UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle,const AActor* SourceBody,
        const FOGEntityId& Participant,const FOGEntityId& PriorReceipt,
        TArray<FOGResolvedCombatAction>& Preflighted,int32 FirstUnprioritized,FString& Error);
    const FOGGroundedTurnSelection* For(const FOGResolvedCombatAction& Command) const
    { return Chosen.ActionId.IsValid() && Command.ActionId==Chosen.ActionId ? this : nullptr; }
    bool Capture(const UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle,
        const FOGResolvedCombatAction& Command,FString& Out,FString& Error) const;
    static bool Revalidate(const UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle,
        const FOGResolvedCombatAction& Command,const FString& Staged,FString& Error);
    static bool Annotate(FOGWorldEvent& Actual,const FString& DecisionJson,FString& Error);
private:
    FOGCanonicalReadStamp Stamp;
    FOGEntityId Prior;
    FOGResolvedCombatAction Chosen;
    FString Decision;
    int64 Tick=-1;
    int64 DefinitionRevision=-1;
};
