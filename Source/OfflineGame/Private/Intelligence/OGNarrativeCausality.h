#pragma once

#include "Persistence/OGWorldStore.h"
#include "Dom/JsonObject.h"

// Storage mutation revisions are not World time. Immutable authored bodies
// carry exact creation ticks; mutable outcomes take time from their receipts.
namespace OGNarrativeCausality
{
inline bool Created(const TSharedPtr<FJsonObject>& State,int64& Tick,FString& Error)
{
    FString Text;
    if (State && State->TryGetStringField(TEXT("created_tick"),Text) && LexTryParseString(Tick,*Text) &&
        Tick>=0 && LexToString(Tick)==Text) return true;
    Error=TEXT("The retained narrative source lacks an exact nonnegative creation tick.");
    return false;
}
inline bool Precedes(IOGWorldStore& Store,const FOGWorldEvent& Earlier,const FOGWorldEvent& Later,FString& Error)
{
    bool Proven=false,Before=false;
    if (Earlier.EventId.IsValid() && Later.EventId.IsValid() && Earlier.WorldTick>=0 && Earlier.WorldTick<=Later.WorldTick &&
        Store.WasEventAppendedBefore(Earlier.EventId,Later.EventId,Proven,Before,Error) && Proven && Before) return true;
    if (Error.IsEmpty()) Error=TEXT("The retained narrative consequence lacks its actual earlier cause.");
    return false;
}
}
