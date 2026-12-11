#pragma once
#include "CoreMinimal.h"
#include "Combat/OGTurnBattle.h"
class IOGWorldStore;

/** Installed code owns this factory. Save data names it and carries data only.
 * A factory receives the reopened Store; it must not retain a prior World's borrowed services.
 * Capture is read-only and runs inside the existing canonical action transaction. */
struct OFFLINEGAME_API FOGCombatRecoveryProvider
{
    FName Id;
    int32 Version=1;
    int32 MinimumReadableVersion=1;
    // Codecs read the retained World while constructing payloads/bindings.
    // Canonical mutation happens only in the rebound action executors.
    TFunction<bool(const FOGTurnBattle&,const IOGWorldStore&,const FOGEntityId&,FString&,FString&)> Capture;
    TFunction<bool(const IOGWorldStore&,const FOGEntityId&,int32,const FString&,FOGCombatRecoveryBindings&,FString&)> Restore;
};
