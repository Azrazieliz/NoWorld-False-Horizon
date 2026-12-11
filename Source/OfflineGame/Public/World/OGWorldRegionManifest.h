#pragma once
#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Content/OGContentId.h"
#include "UObject/SoftObjectPath.h"

class IOGWorldStore;
class FOGOptionalPackageHost;
struct FOGContentPackageRecord;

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
    /** One authenticated first-release association can gate maps, definition
     * bundles, or both. It never grants player activation intent. */
    static bool Parse(const FString& Json,TArray<FOGPackagedWorldRegion>& Out,FString& Error,
        FOGContentId* OutDirectorFirstRelease=nullptr);
    static bool HasCommittedFirstRelease(IOGWorldStore& Store,const FOGContentId& Id,int64 WorldTick,FString& Error);
    /** Ordinary player discovery only. Technical inventory and manual activation retain their own authority. */
    static bool IsPlayerVisible(const FOGContentPackageRecord& Record,IOGWorldStore& Store,
        const FOGOptionalPackageHost* Host,int64 WorldTick);
};
