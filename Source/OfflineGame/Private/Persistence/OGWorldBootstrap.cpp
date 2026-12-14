#include "Persistence/OGWorldBootstrap.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Persistence/OGRecoveryCatalogService.h"
#include "Persistence/OGRecoveryImageCustody.h"
#include "Persistence/OGSQLiteWorldStore.h"
#include "Persistence/OGSQLiteMigrationLedger.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "sqlite/sqlite3.h"

namespace
{
bool OpenReadOnlyDatabase(
    const FString& DatabasePath,
    sqlite3*& OutDatabase,
    FString& OutError)
{
    OutDatabase = nullptr;
    if (!OGRecoveryImageCustody::PlainDatabasePaths(DatabasePath))
    {
        OutError = TEXT("The World image or one of its journal paths is not a plain file location.");
        return false;
    }

    FTCHARToUTF8 PathUtf8(*DatabasePath);
    const int32 Result = sqlite3_open_v2(
        PathUtf8.Get(),
        &OutDatabase,
        SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX,
        nullptr);

    if (Result != SQLITE_OK || OutDatabase == nullptr)
    {
        const FString Detail = OutDatabase
            ? UTF8_TO_TCHAR(sqlite3_errmsg(OutDatabase))
            : TEXT("database handle is null");
        OutError = FString::Printf(
            TEXT("Failed to open world database read-only: %s"),
            *Detail);

        if (OutDatabase)
        {
            sqlite3_close_v2(OutDatabase);
            OutDatabase = nullptr;
        }
        return false;
    }

    sqlite3_extended_result_codes(OutDatabase, 1);
    sqlite3_busy_timeout(OutDatabase, 5000);
    return true;
}

// Keep one idle SQLite handle; data_version is meaningful only on the same
// connection. No read transaction survives to block the final WAL checkpoint.
// Check the physical image too: a VFS may not implement HAS_MOVED, and a
// different database can have the same schema and change counter.
class FMigrationSourceWitness
{
public:
    FMigrationSourceWitness() = default;
    FMigrationSourceWitness(const FMigrationSourceWitness&) = delete;
    FMigrationSourceWitness& operator=(const FMigrationSourceWitness&) = delete;
    ~FMigrationSourceWitness() { Close(); }

    bool Begin(const FString& Source, FString& Error)
    {
        Path = Source;
        return OpenReadOnlyDatabase(Path, Database, Error) &&
            ReadVersion(Version, Error) && VerifyPath(Error) && Images.Capture(Path, false, Error);
    }

    bool Unchanged(FString& Error) const
    {
        sqlite3_int64 Latest = 0;
        if (!Images.Matches(Path, Error) || !ReadVersion(Latest, Error) || !VerifyPath(Error)) return false;
        if (Latest == Version) return true;
        Error = TEXT("The live World changed during isolated migration. The newer World was not replaced.");
        return false;
    }

    bool VerifyPath(FString& Error) const
    {
        int Moved = 0;
        const int Status = sqlite3_file_control(Database, "main", SQLITE_FCNTL_HAS_MOVED, &Moved);
        if (((Status == SQLITE_OK && Moved == 0) || Status == SQLITE_NOTFOUND) &&
            OGRecoveryImageCustody::PlainDatabasePaths(Path) && IFileManager::Get().FileExists(*Path)) return true;
        Error = TEXT("The original World no longer owns its migration path. Recovery files were retained.");
        return false;
    }

    void Close()
    {
        if (Database) sqlite3_close_v2(Database);
        Database = nullptr;
    }

private:
    bool ReadVersion(sqlite3_int64& Out, FString& Error) const
    {
        sqlite3_stmt* Statement = nullptr;
        bool Valid = sqlite3_prepare_v2(Database, "PRAGMA main.data_version;", -1, &Statement, nullptr) == SQLITE_OK &&
            Statement && sqlite3_step(Statement) == SQLITE_ROW && sqlite3_column_type(Statement, 0) == SQLITE_INTEGER;
        if (Valid)
        {
            Out = sqlite3_column_int64(Statement, 0);
            Valid = sqlite3_step(Statement) == SQLITE_DONE;
        }
        if (sqlite3_finalize(Statement) == SQLITE_OK && Valid) return true;
        Error = TEXT("Could not verify the live World revision for migration.");
        return false;
    }

