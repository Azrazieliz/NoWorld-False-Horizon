#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"

class IOGWorldStore;
struct FOGWorldEvent;

namespace OGCharacterVersionReceipts
{
/** Visit this actual copy's later Version changes newest first. Persistent
 * ordering uses the store's append witness, never GUID order within a tick. */
bool VisitAfter(IOGWorldStore& Store,const FOGEntityId& Copy,const FOGWorldEvent& Frontier,
    TFunctionRef<bool(const FOGWorldEvent&)> Visitor,FString& Error);
bool IsCurrent(IOGWorldStore& Store,const FOGEntityId& Copy,const FOGEntityId& Transition,
    int64 Tick,FString& Error);
}
