#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"

class IOGWorldStore;
class FOGOptionalPackageHost;
class FJsonObject;

/** Read-only operands for the actual Domain constructor. Only a current
 * effective controller or the canonical executor's sovereign domain permission
 * exposes a Core. The witness is staleness evidence, never authority.
 *
 * Core records read and Concept objects examined are bounded by the supplied
 * grants. The present store API still materializes kind IDs and each admitted
 * Core's Concept rows; this projection does not claim database pagination.
 * An active-transaction result belongs to that trusted caller and must not be
 * published or cached as committed World state. */
class OFFLINEGAME_API FOGIntelligenceDomainConceptContext
{
public:
    static bool Project(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
        const FOGEntityId& Perspective,int64 Tick,int32 MaximumCoresExamined,
        int32 MaximumConcepts,int32 MaximumEvidenceBytes,
        TSharedPtr<FJsonObject>& Out,FString& Error);
};
