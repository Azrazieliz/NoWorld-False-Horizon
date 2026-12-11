#pragma once
#include "CoreMinimal.h"
#include "Effects/OGNativeEffectTypes.h"
#include "Combat/OGCombatTypes.h"

class IOGWorldStore;
struct FOGEquipmentCatalog;
struct FOGCombatLogEvent;
struct FOGWorldEvent;
/** Versioned, installed canonical operation handlers. Content selects a supported
 * operation and typed parameters, not a script or a callable supplied by a save.
 * Execute is part of the caller's enclosing action transaction. Its receipt and
 * the resulting character state must commit or roll back with that action. */
class OFFLINEGAME_API FOGCanonicalCombatOperations
{
public:
    static bool Validate(const FOGNativeAbilityEffectOperation& Operation,bool& Harmful,FString& Error);
    static bool ReadVerifiedReceipt(IOGWorldStore& Store,const FOGEntityId& BattleId,const FOGCombatLogEvent& Log,
        int64 LatestTick,FOGWorldEvent& Receipt,FString& Error);
    static bool Execute(IOGWorldStore& Store,const FOGEntityId& BattleId,const FOGResolvedCombatAction& Action,
        const FOGCombatUnitState& Source,FOGCombatUnitState& Target,const FOGNativeAbilityEffectOperation& Operation,
        int32 Index,int64 Tick,FOGEntityId& Receipt,FString& Error,const FOGEquipmentCatalog* AdmittedEquipment=nullptr);
private:
    friend class UOGGameCoreSubsystem;
    /** Only the live Core callback can use its enclosing native vitality commit.
     * Ordinary callers retain the independent equipment/stat transition guard. */
    static bool ExecuteOwned(IOGWorldStore& Store,const FOGEntityId& BattleId,const FOGResolvedCombatAction& Action,
        const FOGCombatUnitState& Source,FOGCombatUnitState& Target,const FOGNativeAbilityEffectOperation& Operation,
        int32 Index,int64 Tick,FOGEntityId& Receipt,FString& Error);
};
