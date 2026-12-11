#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"

class IOGWorldStore;
class FJsonValue;

/** Read-only typed character operands for the shared authored predicate engine.
 * Exact amounts remain decimal strings; absent evidence remains absent. These
 * queries never create training, vitality, equipment or developmental state. */
class OFFLINEGAME_API FOGCharacterRuleFacts
{
public:
    static bool Read(IOGWorldStore& Store,const FString& Source,const FOGEntityId& Entity,
        const FString& Id,const FString& Field,const FString& Path,const FOGEntityId& Instance,
        int64 Tick,TSharedPtr<FJsonValue>& Out,FString& Error);
};
