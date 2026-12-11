#pragma once
#include "CoreMinimal.h"
#include "Combat/OGNativeMechanicalCondition.h"

class UWorld;
class AActor;
struct FOGTurnBattleState;
struct FOGCombatUnitState;

/** Read-only native geometry shared by conditional mechanics and actual
 * World delivery. A query supplies no contacts, displacement or damage. */
class OFFLINEGAME_API FOGNativeCombatSpatialQuery
{
public:
    static bool Evaluate(UWorld& World,const FOGTurnBattleState& State,
        const FOGCombatUnitState& Source,const FOGCombatUnitState& Target,
        const FOGNativeConditionNode& Node,bool& Matched,FString& Error);
    static bool LineOfSight(UWorld& World,const AActor& Source,const AActor& Target,
        const FVector& From,const FVector& To,ECollisionChannel Channel,bool TraceComplex,
        bool& Visible,FString& Error,const AActor* AdditionalIgnored=nullptr);
};
