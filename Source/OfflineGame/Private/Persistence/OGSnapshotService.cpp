#include "Persistence/OGSnapshotService.h"
#include "Persistence/OGRecoveryCatalogService.h"
#include "Persistence/OGSQLiteWorldStore.h"

#include "HAL/FileManager.h"
#include "Misc/Paths.h"

bool FOGSnapshotService::ValidateRecoveryImage(
    const FString& SnapshotPath,
    int32& OutSchemaVersion,
    FString& OutError)
{
    OutSchemaVersion = INDEX_NONE;
    IFileManager& Files = IFileManager::Get();
    if (!Files.FileExists(*SnapshotPath))
    {
        OutError = TEXT("Recovery image does not exist.");
        return false;
    }

    FOGSQLiteWorldStore ValidationStore;
    FString ApplicationReport;
    // The full application validator includes schema, foreign keys, semantic
    // validators and SQLite integrity_check for this exact copied image.
    if (!ValidationStore.OpenExisting(SnapshotPath, OutError) ||
        !ValidationStore.RunApplicationValidation(ApplicationReport, OutError))
    {
        return false;
    }
    const int32 SchemaVersion = ValidationStore.GetSchemaVersion(OutError);
    const bool bCheckpointed = SchemaVersion > 0 && ValidationStore.Checkpoint(OutError);
    ValidationStore.Close();
    if (!bCheckpointed) return false;

    OutSchemaVersion = SchemaVersion;
    return true;
}

bool FOGSnapshotService::CreateRotatingSnapshot(
    IOGWorldStore& Store,
    const FString& SnapshotDirectory,
    int32 KeepCount,
    FString& OutSnapshotPath,
    FString& OutError)
{
    return CreateRotatingSnapshot(
        Store,
        SnapshotDirectory,
        KeepCount,
        FString(),
        FString(),
        FString(),
        OutSnapshotPath,
        OutError);
}