    sqlite3* Database = nullptr;
    sqlite3_int64 Version = 0;
    FString Path;
    OGRecoveryImageCustody::FFileFamily Images;
};

bool ReadSchemaVersionWithoutMutation(
    const FString& DatabasePath,
    int32& OutSchemaVersion,
    FString& OutError)
{
    OutSchemaVersion = INDEX_NONE;
    OutError.Reset();

    sqlite3* Database = nullptr;
    if (!OpenReadOnlyDatabase(DatabasePath, Database, OutError))
    {
        return false;
    }

    sqlite3_stmt* TableStatement = nullptr;
    const char* TableSql =
        "SELECT 1 FROM sqlite_master "
        "WHERE type='table' AND name='schema_migrations' LIMIT 1;";

    if (sqlite3_prepare_v2(
            Database,
            TableSql,
            -1,
            &TableStatement,
            nullptr) != SQLITE_OK)
    {
        OutError = FString::Printf(
            TEXT("Failed to inspect schema_migrations: %s"),
            UTF8_TO_TCHAR(sqlite3_errmsg(Database)));
        sqlite3_close_v2(Database);
        return false;
    }

    const int32 TableStep = sqlite3_step(TableStatement);
    const bool bHasMigrationTable = TableStep == SQLITE_ROW;
    const bool bTableReadOk =
        bHasMigrationTable || TableStep == SQLITE_DONE;
    sqlite3_finalize(TableStatement);

    if (!bTableReadOk)
    {
        OutError = FString::Printf(
            TEXT("Failed to inspect schema_migrations table state: %s"),
            UTF8_TO_TCHAR(sqlite3_errmsg(Database)));
        sqlite3_close_v2(Database);
        return false;
    }

    if (!bHasMigrationTable)
    {
        OutSchemaVersion = 0;
        sqlite3_close_v2(Database);
        return true;
    }

    sqlite3_stmt* VersionStatement = nullptr;
    if (sqlite3_prepare_v2(
            Database,
            OGSQLiteMigrationLedger::ReadSql,
            -1,
            &VersionStatement,
            nullptr) != SQLITE_OK)
    {
        OutError = FString::Printf(
            TEXT("Failed to prepare schema-version inspection: %s"),
            UTF8_TO_TCHAR(sqlite3_errmsg(Database)));
        sqlite3_close_v2(Database);
        return false;
    }

    const int32 VersionStep = sqlite3_step(VersionStatement);
    if (VersionStep == SQLITE_ROW)
    {
        if (!OGSQLiteMigrationLedger::TryReadVersion(VersionStatement, OutSchemaVersion))
        {
            OutError = TEXT("World migration ledger must contain contiguous exact integer versions starting at 1.");
        }
    }
    else
    {
        OutError = FString::Printf(
            TEXT("Failed to read schema version: %s"),
            UTF8_TO_TCHAR(sqlite3_errmsg(Database)));
    }

    sqlite3_finalize(VersionStatement);
    sqlite3_close_v2(Database);
    return OutSchemaVersion != INDEX_NONE;
}

bool CopyDatabaseWithoutMigrating(
    const FString& SourcePath,
    const FString& DestinationPath,
    bool bReplaceExistingDestination,
    FString& OutError,
    bool bLiveSource = false)
{
    OutError.Reset();

    if (!OGRecoveryImageCustody::PlainDatabasePaths(DestinationPath))
    {
        OutError = TEXT("The migration destination or one of its journal paths is not a plain file location.");
        return false;
    }
    IFileManager& Files = IFileManager::Get();
    const FString DestinationDirectory =
        FPaths::GetPath(DestinationPath);

    if (!DestinationDirectory.IsEmpty() &&
        !Files.MakeDirectory(*DestinationDirectory, true) &&
        !Files.DirectoryExists(*DestinationDirectory))
    {
        OutError = FString::Printf(
            TEXT("Failed to create migration recovery directory: %s"),
            *DestinationDirectory);
        return false;
    }

    if (!bReplaceExistingDestination)
    {
        for (const TCHAR* Suffix : {TEXT(""), TEXT("-wal"), TEXT("-shm"), TEXT("-journal")})
        {
            const FString ExistingPath = DestinationPath + Suffix;
            if (Files.FileExists(*ExistingPath) || Files.DirectoryExists(*ExistingPath))
            {
                OutError = TEXT("Migration copy destination or SQLite sidecar already exists; existing files were preserved.");
                return false;
            }
        }
    }

    sqlite3* SourceDatabase = nullptr;
    if (!OpenReadOnlyDatabase(
            SourcePath,
            SourceDatabase,
            OutError))
    {
        return false;
    }

    // Pin a source snapshot before opening the destination. A one-shot backup
    // must not follow later commits or newly introduced journal pages.
    if (sqlite3_exec(SourceDatabase, "BEGIN; SELECT 1 FROM sqlite_master LIMIT 1;", nullptr, nullptr, nullptr) != SQLITE_OK ||
        (!bLiveSource && !OGRecoveryImageCustody::Standalone(SourcePath)) ||
        !OGRecoveryImageCustody::PlainDatabasePaths(DestinationPath))
    {
        OutError = TEXT("Could not pin a stable SQLite migration source and plain destination.");
        sqlite3_close_v2(SourceDatabase);
        return false;
    }

    sqlite3* DestinationDatabase = nullptr;
    FTCHARToUTF8 DestinationUtf8(*DestinationPath);
    const int32 OpenDestinationResult = sqlite3_open_v2(
        DestinationUtf8.Get(),
        &DestinationDatabase,
        SQLITE_OPEN_READWRITE |
            (bReplaceExistingDestination ? 0 : SQLITE_OPEN_CREATE) |
            SQLITE_OPEN_FULLMUTEX,
        nullptr);

    if (OpenDestinationResult != SQLITE_OK ||
        DestinationDatabase == nullptr)
    {
        const FString Detail = DestinationDatabase
            ? UTF8_TO_TCHAR(sqlite3_errmsg(DestinationDatabase))
            : TEXT("database handle is null");
        OutError = FString::Printf(
            TEXT("Failed to open migration copy destination: %s"),
            *Detail);

        if (DestinationDatabase)
        {
            sqlite3_close_v2(DestinationDatabase);
        }
        sqlite3_close_v2(SourceDatabase);
        return false;
    }

    sqlite3_backup* Backup = sqlite3_backup_init(
        DestinationDatabase,
        "main",
        SourceDatabase,
        "main");

    if (!Backup)
    {
        OutError = FString::Printf(
            TEXT("Failed to initialize migration SQLite copy: %s"),
            UTF8_TO_TCHAR(sqlite3_errmsg(DestinationDatabase)));
        sqlite3_close_v2(DestinationDatabase);
        sqlite3_close_v2(SourceDatabase);
        return false;
    }

    const int32 StepResult =
        sqlite3_backup_step(Backup, -1);
    const int32 FinishResult =
        sqlite3_backup_finish(Backup);

    const bool bSucceeded = StepResult == SQLITE_DONE && FinishResult == SQLITE_OK;

    if (!bSucceeded)
    {
        OutError = FString::Printf(
            TEXT("Migration SQLite copy failed: %s"),
            UTF8_TO_TCHAR(sqlite3_errmsg(DestinationDatabase)));
    }

    sqlite3_close_v2(DestinationDatabase);
    sqlite3_close_v2(SourceDatabase);

    if (!bSucceeded && !bReplaceExistingDestination && OGRecoveryImageCustody::Standalone(DestinationPath))
    {
        Files.Delete(*DestinationPath, false, true, true);
    }

    return bSucceeded;
}

bool CheckpointSourceWithoutMigration(
    const FString& DatabasePath,
    FString& OutError)
{
    OutError.Reset();
    if (!OGRecoveryImageCustody::PlainDatabasePaths(DatabasePath))
    {
        OutError = TEXT("A migration checkpoint path changed or became ambiguous.");
        return false;
    }

    sqlite3* Database = nullptr;
    FTCHARToUTF8 PathUtf8(*DatabasePath);
    const int32 OpenResult = sqlite3_open_v2(
        PathUtf8.Get(),
        &Database,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX,
        nullptr);

    if (OpenResult != SQLITE_OK || Database == nullptr)
    {
        const FString Detail = Database
            ? UTF8_TO_TCHAR(sqlite3_errmsg(Database))
            : TEXT("database handle is null");
        OutError = FString::Printf(
            TEXT("Failed to open source database for WAL checkpoint: %s"),
            *Detail);

        if (Database)
        {
            sqlite3_close_v2(Database);
        }
        return false;
    }

    // Initialize the pager on this fresh, migration-free handle. Without a
    // read, the C checkpoint API can report OK without detecting an active WAL.
    const int32 JournalModeResult = sqlite3_exec(
        Database, "PRAGMA main.journal_mode;", nullptr, nullptr, nullptr);
    const int32 CheckpointResult = JournalModeResult == SQLITE_OK
        ? sqlite3_wal_checkpoint_v2(
            Database, "main", SQLITE_CHECKPOINT_TRUNCATE, nullptr, nullptr)
        : JournalModeResult;

    if (CheckpointResult != SQLITE_OK)
    {
        OutError = FString::Printf(
            TEXT("Failed to checkpoint source database before promotion (%d): %s"),
            CheckpointResult, UTF8_TO_TCHAR(sqlite3_errmsg(Database)));
    }

    sqlite3_close_v2(Database);
    return CheckpointResult == SQLITE_OK;
}

void RetireMigrationWorkingImage(const FString& DatabasePath,
    const OGRecoveryImageCustody::FStandaloneImage* Sealed = nullptr)
{
    FString Ignored;
    if (!OGRecoveryImageCustody::Standalone(DatabasePath) || (Sealed && !Sealed->Matches(DatabasePath, Ignored))) return;
    IFileManager& Files = IFileManager::Get();
    Files.Delete(
        *(DatabasePath + TEXT("-wal")),
        false,
        true,
        true);
    Files.Delete(
        *(DatabasePath + TEXT("-shm")),
        false,
        true,
        true);
    Files.Delete(*DatabasePath, false, true, true);
}

bool WriteMigrationReport(
    const FString& ReportPath,
    const FString& Status,
    const FString& DatabasePath,
    const FString& WorkingPath,
    const FOGWorldBootstrapResult& Result,
    const FString& Error,
    FString& OutError)
{
    OutError.Reset();
    if (!OGRecoveryImageCustody::PlainPath(ReportPath))
    {
        OutError = TEXT("The migration report path is not a plain file location.");
        return false;
    }

    TSharedRef<FJsonObject> Root =
        MakeShared<FJsonObject>();

    Root->SetStringField(
        TEXT("generated_utc"),
        FDateTime::UtcNow().ToIso8601());
    Root->SetStringField(TEXT("status"), Status);
    Root->SetStringField(
        TEXT("database_file"),
        FPaths::GetCleanFilename(DatabasePath));
    Root->SetStringField(
        TEXT("working_file"),
        FPaths::GetCleanFilename(WorkingPath));
    Root->SetStringField(
        TEXT("recovery_file"),
        FPaths::GetCleanFilename(
            Result.RecoveryDatabasePath));
    Root->SetNumberField(
        TEXT("source_schema_version"),
        Result.SourceSchemaVersion);
    Root->SetNumberField(
        TEXT("target_schema_version"),
        Result.TargetSchemaVersion);
    Root->SetBoolField(
        TEXT("migration_required"),
        Result.bMigrationRequired);
    Root->SetBoolField(
        TEXT("migration_performed"),
        Result.bMigrationPerformed);
    Root->SetStringField(
        TEXT("validation_report"),
        Result.ValidationReport);
    Root->SetStringField(TEXT("error"), Error);

    FString Json;
    const TSharedRef<TJsonWriter<>> Writer =
        TJsonWriterFactory<>::Create(&Json);

    if (!FJsonSerializer::Serialize(Root, Writer))
    {
        OutError =
            TEXT("Failed to serialize migration report.");
        return false;
    }

    const FString ReportDirectory =
        FPaths::GetPath(ReportPath);
    IFileManager& Files = IFileManager::Get();

    if (!ReportDirectory.IsEmpty() &&
        !Files.MakeDirectory(*ReportDirectory, true) &&
        !Files.DirectoryExists(*ReportDirectory))
    {
        OutError = FString::Printf(
            TEXT("Failed to create migration report directory: %s"),
            *ReportDirectory);
        return false;
    }

    if (!FFileHelper::SaveStringToFile(
            Json,
            *ReportPath,
            FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
    {
        OutError = FString::Printf(
            TEXT("Failed to write migration report: %s"),
            *ReportPath);
        return false;
    }

    return true;
}

bool RestoreAuthoritativeDatabase(
    const FString& DatabasePath,
    const FString& RecoveryPath,
    const OGRecoveryImageCustody::FStandaloneImage& PreservedImage,
    int32 ExpectedSchemaVersion,
    FString& OutError)
{
    if (!PreservedImage.Matches(RecoveryPath, OutError) ||
        !CopyDatabaseWithoutMigrating(RecoveryPath, DatabasePath, true, OutError) ||
        !PreservedImage.Matches(RecoveryPath, OutError))
        return false;

    // The fallback intentionally predates current application validators.
    // Prove the old ledger is back without opening or migrating it again.
    int32 RestoredSchemaVersion = INDEX_NONE;
    if (!ReadSchemaVersionWithoutMutation(DatabasePath, RestoredSchemaVersion, OutError))
        return false;
    if (RestoredSchemaVersion != ExpectedSchemaVersion)
    {
        OutError = FString::Printf(TEXT("Restored migration fallback schema %d does not match preserved schema %d."),
            RestoredSchemaVersion, ExpectedSchemaVersion);
        return false;
    }
    return CheckpointSourceWithoutMigration(DatabasePath, OutError);
}
}

bool FOGWorldBootstrap::PrepareWorld(
    const FString& AbsoluteDatabasePath,
    FOGWorldBootstrapResult& OutResult,
    FString& OutError,
    const FString& RecoveryCatalogPath)
{
    OutResult = FOGWorldBootstrapResult();
    OutError.Reset();

    if (AbsoluteDatabasePath.IsEmpty())
    {
        OutError = TEXT("Database path is empty.");
        return false;
    }
    if (!OGRecoveryImageCustody::PlainDatabasePaths(AbsoluteDatabasePath))
    {
        OutError = TEXT("The World image or one of its journals occupies an ambiguous path. No World was created.");
        return false;
    }

    IFileManager& Files = IFileManager::Get();
    OutResult.TargetSchemaVersion =
        FOGSQLiteWorldStore::LatestSchemaVersion();
    OutResult.bExistingDatabase =
        Files.FileExists(*AbsoluteDatabasePath);

    if (!OutResult.bExistingDatabase)
    {
        // A missing main image with a surviving SQLite sidecar is not a
        // pristine install. Preserve the recovery evidence and refuse creation.
        for (const TCHAR* Suffix : {TEXT("-wal"), TEXT("-shm"), TEXT("-journal")})
        {
            const FString Sidecar = AbsoluteDatabasePath + Suffix;
            if (Files.FileExists(*Sidecar) || Files.DirectoryExists(*Sidecar))
            {
                OutError = FString::Printf(TEXT("Canonical World database is missing but SQLite sidecar remains: %s"), *Sidecar);
                return false;
            }
        }
        return true;
    }

    if (!ReadSchemaVersionWithoutMutation(
            AbsoluteDatabasePath,
            OutResult.SourceSchemaVersion,
            OutError))
    {
        return false;
    }

    if (OutResult.SourceSchemaVersion >
        OutResult.TargetSchemaVersion)
    {
        OutError = FString::Printf(
            TEXT("World schema %d is newer than this build supports (%d)."),
            OutResult.SourceSchemaVersion,
            OutResult.TargetSchemaVersion);
        return false;
    }

    OutResult.bMigrationRequired =
        OutResult.SourceSchemaVersion <
        OutResult.TargetSchemaVersion;

    if (!OutResult.bMigrationRequired)
    {
        return true;
    }

    const FString DatabaseDirectory =
        FPaths::GetPath(AbsoluteDatabasePath);
    const FString RecoveryDirectory =
        FPaths::Combine(
            DatabaseDirectory,
            TEXT("MigrationRecovery"));
    const FString Token =
        FString::Printf(
            TEXT("%s_%s"),
            *FDateTime::UtcNow().ToString(
                TEXT("%Y%m%dT%H%M%S")),
            *FGuid::NewGuid()
                .ToString(EGuidFormats::Digits));

    OutResult.RecoveryDatabasePath =
        FPaths::Combine(
            RecoveryDirectory,
            FString::Printf(
                TEXT("pre_migration_schema_%d_%s.db"),
                OutResult.SourceSchemaVersion,
                *Token));
    OutResult.MigrationReportPath =
        FPaths::Combine(
            RecoveryDirectory,
            FString::Printf(
                TEXT("migration_%d_to_%d_%s.json"),
                OutResult.SourceSchemaVersion,
                OutResult.TargetSchemaVersion,
                *Token));

    const FString WorkingPath =
        AbsoluteDatabasePath +
        FString::Printf(
            TEXT(".migration_%s"),
            *Token);

    FString ReportError;
    FMigrationSourceWitness SourceWitness;
    if (!SourceWitness.Begin(AbsoluteDatabasePath, OutError) ||
        !CopyDatabaseWithoutMigrating(
            AbsoluteDatabasePath,
            OutResult.RecoveryDatabasePath,
            false,
            OutError,
            true))
    {
        WriteMigrationReport(
            OutResult.MigrationReportPath,
            TEXT("recovery_backup_failed"),
            AbsoluteDatabasePath,
            WorkingPath,
            OutResult,
            OutError,
            ReportError);
        return false;
    }

    int32 PreservedSchemaVersion = INDEX_NONE;
    OGRecoveryImageCustody::FStandaloneImage PreservedImage;
    if (!ReadSchemaVersionWithoutMutation(OutResult.RecoveryDatabasePath, PreservedSchemaVersion, OutError) ||
        PreservedSchemaVersion != OutResult.SourceSchemaVersion ||
        !CheckpointSourceWithoutMigration(OutResult.RecoveryDatabasePath, OutError) ||
        !PreservedImage.Capture(OutResult.RecoveryDatabasePath, OutError) ||
        !SourceWitness.Unchanged(OutError))
    {
        if (OutError.IsEmpty())
            OutError = TEXT("The protected migration copy does not match the observed source schema.");
        WriteMigrationReport(
            OutResult.MigrationReportPath,
            TEXT("recovery_verification_failed"),
            AbsoluteDatabasePath,
            WorkingPath,
            OutResult,
            OutError,
            ReportError);
        return false;
    }

    FOGBackupCatalogEntry ArchiveEntry;
    if (!RecoveryCatalogPath.IsEmpty())
    {
        ArchiveEntry.BackupId = TEXT("pre_migration:") + FPaths::GetBaseFilename(OutResult.RecoveryDatabasePath);
        ArchiveEntry.BackupPathOrUri = OutResult.RecoveryDatabasePath;
        ArchiveEntry.SchemaVersion = OutResult.SourceSchemaVersion;
        ArchiveEntry.WorldIdentity = TEXT("offlinegame:canonical_world");
        ArchiveEntry.CreatedUtc = FDateTime::UtcNow().ToIso8601();
        ArchiveEntry.ContentHash = FOGRecoveryCatalogService::HashFile(ArchiveEntry.BackupPathOrUri);
        ArchiveEntry.SourceBuildVersion = TEXT("unknown"); // The prior producing build was not recorded here.
        ArchiveEntry.ValidationState = TEXT("preserved_legacy");
        if (ArchiveEntry.ContentHash.IsEmpty() ||
            !FOGRecoveryCatalogService::AddOrUpdateEntry(RecoveryCatalogPath, ArchiveEntry, OutError))
        {
            if (OutError.IsEmpty()) OutError = TEXT("Could not verify the protected pre-migration archive digest.");
            WriteMigrationReport(OutResult.MigrationReportPath, TEXT("recovery_catalog_refused"),
                AbsoluteDatabasePath, WorkingPath, OutResult, OutError, ReportError);
            return false;
        }
    }

    WriteMigrationReport(
        OutResult.MigrationReportPath,
        TEXT("recovery_preserved"),
        AbsoluteDatabasePath,
        WorkingPath,
        OutResult,
        FString(),
        ReportError);

    // Read through SQLite even though the archive is checkpointed. A raw
    // main-file copy is not authority for any committed journal pages.
    if (!PreservedImage.Matches(OutResult.RecoveryDatabasePath, OutError) ||
        !CopyDatabaseWithoutMigrating(OutResult.RecoveryDatabasePath, WorkingPath, false, OutError))
    {
        OutError = FString::Printf(TEXT("Failed to create migration working copy: %s"), *OutError);
        WriteMigrationReport(
            OutResult.MigrationReportPath,
            TEXT("working_copy_failed"),
            AbsoluteDatabasePath,
            WorkingPath,
            OutResult,
            OutError,
            ReportError);
        return false;
    }

    {
        FOGSQLiteWorldStore WorkingStore;
        FString MigrationError;

        if (!WorkingStore.OpenExisting(
                WorkingPath,
                MigrationError))
        {
            OutError = FString::Printf(
                TEXT("Working-copy migration failed: %s"),
                *MigrationError);
            WriteMigrationReport(
                OutResult.MigrationReportPath,
                TEXT("migration_failed"),
                AbsoluteDatabasePath,
                WorkingPath,
                OutResult,
                OutError,
                ReportError);
            WorkingStore.Close();
            RetireMigrationWorkingImage(WorkingPath);
            return false;
        }

        FString SchemaError;
        const int32 WorkingSchemaVersion =
            WorkingStore.GetSchemaVersion(
                SchemaError);

        if (WorkingSchemaVersion !=
            OutResult.TargetSchemaVersion)
        {
            OutError = FString::Printf(
                TEXT("Working-copy migration reached schema %d instead of %d. %s"),
                WorkingSchemaVersion,
                OutResult.TargetSchemaVersion,
                *SchemaError);
            WriteMigrationReport(
                OutResult.MigrationReportPath,
                TEXT("schema_validation_failed"),
                AbsoluteDatabasePath,
                WorkingPath,
                OutResult,
                OutError,
                ReportError);
            WorkingStore.Close();
            RetireMigrationWorkingImage(WorkingPath);
            return false;
        }

        if (!WorkingStore.RunApplicationValidation(
                OutResult.ValidationReport,
                MigrationError))
        {
            OutError = FString::Printf(
                TEXT("Working-copy validation failed: %s"),
                *MigrationError);
            WriteMigrationReport(
                OutResult.MigrationReportPath,
                TEXT("application_validation_failed"),
                AbsoluteDatabasePath,
                WorkingPath,
                OutResult,
                OutError,
                ReportError);
            WorkingStore.Close();
            RetireMigrationWorkingImage(WorkingPath);
            return false;
        }

        if (!WorkingStore.Checkpoint(MigrationError))
        {
            OutError = FString::Printf(
                TEXT("Working-copy checkpoint failed: %s"),
                *MigrationError);
            WriteMigrationReport(
                OutResult.MigrationReportPath,
                TEXT("working_checkpoint_failed"),
                AbsoluteDatabasePath,
                WorkingPath,
                OutResult,
                OutError,
                ReportError);
            WorkingStore.Close();
            RetireMigrationWorkingImage(WorkingPath);
            return false;
        }

        WorkingStore.Close();
    }

    OGRecoveryImageCustody::FStandaloneImage WorkingImage;
    if (!WorkingImage.Capture(WorkingPath, OutError) ||
        !PreservedImage.Matches(OutResult.RecoveryDatabasePath, OutError))
    {
        WriteMigrationReport(OutResult.MigrationReportPath, TEXT("migration_image_changed"),
            AbsoluteDatabasePath, WorkingPath, OutResult, OutError, ReportError);
        return false;
    }

    if (!RecoveryCatalogPath.IsEmpty())
    {
        // The archive remains at its original schema. The successful isolated
        // working migration qualifies the exact archived bytes for the normal
        // explicit import path, which again migrates only its working image.
        ArchiveEntry.ValidationState = TEXT("validated");
        if (FOGRecoveryCatalogService::HashFile(ArchiveEntry.BackupPathOrUri) != ArchiveEntry.ContentHash ||
            !FOGRecoveryCatalogService::AddOrUpdateEntry(RecoveryCatalogPath, ArchiveEntry, OutError))
        {
            if (OutError.IsEmpty()) OutError = TEXT("The protected pre-migration archive changed during verification.");
            WriteMigrationReport(OutResult.MigrationReportPath, TEXT("recovery_catalog_verification_failed"),
                AbsoluteDatabasePath, WorkingPath, OutResult, OutError, ReportError);
            RetireMigrationWorkingImage(WorkingPath, &WorkingImage);
            return false;
        }
    }

    // Check both the approved archive and working image even when an isolated
    // import calls this bootstrap without publishing a recovery catalog.
    if (!PreservedImage.Matches(OutResult.RecoveryDatabasePath, OutError) ||
        !WorkingImage.Matches(WorkingPath, OutError) || !SourceWitness.Unchanged(OutError))
    {
        WriteMigrationReport(OutResult.MigrationReportPath, TEXT("migration_ownership_changed"),
            AbsoluteDatabasePath, WorkingPath, OutResult, OutError, ReportError);
        return false;
    }
    FString CheckpointError;
    if (!CheckpointSourceWithoutMigration(
            AbsoluteDatabasePath,
            CheckpointError))
    {
        OutError = CheckpointError;
        WriteMigrationReport(
            OutResult.MigrationReportPath,
            TEXT("source_checkpoint_failed"),
            AbsoluteDatabasePath,
            WorkingPath,
            OutResult,
            OutError,
            ReportError);
        RetireMigrationWorkingImage(WorkingPath, &WorkingImage);
        return false;
    }

    // TRUNCATE can legitimately change the main bytes and invalidate WAL
    // caches. Check path ownership again, not a pre-checkpoint byte digest.
    if (!WorkingImage.Matches(WorkingPath, OutError) ||
        !SourceWitness.VerifyPath(OutError) || !OGRecoveryImageCustody::Standalone(AbsoluteDatabasePath))
    {
        if (OutError.IsEmpty()) OutError = TEXT("The migration source is not standalone after its checkpoint.");
        WriteMigrationReport(OutResult.MigrationReportPath, TEXT("promotion_custody_failed"),
            AbsoluteDatabasePath, WorkingPath, OutResult, OutError, ReportError);
        return false;
    }
    SourceWitness.Close();

    // Let SQLite publish the already validated working image as a destination
    // transaction. Never unlink the canonical database or its recovery journal
    // to make way for promotion; SQLite owns recovery of an interrupted copy.
    if (!CopyDatabaseWithoutMigrating(WorkingPath, AbsoluteDatabasePath, true, OutError))
    {
        OutError = FString::Printf(
            TEXT("Transactional promotion of the validated migration working copy failed: %s"),
            *OutError);
        WriteMigrationReport(
            OutResult.MigrationReportPath,
            TEXT("promotion_failed"),
            AbsoluteDatabasePath,
            WorkingPath,
            OutResult,
            OutError,
            ReportError);
        RetireMigrationWorkingImage(WorkingPath, &WorkingImage);
        return false;
    }
    RetireMigrationWorkingImage(WorkingPath, &WorkingImage);

    OutResult.bMigrationPerformed = true;

    int32 PromotedSchemaVersion = INDEX_NONE;
    FString PromotedInspectError;
    if (!ReadSchemaVersionWithoutMutation(
            AbsoluteDatabasePath,
            PromotedSchemaVersion,
            PromotedInspectError) ||
        PromotedSchemaVersion !=
            OutResult.TargetSchemaVersion)
    {
        FString RestoreError;
        const bool bRestored = RestoreAuthoritativeDatabase(
            AbsoluteDatabasePath,
            OutResult.RecoveryDatabasePath,
            PreservedImage,
            OutResult.SourceSchemaVersion,
            RestoreError);

        OutResult.bMigrationPerformed = false;
        OutError = FString::Printf(
            TEXT("Promoted database failed schema verification. %s Restore: %s"),
            *PromotedInspectError,
            bRestored
                ? TEXT("completed")
                : *RestoreError);
        WriteMigrationReport(
            OutResult.MigrationReportPath,
            TEXT("promotion_verification_failed"),
            AbsoluteDatabasePath,
            WorkingPath,
            OutResult,
            OutError,
            ReportError);
        return false;
    }

    {
        FOGSQLiteWorldStore PromotedStore;
        FString ValidationError;
        FString FinalValidationReport;

        const bool bOpened =
            PromotedStore.OpenExisting(
                AbsoluteDatabasePath,
                ValidationError);
        const bool bValidated =
            bOpened &&
            PromotedStore.RunApplicationValidation(
                FinalValidationReport,
                ValidationError);
        PromotedStore.Close();

        if (!bValidated)
        {
            FString RestoreError;
            const bool bRestored = RestoreAuthoritativeDatabase(
                AbsoluteDatabasePath,
                OutResult.RecoveryDatabasePath,
                PreservedImage,
                OutResult.SourceSchemaVersion,
                RestoreError);

            OutResult.bMigrationPerformed = false;
            OutError = FString::Printf(
                TEXT("Promoted database failed final validation: %s Restore: %s"),
                *ValidationError,
                bRestored
                    ? TEXT("completed")
                    : *RestoreError);
            WriteMigrationReport(
                OutResult.MigrationReportPath,
                TEXT("final_validation_failed"),
                AbsoluteDatabasePath,
                WorkingPath,
                OutResult,
                OutError,
                ReportError);
            return false;
        }

        OutResult.ValidationReport =
            FinalValidationReport;
    }

    WriteMigrationReport(
        OutResult.MigrationReportPath,
        TEXT("promoted"),
        AbsoluteDatabasePath,
        WorkingPath,
        OutResult,
        FString(),
        ReportError);

    if (!ReportError.IsEmpty())
    {
        OutError = FString::Printf(
            TEXT("Migration succeeded, but final migration report update failed: %s"),
            *ReportError);
        return false;
    }

    return true;
}
