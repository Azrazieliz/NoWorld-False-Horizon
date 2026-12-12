#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"

class IOGWorldStore;
class FOGOptionalPackageHost;
class FJsonObject;

/** Projects the actual perspective's own earned native techniques. It does not
 * infer another individual's skills, allocate installed definitions, confer
 * acquisition or make a synthesized technique global content. */
class OFFLINEGAME_API FOGIntelligenceLearnedTechniqueContext
{
public:
    static bool Project(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGEntityId& Perspective,
        int64 Tick,int32 MaximumExamined,int32 MaximumEvidenceBytes,TSharedPtr<FJsonObject>& Out,FString& Error);
    /** Decodes a real compiler result for inspection. This is format conversion,
     * not source admission, acquisition or a mechanical execution forecast. */
    static bool ProjectConstruction(const TSharedPtr<FJsonObject>& Compilation,int32 MaximumNativeBytes,
        TSharedPtr<FJsonObject>& Out,FString& Error);
};
