#pragma once

#include "Narrative/OGNarrativeService.h"

namespace OGNarrative
{
// One immutable review's catalog membership. These are provenance
// coordinates, not leases or permission to apply a command.
struct FInstalledNarrativeSource
{
    FString Definition;
    FString Owner;
    FString Fragment;
};

bool LoadNarrativeSources(FOGNarrativeCatalog& Merged,
    TMap<FOGContentId,FInstalledNarrativeSource>& Sources,FString& Error);
}
