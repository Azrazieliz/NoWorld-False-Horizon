#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGNativeCombatSpatialQuery.h"
#include "Engine/World.h"

FOGCombatSpatialConditionResolver UOGGameCoreSubsystem::MakeCanonicalCombatSpatialResolver()
{
    const TWeakObjectPtr<UOGGameCoreSubsystem> Owner(this); const IOGWorldStore* Expected=WorldStore.Get();
    return [Owner,Expected](const FOGTurnBattleState& State,const FOGCombatUnitState& Source,
        const FOGCombatUnitState& Target,const FOGNativeConditionNode& Condition,bool& Pass,FString& Error)
    {
        Pass=false; auto* Core=Owner.Get(); auto* Store=Core?Core->GetWorldStore():nullptr;
        if (!IsInGameThread() || !Core || !Core->IsCoreReady() || !Store || Store!=Expected || !Store->IsOpen() ||
            (Store->IsWriteTransactionActive() && (!Core->bSubmittingNativeAction || !Core->bEvaluatingCanonicalCombatTransaction)))
        { Error=TEXT("Spatial mechanics require their actual canonical World and owning action boundary."); return false; }
        auto* World=Core->GetWorld();
        if (!World) { Error=TEXT("The actual native World for spatial mechanics is unavailable."); return false; }
        return FOGNativeCombatSpatialQuery::Evaluate(*World,State,Source,Target,Condition,Pass,Error);
    };
}
