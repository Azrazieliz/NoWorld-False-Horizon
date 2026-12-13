#pragma once
#if WITH_EDITOR
#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
class FJsonObject;
/** Exports actual validated native objects in the existing packaging descriptor
 * contract. It does not infer a definition from its original source JSON. */
TSharedPtr<FJsonObject> OGExportProducedBundle(const UOGDefinitionBundle& Bundle,
    const TMap<FString,TArray<FOGDefinitionReference>>& Required,
    const TMap<FString,TArray<FOGDefinitionReference>>& Observed,const TArray<FString>& NativeReferences);
#endif
