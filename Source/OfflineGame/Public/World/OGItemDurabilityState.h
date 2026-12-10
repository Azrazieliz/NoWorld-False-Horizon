#pragma once
#include "CoreMinimal.h"

class FJsonObject;

/** Shared interpretation of canonical durability; absent legacy fields retain
 * their original defaults. Malformed fields never mean repaired equipment. */
struct OFFLINEGAME_API FOGItemDurabilityState
{
    int32 ConditionBps=10000;
    bool bBroken=false;
    bool IsUsable() const { return !bBroken && ConditionBps>0; }
    static bool Read(const FString& Json,FOGItemDurabilityState& Out,FString& Error,
        TSharedPtr<FJsonObject>* Document=nullptr);
};
