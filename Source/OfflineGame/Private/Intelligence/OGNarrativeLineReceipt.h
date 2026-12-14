#pragma once

#include "Persistence/OGWorldStore.h"

// A line actually advanced on the native presenter proves presentation
// only. It is not a discovery, a belief, a choice, or consent to an action.
namespace OGNarrativeLineReceipt
{
bool Find(IOGWorldStore& Store,const FOGEntityId& Document,const FOGEntityId& Viewer,int32 Ordinal,
    const FString& Line,const FOGEntityId& Publication,int64 Tick,FOGWorldEvent& Out,FString& Error);
}
