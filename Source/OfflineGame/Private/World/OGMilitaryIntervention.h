#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"

class FJsonObject;
class IOGWorldStore;
struct FOGStrategicRuleContext;

/** Evidence only. The existing paid military phase, outcome predicates,
 * Director and offline governor remain the sole consequence authority. */
namespace OGMilitaryIntervention
{
    bool Observe(IOGWorldStore& Store,const FOGEntityId& ReceiptId,int64 At,FString& Error);
    bool Verify(IOGWorldStore& Store,const FOGEntityId& Operation,const TSharedPtr<FJsonObject>& State,
        int64 At,FString& Error);
    void Project(const TSharedPtr<FJsonObject>& State,FOGStrategicRuleContext& Context);
    void Retire(const TSharedPtr<FJsonObject>& State);
}
