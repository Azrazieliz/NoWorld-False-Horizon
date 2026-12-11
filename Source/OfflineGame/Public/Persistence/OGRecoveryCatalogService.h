#pragma once

#include "CoreMinimal.h"

struct OFFLINEGAME_API FOGBackupCatalogEntry
{
    FString BackupId;
    FString BackupPathOrUri;
    int32 SchemaVersion = 0;
    FString WorldIdentity;
    FString CreatedUtc;
    FString ContentHash;
    FString SourceBuildVersion;
    FName ValidationState = FName(TEXT("unverified"));
};

class OFFLINEGAME_API FOGRecoveryCatalogService
{
public:
    static bool AddOrUpdateEntry(
        const FString& CatalogPath,
        const FOGBackupCatalogEntry& Entry,
        FString& OutError);

    static bool LoadEntries(
        const FString& CatalogPath,
        TArray<FOGBackupCatalogEntry>& OutEntries,
        FString& OutError);

    static bool RemoveEntriesByBackupIds(
        const FString& CatalogPath,
        const TArray<FString>& BackupIds,
        FString& OutError);

    /**
     * Clears authoritative world files. Backups/catalog are preserved unless
     * bDeleteBackups is explicitly true.
     */
    static bool ClearWorld(
        const FString& WorldDatabasePath,
        const FString& CatalogPath,
        const FString& BackupDirectory,
        bool bDeleteBackups,
        FString& OutError,
        bool* OutPriorWorldRetired = nullptr);

    /**
     * Export the canonical world database through SQLite's online-backup path,
     * register it in the recovery catalog and leave the live database untouched.
     */
    static bool ExportWorldBackup(
        const FString& WorldDatabasePath,
        const FString& DestinationBackupPath,
        const FString& CatalogPath,
        const FString& WorldIdentity,
        const FString& SourceBuildVersion,
        FString& OutBackupId,
        FString& OutError);

    /** True when a durable import intent blocks other canonical lifecycle changes. */
    static bool HasInterruptedWorldImport(const FString& WorldPath);

    /** Reconcile an interrupted import before the canonical World is opened. */
    static bool ResolveInterruptedWorldImport(const FString& WorldPath,
        const FString& ArchiveDirectory, bool bExplicitImportRetry, FString& OutError);

    /**
     * Validate/migrate an imported backup on an isolated working copy, preserve
     * the current canonical world, then restore the validated import through
     * SQLite's backup API. Call from recovery/opening flow. The optional
     * live owner callback runs once after isolated staging is validated and
     * before any canonical replacement, to quiesce runtime and classify the
     * prior World. Direct callers must already own a quiesced destination.
     * On failure, a false
     * OutCanonicalWorldSafeToOpen forbids reopening a possibly replaced World.
     */
    static bool ImportWorldBackup(
        const FString& SourceBackupPath,
        const FString& WorldDatabasePath,
        const FString& ProtectedArchiveDirectory,
        const FString& CatalogPath,
        const FString& WorldIdentity,
        const FString& SourceBuildVersion,
        FString& OutPreservedWorldPath,
        FString& OutError,
        bool bPreserveUnreadableWorld = false,
        bool* OutCanonicalWorldSafeToOpen = nullptr,
        const FString& ExpectedSourceHash = FString(),
        TFunction<bool(bool&, FString&)> BeforeCanonicalReplacement = {});

    /** Read-only evidence that a missing primary is not a pristine first launch. */
    static bool HasPriorWorldRecoveryEvidence(const FString& WorldDirectory);

    static FString HashFile(
        const FString& FilePath);
private:
    static bool LoadEntries(const FString& CatalogPath,TArray<FOGBackupCatalogEntry>& OutEntries,
        TArray<uint8>& PreviousBytes,FString& OutError);
    static bool ReadCatalogPublicationImage(const FString& ImagePath,TArray<FOGBackupCatalogEntry>& OutEntries,
        TArray<uint8>& Bytes,FString& OutError);
};
