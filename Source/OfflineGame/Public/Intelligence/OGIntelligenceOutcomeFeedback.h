#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"

class IOGWorldStore;
class FJsonObject;
struct FOGWorldEvent;

// Read-only evidence projection over the existing canonical effect ledger.
// No simulation, learning weights, new state authority or inferred success.
class OFFLINEGAME_API FOGIntelligenceOutcomeFeedback
{
public:
    static bool ProjectNode(IOGWorldStore& Store,const FOGEntityId& Node,const FOGEntityId& Job,
        const FOGEntityId& Thread,const FOGEntityId& Perspective,int64 Tick,bool bWorldAuthor,
        int32& RemainingEffects,const FOGWorldEvent* CurrentCause,TSharedPtr<FJsonObject>& Out,FString& Error);
};
