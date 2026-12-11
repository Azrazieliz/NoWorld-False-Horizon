#pragma once
#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Content/OGContentId.h"
#include "UObject/SoftObjectPath.h"

/** A verified installation may expose actual cooked levels for pre-existing
 * canonical locations. This mapping never creates locations, Worlds or travel
 * permissions. Location-local coordinates use the authored level origin. */
struct OFFLINEGAME_API FOGPackagedWorldRegion
{
    FOGEntityId LocationId;
    FSoftObjectPath Level;
};
struct OFFLINEGAME_API FOGWorldRegionManifest
{
    static bool Parse(const FString& Json,TArray<FOGPackagedWorldRegion>& Out,FString& Error,
        FOGContentId* OutDirectorFirstRelease=nullptr);
};
