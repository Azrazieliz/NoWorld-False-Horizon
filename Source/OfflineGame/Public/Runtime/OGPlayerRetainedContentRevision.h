#pragma once
#include "CoreMinimal.h"

/** Presentation-only description of a previously admitted native revision.
 * A listed file is not proof of intact bytes. The existing native restoration
 * command must authenticate its receipt and verify all bytes again. */
struct OFFLINEGAME_API FOGPlayerRetainedRevision
{
    int32 Version=0;
    FString ContentHash;
    bool bFilePresent=false;
    bool operator==(const FOGPlayerRetainedRevision& Other) const
    {
        return Version==Other.Version && ContentHash==Other.ContentHash && bFilePresent==Other.bFilePresent;
    }
};