bool FOGSnapshotService::CreateRotatingSnapshot(
    IOGWorldStore& Store,
    const FString& SnapshotDirectory,
    int32 KeepCount,
    const FString& RecoveryCatalogPath,
    const FString& WorldIdentity,
    const FString& SourceBuildVersion,
    FString& OutSnapshotPath,
    FString& OutError)
{
    OutSnapshotPath.Reset();
    OutError.Reset();

    if (!Store.IsOpen())
    {
        OutError = TEXT("Cannot snapshot a closed world store.");
        return false;
    }

    if (SnapshotDirectory.IsEmpty() || KeepCount < 1)
    {
        OutError = TEXT("Snapshot directory must be set and KeepCount must be positive.");
        return false;
    }

    IFileManager& Files = IFileManager::Get();
    if (!Files.MakeDirectory(*SnapshotDirectory, true) &&
        !Files.DirectoryExists(*SnapshotDirectory))
    {
        OutError = FString::Printf(
            TEXT("Failed to create snapshot directory: %s"),
            *SnapshotDirectory);
        return false;
    }

    const FString Timestamp =
        FDateTime::UtcNow().ToString(TEXT("%Y%m%dT%H%M%S"));
    const FString Suffix =
        FGuid::NewGuid().ToString(EGuidFormats::Digits);

    OutSnapshotPath = FPaths::Combine(
        SnapshotDirectory,
        FString::Printf(
            TEXT("world_%s_%s.db"),
            *Timestamp,
            *Suffix));

    if (Files.FileExists(*OutSnapshotPath) || Files.DirectoryExists(*OutSnapshotPath))
    {
        OutSnapshotPath.Reset();
        OutError=TEXT("A recovery snapshot already owns the generated destination; existing files were preserved.");
        return false;
    }
    if (!Store.BackupTo(OutSnapshotPath, OutError))
    {
        OutSnapshotPath.Reset();
        return false;
    }

    int32 SchemaVersion = INDEX_NONE;
    if (!ValidateRecoveryImage(OutSnapshotPath, SchemaVersion, OutError))
    {
        Files.Delete(*OutSnapshotPath, false, true, true);
        OutSnapshotPath.Reset();
        OutError = FString::Printf(TEXT("Snapshot validation failed: %s"), *OutError);
        return false;
    }

    // Publish the validated fallback before making any more space. A failed
    // catalog admission must never destroy the previous recoverable snapshot.
    if (!RecoveryCatalogPath.IsEmpty())
    {
        FOGBackupCatalogEntry Entry;
        Entry.BackupId =
            FPaths::GetBaseFilename(
                OutSnapshotPath);
        Entry.BackupPathOrUri =
            OutSnapshotPath;
        Entry.SchemaVersion =
            SchemaVersion;
        Entry.WorldIdentity =
            WorldIdentity.IsEmpty()
                ? TEXT("offlinegame:canonical_world")
                : WorldIdentity;
        Entry.CreatedUtc =
            FDateTime::UtcNow().ToIso8601();
        Entry.ContentHash =
            FOGRecoveryCatalogService::HashFile(
                OutSnapshotPath);
        Entry.SourceBuildVersion =
            SourceBuildVersion.IsEmpty()
                ? TEXT("unknown")
                : SourceBuildVersion;
        Entry.ValidationState =
            FName(TEXT("validated"));

        if (Entry.ContentHash.IsEmpty())
        {
            OutError=TEXT("The replacement snapshot could not be hashed; prior snapshots were preserved.");
            return false;
        }
        if (!FOGRecoveryCatalogService::AddOrUpdateEntry(
                RecoveryCatalogPath,
                Entry,
                OutError))
        {
            return false;
        }
    }

    TArray<FString> SnapshotFiles;
    TMap<FString, FString> QualifiedHashes;
    const FString CurrentSnapshotFile = FPaths::GetCleanFilename(OutSnapshotPath);
    if (!RecoveryCatalogPath.IsEmpty())
    {
        TArray<FOGBackupCatalogEntry> Entries;
        if (!FOGRecoveryCatalogService::LoadEntries(RecoveryCatalogPath, Entries, OutError))
        {
            return false;
        }
        auto FullPath = [](const FString& Path)
        {
            FString Result = FPaths::ConvertRelativePathToFull(Path);
            FPaths::NormalizeFilename(Result);
            return Result;
        };
        TMap<FString, int32> CatalogPathReferences;
        for (const FOGBackupCatalogEntry& Entry : Entries)
        {
            ++CatalogPathReferences.FindOrAdd(FullPath(Entry.BackupPathOrUri));
        }

        // Catalog insertion order records publication even for multiple
        // snapshots in one second or after a wall-clock correction.
        for (int32 Index = Entries.Num() - 1; Index >= 0; --Index)
        {
            const FOGBackupCatalogEntry& Entry = Entries[Index];
            const FString FileName = FPaths::GetCleanFilename(Entry.BackupPathOrUri);
            const FString EntryPath = FullPath(Entry.BackupPathOrUri);
            const FString ExpectedPath = FullPath(FPaths::Combine(SnapshotDirectory, FileName));
            if (!FileName.StartsWith(TEXT("world_"), ESearchCase::CaseSensitive) ||
                !FileName.EndsWith(TEXT(".db"), ESearchCase::CaseSensitive) ||
                !Entry.BackupId.Equals(FPaths::GetBaseFilename(FileName), ESearchCase::CaseSensitive) ||
                !EntryPath.Equals(ExpectedPath, ESearchCase::CaseSensitive) ||
                CatalogPathReferences.FindRef(EntryPath) != 1 ||
                Entry.ValidationState != TEXT("validated") ||
                Entry.ContentHash.IsEmpty() || !Files.FileExists(*ExpectedPath) ||
                FOGRecoveryCatalogService::HashFile(ExpectedPath) != Entry.ContentHash)
            {
                continue;
            }
            SnapshotFiles.Add(FileName);
            QualifiedHashes.Add(FileName, Entry.ContentHash);
        }
        if (SnapshotFiles.IsEmpty() || !SnapshotFiles[0].Equals(CurrentSnapshotFile, ESearchCase::CaseSensitive))
        {
            OutError = TEXT("The newest rotating snapshot did not retain exclusive catalog ownership; no files were pruned.");
            return false;
        }
    }
    else
    {
        Files.FindFiles(
            SnapshotFiles,
            *FPaths::Combine(SnapshotDirectory, TEXT("world_*.db")),
            true,
            false);

        SnapshotFiles.Sort(
            [&CurrentSnapshotFile](
                const FString& A,
                const FString& B)
            {
                // Preserve the snapshot produced by this call even when multiple
                // snapshots share the same second and random suffix ordering differs.
                if (A == B) return false;
                if (A == CurrentSnapshotFile)
                {
                    return true;
                }
                if (B == CurrentSnapshotFile)
                {
                    return false;
                }
                return A > B;
            });
    }

    TArray<FString> RemovedBackupIds;
    FString RotationError;
    for (int32 Index = KeepCount;
         Index < SnapshotFiles.Num();
         ++Index)
    {
        const FString ObsoletePath =
            FPaths::Combine(
                SnapshotDirectory,
                SnapshotFiles[Index]);

        if (!RecoveryCatalogPath.IsEmpty())
        {
            // Path ownership alone is not authority over a later, different
            // file. Unverified bytes must neither evict good backups nor be deleted.
            const FString* ExpectedHash = QualifiedHashes.Find(SnapshotFiles[Index]);
            if (!ExpectedHash || FOGRecoveryCatalogService::HashFile(ObsoletePath) != *ExpectedHash)
            {
                if (RotationError.IsEmpty())
                    RotationError = FString::Printf(TEXT("An older snapshot changed during rotation and was preserved: %s"), *ObsoletePath);
                continue;
            }
        }

        if (!Files.Delete(
                *ObsoletePath,
                false,
                true,
                true))
        {
            if (RotationError.IsEmpty())
                RotationError=FString::Printf(TEXT("Failed to rotate obsolete snapshot: %s"),*ObsoletePath);
            continue;
        }

        RemovedBackupIds.Add(
            FPaths::GetBaseFilename(
                SnapshotFiles[Index]));
    }

    if (!RecoveryCatalogPath.IsEmpty() &&
        !RemovedBackupIds.IsEmpty() &&
        !FOGRecoveryCatalogService::RemoveEntriesByBackupIds(
            RecoveryCatalogPath,
            RemovedBackupIds,
            OutError))
    {
        return false;
    }

    if (!RotationError.IsEmpty())
    {
        OutError=MoveTemp(RotationError);
        return false;
    }
    return true;
}
