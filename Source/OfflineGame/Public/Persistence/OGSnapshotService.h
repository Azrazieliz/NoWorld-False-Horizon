#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"

/**
 * Small rotating SQLite snapshot policy for long-lived offline saves.
 *
 * Snapshots are full SQLite backups, not SaveGame blobs. The newest KeepCount
 * snapshots are retained; older files are deleted only after a validated
 * replacement and, when requested, its recovery catalog entry are published.
 */
class OFFLINEGAME_API FOGSnapshotService
{
public:
    /** Validate and checkpoint a dedicated SQLite recovery image before publication. */
    static bool ValidateRecoveryImage(
        const FString& SnapshotPath,
        int32& OutSchemaVersion,
        FString& OutError);

    static bool CreateRotatingSnapshot(
        IOGWorldStore& Store,
        const FString& SnapshotDirectory,
        int32 KeepCount,
        FString& OutSnapshotPath,
        FString& OutError);

    static bool CreateRotatingSnapshot(
        IOGWorldStore& Store,
        const FString& SnapshotDirectory,
        int32 KeepCount,
        const FString& RecoveryCatalogPath,
        const FString& WorldIdentity,
        const FString& SourceBuildVersion,
        FString& OutSnapshotPath,
        FString& OutError);
};
