#pragma once

#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"

class FJsonObject;
class IOGWorldStore;

/** WorldStore state for an exact member of the original region population. */
struct FOGEcologySourceState
{
    FOGEntityId Id, Location;
    FOGContentId HarvestRule;
    TSharedPtr<FJsonObject> Payload;
    int64 CreatedAt = 0;
    bool bRemoved = false;

    static FOGEntityId SourceId(const FString& OriginalId);
    bool Read(IOGWorldStore& Store, const FString& OriginalId, FString& Error);
    bool Write(IOGWorldStore& Store, bool bRemove, FString& Error);
    bool IsKnownTo(IOGWorldStore& Store, const FOGEntityId& Ruler, bool& bKnown, FString& Error) const;
    static bool Survey(IOGWorldStore& Store, const FString& OriginalId, const FOGEntityId& Location,
        const FOGContentId& Rule, const FOGEntityId& Ruler, const FOGEntityId& Observer,
        int64 Tick, FString& Error);
};
