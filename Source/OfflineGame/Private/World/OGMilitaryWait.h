#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"

class FJsonObject;
class IOGWorldStore;

namespace OGMilitaryWait
{
    /** Returns the same transaction's actual phase or parked receipt. */
    FOGEntityId Reserve(const TSharedPtr<FJsonObject>& State,const TSharedPtr<FJsonObject>& Payload,int64 Due);
    bool ConsumeOwnerWake(IOGWorldStore& Store,const FOGEntityId& Operation,const TSharedPtr<FJsonObject>& State,
        int64 Due,FString& Error);
    bool CommandSummary(const FOGEntityId& Owner,const FOGEntityId& Operation,FString& StateJson,FString& Error);
}
