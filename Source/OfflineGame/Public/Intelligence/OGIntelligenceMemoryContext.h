#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"

class FJsonObject;

/** Read-only projection of an actual individual's accessible semantic memories.
 * No global history, concealed author evidence, or sealed payload is exposed.
 * An operation still requires the installed memory mechanic and canonical receipt.
 */
class OFFLINEGAME_API FOGIntelligenceMemoryContext
{
public:
    static bool ReadEntry(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGEntityId& Memory,
        int64 Tick,TSharedPtr<FJsonObject>& Out,FString& Error);
    static bool Project(IOGWorldStore& Store,const FOGEntityId& Owner,int64 Tick,int32 MaximumEntries,
        int32 MaximumBytes,TSharedPtr<FJsonObject>& Out,FString& Error);
};
