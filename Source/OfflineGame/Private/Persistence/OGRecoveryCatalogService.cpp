#include "Persistence/OGRecoveryCatalogService.h"
#include "Misc/ScopeExit.h"

#include "Persistence/OGSnapshotService.h"
#include "Persistence/OGSQLiteWorldStore.h"
#include "Persistence/OGWorldBootstrap.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/CriticalSection.h"
#include "Misc/ScopeLock.h"
#include "HAL/PlatformFileManager.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
bool ReadOptionalCatalogText(const FJsonObject& Object,const TCHAR* Field,FString& Out)
{
    return !Object.HasField(Field) || Object.TryGetStringField(Field,Out);
}

FString ExactCatalogIdentityKey(const FString& BackupId)
{
    // Match the exact-byte identity already used for Canvas selection. TSet's
    // FString case behavior cannot collapse distinct case-only IDs in hex.
    const FTCHARToUTF8 Utf8(*BackupId);
    constexpr TCHAR Hex[]=TEXT("0123456789abcdef");
    FString Key;
    Key.Reserve(Utf8.Length()*2);
    for (int32 Index=0;Index<Utf8.Length();++Index)
    {
        const uint8 Byte=static_cast<uint8>(Utf8.Get()[Index]);
        Key.AppendChar(Hex[Byte>>4]);
        Key.AppendChar(Hex[Byte&15]);
    }
    return Key;
}

FCriticalSection RecoveryCatalogPublicationLock;

FString RecoveryCatalogRollbackPath(const FString& CatalogPath)
{
    return CatalogPath+TEXT(".publication-rollback");
}

bool ReadExactCatalogBytes(const FString& Path,TArray<uint8>& Bytes)
{
    Bytes.Reset();
    TUniquePtr<IFileHandle> File(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*Path,false));
    if (!File) return false;
    const int64 Size=File->Size();
    // FString's existing catalog parser consumes an int32 byte count.
    // Read exactly the handle's bytes, without file-reader sentinel padding.
    if (Size<=0 || Size>MAX_int32) return false;
    Bytes.SetNumUninitialized(static_cast<int32>(Size));
    if (!File->Read(Bytes.GetData(),Size) || File->Tell()!=Size || File->Size()!=Size)
    { Bytes.Reset(); return false; }
    return true;
}

bool ReadMatchingCatalogBytes(const FString& Path,const TArray<uint8>& Expected)
{
    TArray<uint8> Observed;
    return ReadExactCatalogBytes(Path,Observed) && Observed==Expected;
}

bool StoreFlushedCatalogImage(const FString& Path,const TArray<uint8>& Bytes,FString& Error)
{
    TUniquePtr<IFileHandle> File(FPlatformFileManager::Get().GetPlatformFile().OpenWrite(*Path));
    if (!File || Bytes.IsEmpty() || !File->Write(Bytes.GetData(),Bytes.Num()) || !File->Flush(true))
    { Error=TEXT("Could not write and flush a staged recovery catalog image."); return false; }
    File.Reset();
    if (!ReadMatchingCatalogBytes(Path,Bytes))
    { Error=TEXT("Staged recovery catalog bytes did not validate."); return false; }
    return true;
}

bool WriteRecoveryCatalogEntries(
    const FString& CatalogPath,
    const TArray<FOGBackupCatalogEntry>& Entries,
    const TArray<uint8>& PreviousBytes,
    FString& OutError)
{
    const FString Directory =
        FPaths::GetPath(CatalogPath);
    if (!Directory.IsEmpty() &&
        !IFileManager::Get().MakeDirectory(
            *Directory,
            true) &&
        !IFileManager::Get().DirectoryExists(
            *Directory))
    {
        OutError =
            TEXT("Failed to create recovery catalog directory.");
        return false;
    }

    TSharedRef<FJsonObject> Root =
        MakeShared<FJsonObject>();
    Root->SetNumberField(
        TEXT("version"),
        1);

    TArray<TSharedPtr<FJsonValue>> JsonEntries;
    for (const FOGBackupCatalogEntry& Item :
         Entries)
    {
        TSharedRef<FJsonObject> Object =
            MakeShared<FJsonObject>();
        Object->SetStringField(
            TEXT("backup_id"),
            Item.BackupId);
        Object->SetStringField(
            TEXT("path_or_uri"),
            Item.BackupPathOrUri);
        Object->SetNumberField(
            TEXT("schema_version"),
            Item.SchemaVersion);
        Object->SetStringField(
            TEXT("world_identity"),
            Item.WorldIdentity);
        Object->SetStringField(
            TEXT("created_utc"),
            Item.CreatedUtc);
        Object->SetStringField(
            TEXT("hash"),
            Item.ContentHash);
        Object->SetStringField(
            TEXT("source_build_version"),
            Item.SourceBuildVersion);
        Object->SetStringField(
            TEXT("validation_state"),
            Item.ValidationState.ToString());
        JsonEntries.Add(
            MakeShared<FJsonValueObject>(
                Object));
    }
    Root->SetArrayField(
        TEXT("entries"),
        JsonEntries);

    FString Json;
    const TSharedRef<TJsonWriter<>> Writer =
        TJsonWriterFactory<>::Create(
            &Json);
    if (!FJsonSerializer::Serialize(Root,Writer))
    { OutError=TEXT("Failed to encode the recovery catalog."); return false; }

    const FTCHARToUTF8 Utf8(*Json);
    TArray<uint8> PublishedImage;
    PublishedImage.Append(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length());
    IFileManager& Files=IFileManager::Get();
    const FString Rollback=RecoveryCatalogRollbackPath(CatalogPath);
    const FString Suffix=TEXT(".tmp_")+FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString Temporary=CatalogPath+Suffix;
    const FString PreviousTemporary=Rollback+Suffix;
    ON_SCOPE_EXIT { Files.Delete(*Temporary,false,true,true); Files.Delete(*PreviousTemporary,false,true,true); };

    if (!StoreFlushedCatalogImage(Temporary,PublishedImage,OutError)) return false;
    // Keep an exact readable predecessor across platform replacement, even
    // when the platform move cannot preserve its existing target on failure.
    if (!PreviousBytes.IsEmpty() && !ReadMatchingCatalogBytes(Rollback,PreviousBytes))
    {
        if (!StoreFlushedCatalogImage(PreviousTemporary,PreviousBytes,OutError)) return false;
        if (!Files.Move(*Rollback,*PreviousTemporary,true,true,false,true) ||
            !ReadMatchingCatalogBytes(Rollback,PreviousBytes))
        { OutError=TEXT("Cannot preserve the previous recovery catalog; the current file was not replaced."); return false; }
    }
    if (!Files.Move(*CatalogPath, *Temporary,true,true,false,true) ||
        !ReadMatchingCatalogBytes(CatalogPath,PublishedImage))
    { OutError=TEXT("Recovery catalog replacement could not be verified; prior catalog bytes were retained."); return false; }

    // Only retire the transient predecessor after verification. If cleanup is
    // refused, a subsequent load still prefers the validated primary.
    Files.Delete(*Rollback,false,true,true);
    return true;
}
}

bool FOGRecoveryCatalogService::LoadEntries(
    const FString& CatalogPath,
    TArray<FOGBackupCatalogEntry>& OutEntries,
    FString& OutError)
{
    FScopeLock Lock(&RecoveryCatalogPublicationLock);
    TArray<uint8> PreviousBytes;
    return LoadEntries(CatalogPath,OutEntries,PreviousBytes,OutError);
}

bool FOGRecoveryCatalogService::LoadEntries(const FString& CatalogPath,TArray<FOGBackupCatalogEntry>& OutEntries,
    TArray<uint8>& PreviousBytes,FString& OutError)
{
    OutEntries.Reset(); PreviousBytes.Reset(); OutError.Reset();
    if (CatalogPath.IsEmpty()) { OutError=TEXT("Recovery catalog path is empty."); return false; }
    IFileManager& Files=IFileManager::Get();
    const FString Rollback=RecoveryCatalogRollbackPath(CatalogPath);
    if (Files.DirectoryExists(*CatalogPath) || Files.DirectoryExists(*Rollback))
    { OutError=TEXT("Recovery catalog path or its rollback image is a directory."); return false; }
    const bool bPrimary=Files.FileExists(*CatalogPath);
    const bool bPrevious=Files.FileExists(*Rollback);
    if (!bPrimary && !bPrevious) return true;
    if (bPrimary && ReadCatalogPublicationImage(CatalogPath,OutEntries,PreviousBytes,OutError)) return true;

    FString RollbackError;
    if (bPrevious && ReadCatalogPublicationImage(Rollback,OutEntries,PreviousBytes,RollbackError))
    { OutError.Reset(); return true; }
    OutEntries.Reset(); PreviousBytes.Reset();
    if (OutError.IsEmpty()) OutError=MoveTemp(RollbackError);
    return false;
}

bool FOGRecoveryCatalogService::ReadCatalogPublicationImage(const FString& ImagePath,
    TArray<FOGBackupCatalogEntry>& OutEntries,TArray<uint8>& Bytes,FString& OutError)
{
    OutEntries.Reset(); Bytes.Reset(); OutError.Reset();
    if (!ReadExactCatalogBytes(ImagePath,Bytes))
    { OutError=TEXT("Failed to read the recovery catalog image."); return false; }
    FString Json;
    FFileHelper::BufferToString(Json,Bytes.GetData(),Bytes.Num());
    TSharedPtr<FJsonObject> Root;
    const TSharedRef<TJsonReader<>> Reader =
        TJsonReaderFactory<>::Create(Json);
    if (!FJsonSerializer::Deserialize(
            Reader,
            Root) ||
        !Root.IsValid())
    {
        OutError =
            TEXT("Recovery catalog is invalid JSON.");
        return false;
    }

    auto Malformed=[&](const TCHAR* Reason)
    {
        OutEntries.Reset();
        OutError=FString::Printf(TEXT("Recovery catalog: %s; original catalog preserved."),Reason);
        return false;
    };

    double Version=0;
    if (Root->HasField(TEXT("version")) &&
        (!Root->HasTypedField<EJson::Number>(TEXT("version")) ||
         !Root->TryGetNumberField(TEXT("version"),Version) || Version!=1))
        return Malformed(TEXT("unsupported or malformed catalog version"));

    // An empty legacy object represents no entries. A present non-array, or
    // a versioned/nonempty envelope missing the list, is not an empty catalog.
    if (!Root->HasField(TEXT("entries")) && Root->Values.IsEmpty()) return true;
    const TArray<TSharedPtr<FJsonValue>>* Entries=nullptr;
    if (!Root->TryGetArrayField(TEXT("entries"),Entries) || !Entries)
        return Malformed(TEXT("entries must be an array"));

    TSet<FString> SeenIds;
    for (const auto& Value:*Entries)
    {
        const TSharedPtr<FJsonObject>* Object=nullptr;
        if (!Value.IsValid() || !Value->TryGetObject(Object) || !Object || !Object->IsValid())
            return Malformed(TEXT("Rows must be exact objects"));

        FOGBackupCatalogEntry Entry;
        if (!(*Object)->TryGetStringField(TEXT("backup_id"),Entry.BackupId) || Entry.BackupId.IsEmpty() ||
            !(*Object)->TryGetStringField(TEXT("path_or_uri"),Entry.BackupPathOrUri) || Entry.BackupPathOrUri.IsEmpty())
            return Malformed(TEXT("a row has no exact backup identity or path"));
        const FString ExactKey=ExactCatalogIdentityKey(Entry.BackupId);
        if (SeenIds.Contains(ExactKey)) return Malformed(TEXT("duplicate exact backup identity"));
        SeenIds.Add(ExactKey);
        // Zero remains the legacy/unknown schema marker. An explicit
        // value must be an exact representable version before narrowing.
        double Schema = 0.0;
        if (const auto* SchemaValue = (*Object)->Values.Find(TEXT("schema_version"));
            SchemaValue &&
            (!SchemaValue->IsValid() || (*SchemaValue)->Type != EJson::Number ||
             !(*SchemaValue)->TryGetNumber(Schema) ||
             !FMath::IsFinite(Schema) || Schema < 0 || Schema > MAX_int32 ||
             FMath::TruncToDouble(Schema) != Schema))
        {
            OutEntries.Reset();
            OutError = TEXT("Recovery catalog contains an invalid schema version; original catalog preserved.");
            return false;
        }
        Entry.SchemaVersion =
            static_cast<int32>(Schema);
        FString Validation;
        if (!ReadOptionalCatalogText(**Object,TEXT("world_identity"),Entry.WorldIdentity) ||
            !ReadOptionalCatalogText(**Object,TEXT("created_utc"),Entry.CreatedUtc) ||
            !ReadOptionalCatalogText(**Object,TEXT("hash"),Entry.ContentHash) ||
            !ReadOptionalCatalogText(**Object,TEXT("source_build_version"),Entry.SourceBuildVersion) ||
            !ReadOptionalCatalogText(**Object,TEXT("validation_state"),Validation))
            return Malformed(TEXT("a row has malformed metadata"));
        Entry.ValidationState=Validation.IsEmpty()?FName(TEXT("unverified")):FName(*Validation);
        OutEntries.Add(MoveTemp(Entry));
    }

    return true;
}

bool FOGRecoveryCatalogService::AddOrUpdateEntry(
    const FString& CatalogPath,
    const FOGBackupCatalogEntry& Entry,
    FString& OutError)
{
    OutError.Reset();

    if (CatalogPath.IsEmpty() ||
        Entry.BackupId.IsEmpty() ||
        Entry.BackupPathOrUri.IsEmpty() ||
        Entry.SchemaVersion < 0 ||
        Entry.WorldIdentity.IsEmpty() ||
        Entry.CreatedUtc.IsEmpty() ||
        Entry.ContentHash.IsEmpty() ||
        Entry.SourceBuildVersion.IsEmpty() ||
        Entry.ValidationState.IsNone())
    {
        OutError =
            TEXT("Recovery catalog entry is incomplete.");
        return false;
    }

    FScopeLock Lock(&RecoveryCatalogPublicationLock);
    TArray<FOGBackupCatalogEntry> Entries;
    TArray<uint8> PreviousBytes;
    if (!LoadEntries(
            CatalogPath,
            Entries,
            PreviousBytes,
            OutError))
    {
        return false;
    }

    bool bReplaced = false;
    for (FOGBackupCatalogEntry& Existing :
         Entries)
    {
        if (Existing.BackupId.Equals(Entry.BackupId,ESearchCase::CaseSensitive))
        {
            // Once an ID has a recorded digest, changing its path or
            // original metadata would relabel a different recovery artifact.
            // Legacy rows without a digest can still be completed through
            // the existing update path; qualification may advance in place.
            if (!Existing.ContentHash.IsEmpty() &&
                (!Existing.BackupPathOrUri.Equals(Entry.BackupPathOrUri, ESearchCase::CaseSensitive) ||
                 !Existing.ContentHash.Equals(Entry.ContentHash, ESearchCase::IgnoreCase) ||
                 (Existing.SchemaVersion > 0 && Existing.SchemaVersion != Entry.SchemaVersion) ||
                 (!Existing.WorldIdentity.IsEmpty() &&
                  !Existing.WorldIdentity.Equals(Entry.WorldIdentity, ESearchCase::CaseSensitive)) ||
                 (!Existing.CreatedUtc.IsEmpty() &&
                  !Existing.CreatedUtc.Equals(Entry.CreatedUtc, ESearchCase::CaseSensitive)) ||
                 (!Existing.SourceBuildVersion.IsEmpty() &&
                  !Existing.SourceBuildVersion.Equals(Entry.SourceBuildVersion, ESearchCase::CaseSensitive))))
            {
                OutError = TEXT("An existing backup ID owns different recovery evidence; its catalog entry was preserved.");
                return false;
            }
            Existing =
                Entry;
            bReplaced =
                true;
            break;
        }
    }
    if (!bReplaced)
    {
        Entries.Add(
            Entry);
    }

    return WriteRecoveryCatalogEntries(
        CatalogPath,
        Entries,
        PreviousBytes,
        OutError);
}

bool FOGRecoveryCatalogService::RemoveEntriesByBackupIds(
    const FString& CatalogPath,
    const TArray<FString>& BackupIds,
    FString& OutError)
{
    OutError.Reset();

    if (CatalogPath.IsEmpty())
    {
        OutError =
            TEXT("Recovery catalog path is empty.");
        return false;
    }

    if (BackupIds.IsEmpty())
    {
        return true;
    }

    FScopeLock Lock(&RecoveryCatalogPublicationLock);
    TArray<FOGBackupCatalogEntry> Entries;
    TArray<uint8> PreviousBytes;
    if (!LoadEntries(
            CatalogPath,
            Entries,
            PreviousBytes,
            OutError))
    {
        return false;
    }

    const int32 Removed=Entries.RemoveAll([&BackupIds](const FOGBackupCatalogEntry& Entry)
    {
        return BackupIds.ContainsByPredicate([&Entry](const FString& Id)
        { return Entry.BackupId.Equals(Id,ESearchCase::CaseSensitive); });
    });
    if (Removed==0) return true;

    return WriteRecoveryCatalogEntries(
        CatalogPath,
        Entries,
        PreviousBytes,
        OutError);
}

bool FOGRecoveryCatalogService::HasPriorWorldRecoveryEvidence(const FString& WorldDirectory)
{
    if (WorldDirectory.IsEmpty()) return false;
    IFileManager& Files = IFileManager::Get();
    const FString CatalogPath = FPaths::Combine(WorldDirectory, TEXT("RecoveryCatalog.json"));
    const FString RollbackCatalog = RecoveryCatalogRollbackPath(CatalogPath);
    if (Files.FileExists(*CatalogPath) || Files.DirectoryExists(*CatalogPath) ||
        Files.FileExists(*RollbackCatalog) || Files.DirectoryExists(*RollbackCatalog))
    {
        return true;
    }

    // An unconfirmed external picker candidate in /Import is not prior
    // canonical history. Only inspect the existing protected World producers.
    for (const TCHAR* Directory : {TEXT("Snapshots"), TEXT("ManualBackups"), TEXT("MigrationRecovery"),
            TEXT("ImportRecovery"), TEXT("ExportStaging"), TEXT("AutoRecoveryStaging")})
    {
        TArray<FString> Images;
        Files.FindFilesRecursive(Images, *FPaths::Combine(WorldDirectory, Directory),
            TEXT("*.db"), true, false);
        if (!Images.IsEmpty()) return true;
    }
    return false;
}

FString FOGRecoveryCatalogService::HashFile(
    const FString& FilePath)
{
    const FMD5Hash Hash =
        FMD5Hash::HashFile(
            *FilePath);
    return Hash.IsValid() ? LexToString(Hash) : FString();
}


bool FOGRecoveryCatalogService::ExportWorldBackup(
    const FString& WorldDatabasePath,
    const FString& DestinationBackupPath,
    const FString& CatalogPath,
    const FString& WorldIdentity,
    const FString& SourceBuildVersion,
    FString& OutBackupId,
    FString& OutError)
{
    OutBackupId.Reset();
    OutError.Reset();

    if (WorldDatabasePath.IsEmpty() ||
        DestinationBackupPath.IsEmpty() ||
        CatalogPath.IsEmpty() ||
        WorldIdentity.IsEmpty() ||
        SourceBuildVersion.IsEmpty())
    {
        OutError =
            TEXT("Manual world export requires source, destination, catalog, world identity and build version.");
        return false;
    }

    IFileManager& Files = IFileManager::Get();
    if (!Files.FileExists(*WorldDatabasePath))
    {
        OutError =
            TEXT("Canonical world database does not exist.");
        return false;
    }

    const FString DestinationDirectory =
        FPaths::GetPath(DestinationBackupPath);
    if (!DestinationDirectory.IsEmpty() &&
        !Files.MakeDirectory(
            *DestinationDirectory,
            true) &&
        !Files.DirectoryExists(
            *DestinationDirectory))
    {
        OutError =
            TEXT("Failed to create manual export directory.");
        return false;
    }

    FOGSQLiteWorldStore Store;
    if (!Store.OpenExisting(
            WorldDatabasePath,
            OutError))
    {
        return false;
    }

    FString SchemaError;
    const int32 SchemaVersion =
        Store.GetSchemaVersion(SchemaError);
    if (!SchemaError.IsEmpty() ||
        SchemaVersion <= 0)
    {
        Store.Close();
        OutError =
            SchemaError.IsEmpty()
                ? TEXT("Manual export could not determine source schema version.")
                : SchemaError;
        return false;
    }

    FString ApplicationReport;
    if (!Store.RunApplicationValidation(ApplicationReport, OutError))
    {
        OutError = FString::Printf(TEXT("Canonical World is not valid for export: %s"), *OutError);
        Store.Close();
        return false;
    }

    // A previous validated export still owns its path and byte digest.
    // Serialize the destination admission and publication across manual exports.
    static FCriticalSection ManualExportMutex;
    FScopeLock ExportLock(&ManualExportMutex);
    for (const TCHAR* Suffix : {TEXT(""), TEXT("-wal"), TEXT("-shm"), TEXT("-journal")})
    {
        const FString ExistingPath = DestinationBackupPath + Suffix;
        if (Files.FileExists(*ExistingPath) || Files.DirectoryExists(*ExistingPath))
        {
            Store.Close();
            OutError = TEXT("Manual export destination is already occupied; previous recovery files were preserved.");
            return false;
        }
    }

    if (!Store.BackupTo(
            DestinationBackupPath,
            OutError))
    {
        Store.Close();
        return false;
    }
    Store.Close();

    // Validate the actual recovery image, not just its hash. Checkpoint before
    // hashing so the catalog matches the self-contained file exported by SAF.
    FOGSQLiteWorldStore VerificationStore;
    if (!VerificationStore.OpenExisting(DestinationBackupPath, OutError) ||
        !VerificationStore.RunApplicationValidation(ApplicationReport, OutError) ||
        !VerificationStore.Checkpoint(OutError))
    {
        OutError = FString::Printf(TEXT("Manual export recovery image was not validated: %s"), *OutError);
        return false;
    }
    VerificationStore.Close();

    const FString Hash =
        HashFile(DestinationBackupPath);
    if (Hash.IsEmpty())
    {
        OutError =
            TEXT("Manual export backup hash could not be computed.");
        return false;
    }

    const FString BackupId =
        FString::Printf(
            TEXT("manual_export:%s"),
            *FGuid::NewGuid().ToString(
                EGuidFormats::DigitsWithHyphensLower));

    FOGBackupCatalogEntry Entry;
    Entry.BackupId = BackupId;
    Entry.BackupPathOrUri =
        DestinationBackupPath;
    Entry.SchemaVersion =
        SchemaVersion;
    Entry.WorldIdentity =
        WorldIdentity;
    Entry.CreatedUtc =
        FDateTime::UtcNow().ToIso8601();
    Entry.ContentHash =
        Hash;
    Entry.SourceBuildVersion =
        SourceBuildVersion;
    Entry.ValidationState =
        FName(TEXT("validated"));

    if (!AddOrUpdateEntry(
            CatalogPath,
            Entry,
            OutError))
    {
        return false;
    }

    OutBackupId = BackupId;
    return true;
}

namespace
{
FString ImportIntentPath(const FString& WorldPath)
{
    return WorldPath + TEXT(".import-pending");
}

constexpr int64 MaxImportIntentBytes = 4096;
const TCHAR* const ImportDatabaseSuffixes[] = {TEXT(""), TEXT("-wal"), TEXT("-shm"), TEXT("-journal")};

bool WriteImportIntent(const FString& WorldPath, const FString& Mode, const FString& ArchivePath,
    const TArray<FString>& Suffixes, FString& OutError)
{
    IFileManager& Files = IFileManager::Get();
    const FString Path = ImportIntentPath(WorldPath);
    if (Files.FileExists(*Path) || Files.DirectoryExists(*Path))
    {
        OutError = TEXT("An earlier World import still requires recovery.");
        return false;
    }

    auto Intent = MakeShared<FJsonObject>();
    Intent->SetStringField(TEXT("mode"), Mode);
    Intent->SetStringField(TEXT("archive"), FPaths::GetCleanFilename(ArchivePath));
    auto Hashes = MakeShared<FJsonObject>();
    for (const FString& Suffix : Suffixes)
    {
        const FString File = ArchivePath + Suffix;
        const FString Digest = FOGRecoveryCatalogService::HashFile(File);
        if (Digest.IsEmpty())
        {
            OutError = TEXT("A protected import rollback file is missing or cannot be verified.");
            return false;
        }
        Hashes->SetStringField(Suffix, Digest);
    }
    Intent->SetObjectField(TEXT("hashes"), Hashes);
    FString Json;
    const auto Writer = TJsonWriterFactory<>::Create(&Json);
    if (!FJsonSerializer::Serialize(Intent, Writer))
    {
        OutError = TEXT("Could not encode the World import recovery intent.");
        return false;
    }

    const FTCHARToUTF8 Utf8(*Json);
    if (Utf8.Length() <= 0 || Utf8.Length() > MaxImportIntentBytes)
    {
        OutError = TEXT("The World import intent could not be represented within the recovery reader limit.");
        return false;
    }
    const auto MatchesIntent = [&](const FString& Candidate)
    {
        TArray<uint8> Bytes;
        return Files.FileSize(*Candidate) == Utf8.Length() &&
            ReadExactCatalogBytes(Candidate, Bytes) && Bytes.Num() == Utf8.Length() &&
            FMemory::Memcmp(Bytes.GetData(), Utf8.Get(), Utf8.Length()) == 0;
    };

    const FString Temporary = Path + TEXT(".tmp_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    ON_SCOPE_EXIT { Files.Delete(*Temporary, false, true, true); };
    {
        TUniquePtr<IFileHandle> File(FPlatformFileManager::Get().GetPlatformFile().OpenWrite(*Temporary));
        if (!File || !File->Write(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length()) || !File->Flush(true))
        {
            OutError = TEXT("Could not flush the World import recovery intent; no World was replaced.");
            return false;
        }
    }

    if (!MatchesIntent(Temporary) ||
        !Files.Move(*Path, *Temporary, false, false, false, true) ||
        !MatchesIntent(Path))
    {
        OutError = TEXT("Could not publish the World import recovery intent; no World was replaced.");
        return false;
    }
    return true;
}
}

bool FOGRecoveryCatalogService::HasInterruptedWorldImport(const FString& WorldPath)
{
    const FString Path = ImportIntentPath(WorldPath);
    IFileManager& Files = IFileManager::Get();
    return Files.FileExists(*Path) || Files.DirectoryExists(*Path);
}

bool FOGRecoveryCatalogService::ResolveInterruptedWorldImport(
    const FString& WorldPath, const FString& ArchiveDirectory, bool bExplicitImportRetry, FString& OutError)
{
    OutError.Reset();
    IFileManager& Files = IFileManager::Get();
    const FString Path = ImportIntentPath(WorldPath);
    if (!HasInterruptedWorldImport(WorldPath)) return true;

    FString Json, Mode, Archive;
    TSharedPtr<FJsonObject> Intent;
    const TSharedPtr<FJsonObject>* Hashes = nullptr;
    if (Files.FileSize(*Path) > MaxImportIntentBytes ||
        !FFileHelper::LoadFileToString(Json, *Path) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Intent) ||
        !Intent.IsValid() || !Intent->TryGetStringField(TEXT("mode"), Mode) ||
        !Intent->TryGetStringField(TEXT("archive"), Archive) ||
        !Intent->TryGetObjectField(TEXT("hashes"), Hashes) || !Hashes || !Hashes->IsValid() ||
        (Mode != TEXT("empty") && Mode != TEXT("sqlite") && Mode != TEXT("raw")))
    {
        OutError = TEXT("The pending World import record is invalid. No World was opened or replaced.");
        return false;
    }

    const auto& HashObject = **Hashes;
    const bool bEmpty = Mode == TEXT("empty");
    const bool bSqlite = Mode == TEXT("sqlite");
    if (bEmpty ? (!Archive.IsEmpty() || !HashObject.Values.IsEmpty()) :
        (Archive != FPaths::GetCleanFilename(Archive) || !Archive.StartsWith(TEXT("pre_import_")) ||
         !Archive.EndsWith(TEXT(".db")) || Archive.Find(TEXT(":"), ESearchCase::CaseSensitive) != INDEX_NONE ||
         !HashObject.HasTypedField<EJson::String>(TEXT("")) || (bSqlite && HashObject.Values.Num() != 1)))
    {
        OutError = TEXT("The pending World import archive proof is invalid.");
        return false;
    }

    const FString ArchivePath = FPaths::Combine(ArchiveDirectory, Archive);
    for (const auto& Pair : HashObject.Values)
    {
        const bool bKnownSuffix = Pair.Key.IsEmpty() || Pair.Key == TEXT("-wal") ||
            Pair.Key == TEXT("-shm") || Pair.Key == TEXT("-journal");
        FString Expected;
        const FString File = ArchivePath + Pair.Key;
        if (!bKnownSuffix || !HashObject.TryGetStringField(Pair.Key, Expected) ||
            Expected.IsEmpty() || !Files.FileExists(*File) || HashFile(File) != Expected)
        {
            OutError = TEXT("The protected World import archive is unavailable or changed. The import remains pending.");
            return false;
        }
    }

    for (const TCHAR* Suffix : ImportDatabaseSuffixes)
    {
        const FString Target = WorldPath + Suffix;
        if (Files.DirectoryExists(*Target))
        {
            OutError = FString::Printf(TEXT("An unexpected directory occupies a World recovery path: %s. The import remains pending."), *Target);
            return false;
        }
    }

    if (bSqlite)
    {
        // The SQLite destination transaction can be attempted again after an
        // interruption: the protected source is not itself modified.
        FOGSQLiteWorldStore RestoreStore;
        FString Report;
        if (!RestoreStore.Open(WorldPath, OutError) ||
            !RestoreStore.RestoreFrom(ArchivePath, OutError) ||
            !RestoreStore.RunApplicationValidation(Report, OutError) ||
            !RestoreStore.Checkpoint(OutError))
        {
            return false;
        }
        RestoreStore.Close();
    }
    else
    {
        for (const TCHAR* Suffix : ImportDatabaseSuffixes)
        {
            const FString Target = WorldPath + Suffix;
            FString Expected;
            if (HashObject.TryGetStringField(Suffix, Expected))
            {
                if (Files.Copy(*Target, *(ArchivePath + Suffix), true, true) != COPY_OK ||
                    HashFile(Target) != Expected)
                {
                    OutError = TEXT("Could not restore a protected World file. The import remains pending.");
                    return false;
                }
            }
            else if (Files.FileExists(*Target) && !Files.Delete(*Target, true, true, true))
            {
                OutError = TEXT("Could not remove a partial imported World file. The import remains pending.");
                return false;
            }
        }
        if (bEmpty)
        {
            // Keep the empty-origin intent until an explicitly selected new
            // import commits. A normal restart must not silently create a save.
            if (bExplicitImportRetry) return true;
            OutError = TEXT("The first World import was interrupted. Choose Import Backup again.");
            return false;
        }
    }

    if (!Files.Delete(*Path, true, true, true))
    {
        OutError = TEXT("The previous World was restored, but the pending import record could not be retired.");
        return false;
    }
    return true;
}

bool FOGRecoveryCatalogService::ImportWorldBackup(
    const FString& SourceBackupPath,
    const FString& WorldDatabasePath,
    const FString& ProtectedArchiveDirectory,
    const FString& CatalogPath,
    const FString& WorldIdentity,
    const FString& SourceBuildVersion,
    FString& OutPreservedWorldPath,
    FString& OutError,
    bool bPreserveUnreadableWorld,
    bool* OutCanonicalWorldSafeToOpen,
    const FString& ExpectedSourceHash,
    TFunction<bool(bool&, FString&)> BeforeCanonicalReplacement)
{
    OutPreservedWorldPath.Reset();
    OutError.Reset();
    if (OutCanonicalWorldSafeToOpen)
    {
        *OutCanonicalWorldSafeToOpen = !bPreserveUnreadableWorld &&
            !HasInterruptedWorldImport(WorldDatabasePath);
    }

    if (SourceBackupPath.IsEmpty() ||
        WorldDatabasePath.IsEmpty() ||
        ProtectedArchiveDirectory.IsEmpty() ||
        CatalogPath.IsEmpty() ||
        WorldIdentity.IsEmpty() ||
        SourceBuildVersion.IsEmpty())
    {
        OutError =
            TEXT("Manual world import requires source, destination, protected archive, catalog, world identity and build version.");
        return false;
    }

    FString SourceFull =
        FPaths::ConvertRelativePathToFull(
            SourceBackupPath);
    FString TargetFull =
        FPaths::ConvertRelativePathToFull(
            WorldDatabasePath);
    FPaths::NormalizeFilename(SourceFull);
    FPaths::NormalizeFilename(TargetFull);
    if (SourceFull.Equals(
            TargetFull,
            ESearchCase::IgnoreCase))
    {
        OutError =
            TEXT("Import source must not be the canonical world database itself.");
        return false;
    }

    IFileManager& Files =
        IFileManager::Get();
    if (!Files.FileExists(
            *SourceBackupPath))
    {
        OutError =
            TEXT("Import source backup does not exist.");
        return false;
    }

    const FString TargetDirectory =
        FPaths::GetPath(
            WorldDatabasePath);
    if (!TargetDirectory.IsEmpty() &&
        !Files.MakeDirectory(
            *TargetDirectory,
            true) &&
        !Files.DirectoryExists(
            *TargetDirectory))
    {
        OutError =
            TEXT("Failed to create canonical world directory for import.");
        return false;
    }

    if (!Files.MakeDirectory(
            *ProtectedArchiveDirectory,
            true) &&
        !Files.DirectoryExists(
            *ProtectedArchiveDirectory))
    {
        OutError =
            TEXT("Failed to create protected recovery archive directory.");
        return false;
    }

    const FString ImportSessionId =
        FGuid::NewGuid().ToString(
            EGuidFormats::DigitsWithHyphensLower);
    const FString StagingDirectory =
        FPaths::Combine(
            TargetDirectory,
            TEXT("ImportStaging"),
            ImportSessionId);
    if (!Files.MakeDirectory(
            *StagingDirectory,
            true))
    {
        OutError =
            TEXT("Failed to create isolated import staging directory.");
        return false;
    }

    const FString StagingDatabasePath =
        FPaths::Combine(
            StagingDirectory,
            TEXT("ImportedWorld.db"));

    auto CleanupStaging =
        [&Files, &StagingDirectory]()
        {
            Files.DeleteDirectory(
                *StagingDirectory,
                false,
                true);
        };

    // Import accepts a standalone backup image, not a live SQLite database.
    // Copying only the main file can silently omit committed WAL pages (or
    // bypass a rollback journal) while the copied image still passes integrity.
    const auto HasStandaloneImportSource = [&]()
    {
        for (const TCHAR* Suffix : {TEXT("-wal"), TEXT("-journal")})
        {
            const FString Sidecar = SourceBackupPath + Suffix;
            if (Files.DirectoryExists(*Sidecar) ||
                (Files.FileExists(*Sidecar) && Files.FileSize(*Sidecar) != 0))
            {
                return false;
            }
        }
        return true;
    };
    if (!HasStandaloneImportSource())
    {
        CleanupStaging();
        OutError = TEXT("Import requires a standalone World backup. Export the source as a backup before importing; no World was replaced.");
        return false;
    }
    const FString RequestedSourceHash = HashFile(SourceBackupPath);
    if (!ExpectedSourceHash.IsEmpty() && RequestedSourceHash != ExpectedSourceHash)
    {
        CleanupStaging();
        OutError = TEXT("The backup bytes no longer match the confirmed catalog entry. No World was replaced.");
        return false;
    }
    if (RequestedSourceHash.IsEmpty() || Files.Copy(
            *StagingDatabasePath,
            *SourceBackupPath,
            true,
            true) != COPY_OK)
    {
        CleanupStaging();
        OutError =
            TEXT("Failed to copy import source into isolated staging.");
        return false;
    }

    // The catalog points at the original backup, not its migrated working
    // image. Bind the receipt to the exact original bytes that entered staging.
    const FString StagedOriginalHash = HashFile(StagingDatabasePath);
    if (StagedOriginalHash.IsEmpty() || StagedOriginalHash != RequestedSourceHash ||
        !HasStandaloneImportSource())
    {
        CleanupStaging();
        OutError = TEXT("The import source changed while it was being copied. No World was replaced.");
        return false;
    }

    FOGWorldBootstrapResult ImportBootstrap;
    if (!FOGWorldBootstrap::PrepareWorld(
            StagingDatabasePath,
            ImportBootstrap,
            OutError))
    {
        CleanupStaging();
        return false;
    }

    FOGSQLiteWorldStore StagedStore;
    if (!StagedStore.OpenExisting(
            StagingDatabasePath,
            OutError))
    {
        CleanupStaging();
        return false;
    }

    // PrepareWorld is a migration guard and returns early for a current
    // schema. Validate all staged imports before any canonical replacement.
    FString StagedApplicationReport;
    if (!StagedStore.RunApplicationValidation(StagedApplicationReport, OutError))
    {
        OutError = FString::Printf(TEXT("Staged World failed import validation: %s"), *OutError);
        StagedStore.Close();
        CleanupStaging();
        return false;
    }

    FString StagedSchemaError;
    const int32 ImportedSchemaVersion =
        StagedStore.GetSchemaVersion(
            StagedSchemaError);
    StagedStore.Close();
    if (!StagedSchemaError.IsEmpty() ||
        ImportedSchemaVersion <= 0 ||
        ImportedSchemaVersion != ImportBootstrap.TargetSchemaVersion)
    {
        CleanupStaging();
        OutError =
            StagedSchemaError.IsEmpty()
                ? TEXT("Validated import does not match the target schema version.")
                : StagedSchemaError;
        return false;
    }

    if (!HasStandaloneImportSource() || HashFile(SourceBackupPath) != StagedOriginalHash)
    {
        CleanupStaging();
        OutError = TEXT("The import source changed during validation. No World was replaced.");
        return false;
    }

    if (BeforeCanonicalReplacement)
    {
        if (!BeforeCanonicalReplacement(bPreserveUnreadableWorld, OutError))
        {
            if (OutCanonicalWorldSafeToOpen) *OutCanonicalWorldSafeToOpen = false;
            CleanupStaging();
            return false;
        }
        if (OutCanonicalWorldSafeToOpen)
            *OutCanonicalWorldSafeToOpen = !bPreserveUnreadableWorld && !HasInterruptedWorldImport(WorldDatabasePath);
        if (!HasStandaloneImportSource() || HashFile(SourceBackupPath) != StagedOriginalHash)
        {
            CleanupStaging();
            OutError = TEXT("The import source changed while releasing the prior World. No World was replaced.");
            return false;
        }
    }

    if (!ResolveInterruptedWorldImport(WorldDatabasePath, ProtectedArchiveDirectory, true, OutError))
    {
        if (OutCanonicalWorldSafeToOpen) *OutCanonicalWorldSafeToOpen = false;
        CleanupStaging();
        return false;
    }

    const bool bHadWorld = Files.FileExists(*WorldDatabasePath);
    for (const TCHAR* Suffix : ImportDatabaseSuffixes)
    {
        const FString Target = WorldDatabasePath + Suffix;
        if (Files.DirectoryExists(*Target) || (!bHadWorld && Files.FileExists(*Target)))
        {
            if (OutCanonicalWorldSafeToOpen) *OutCanonicalWorldSafeToOpen = false;
            CleanupStaging();
            OutError = FString::Printf(
                TEXT("A World database or sidecar artifact requires recovery before import: %s. No World was replaced."),
                *Target);
            return false;
        }
    }

    TArray<FString> ArchivedRawSuffixes;
    bool bPendingArmed = Files.FileExists(*ImportIntentPath(WorldDatabasePath));
    bool bImportCommitted = false;
    const auto ArmIntent = [&](const FString& Mode, const TArray<FString>& Suffixes)
    {
        if (!bPendingArmed)
        {
            bPendingArmed = WriteImportIntent(WorldDatabasePath, Mode, OutPreservedWorldPath, Suffixes, OutError);
        }
        // A failed move/readback can still leave a marker. Do not claim a
        // live World is reopenable while restart recovery evidence remains.
        if (OutCanonicalWorldSafeToOpen && (bPendingArmed || HasInterruptedWorldImport(WorldDatabasePath)))
            *OutCanonicalWorldSafeToOpen = false;
        return bPendingArmed;
    };
    ON_SCOPE_EXIT
    {
        if (!bPendingArmed || bImportCommitted) return;
        FString RollbackError;
        const bool bRolledBack = ResolveInterruptedWorldImport(
            WorldDatabasePath, ProtectedArchiveDirectory, false, RollbackError);
        if (OutCanonicalWorldSafeToOpen) *OutCanonicalWorldSafeToOpen = bRolledBack && bHadWorld && !bPreserveUnreadableWorld;
        if (!bRolledBack)
        {
            OutError += FString::Printf(TEXT(" World restart recovery remains pending: %s"), *RollbackError);
        }
    };

    if (bPreserveUnreadableWorld && Files.FileExists(*WorldDatabasePath))
    {
        OutPreservedWorldPath = FPaths::Combine(
            ProtectedArchiveDirectory, TEXT("pre_import_unreadable_") + ImportSessionId + TEXT(".db"));
        for (const TCHAR* Suffix : {TEXT(""), TEXT("-wal"), TEXT("-shm"), TEXT("-journal")})
        {
            const FString Original = WorldDatabasePath + Suffix;
            if (!Files.FileExists(*Original)) continue;
            const FString Archive = OutPreservedWorldPath + Suffix;
            const FString OriginalHash = HashFile(Original);
            if (OriginalHash.IsEmpty() || Files.Copy(*Archive, *Original, false, true) != COPY_OK ||
                HashFile(Archive) != OriginalHash)
            {
                CleanupStaging();
                OutError = TEXT("Could not preserve the unreadable World and its SQLite journal. No World files were replaced.");
                return false;
            }
            ArchivedRawSuffixes.Add(Suffix);
        }

        FOGBackupCatalogEntry PreservedEntry;
        PreservedEntry.BackupId = TEXT("pre_import_unreadable:") + ImportSessionId;
        PreservedEntry.BackupPathOrUri = OutPreservedWorldPath;
        PreservedEntry.SchemaVersion = 0;
        PreservedEntry.WorldIdentity = WorldIdentity;
        PreservedEntry.CreatedUtc = FDateTime::UtcNow().ToIso8601();
        PreservedEntry.ContentHash = HashFile(OutPreservedWorldPath);
        PreservedEntry.SourceBuildVersion = SourceBuildVersion;
        PreservedEntry.ValidationState = TEXT("preserved_unreadable");
        if (!AddOrUpdateEntry(CatalogPath, PreservedEntry, OutError))
        {
            CleanupStaging();
            return false;
        }

        // Incoming save is already validated. Archive every original file
        // before opening a replacement SQLite database at the canonical path.
        if (!ArmIntent(TEXT("raw"), ArchivedRawSuffixes))
        {
            CleanupStaging();
            return false;
        }
        for (const FString& Suffix : ArchivedRawSuffixes)
        {
            if (!Files.Delete(*(WorldDatabasePath + Suffix), true, true, true))
            {
                CleanupStaging();
                OutError = TEXT("Could not release the unreadable World. The archived original is preserved.");
                return false;
            }
        }
    }
    else if (Files.FileExists(*WorldDatabasePath))
    {
        const FString Timestamp =
            FDateTime::UtcNow().ToString(
                TEXT("%Y%m%dT%H%M%SZ"));
        OutPreservedWorldPath =
            FPaths::Combine(
                ProtectedArchiveDirectory,
                FString::Printf(
                    TEXT("pre_import_%s_%s.db"),
                    *Timestamp,
                    *ImportSessionId));

        FOGSQLiteWorldStore ExistingStore;
        if (!ExistingStore.OpenExisting(
                WorldDatabasePath,
                OutError))
        {
            CleanupStaging();
            return false;
        }

        FString ExistingSchemaError;
        const int32 ExistingSchemaVersion =
            ExistingStore.GetSchemaVersion(
                ExistingSchemaError);
        if (!ExistingSchemaError.IsEmpty() ||
            ExistingSchemaVersion <= 0 ||
            !ExistingStore.BackupTo(
                OutPreservedWorldPath,
                OutError))
        {
            ExistingStore.Close();
            CleanupStaging();
            if (OutError.IsEmpty())
            {
                OutError =
                    ExistingSchemaError.IsEmpty()
                        ? TEXT("Failed to preserve canonical world before import.")
                        : ExistingSchemaError;
            }
            return false;
        }
        ExistingStore.Close();

        // The rollback path already requires application-valid state. Verify
        // the exact copied image before promising it as a usable fallback or
        // arming any replacement; SQLite backup success alone is insufficient.
        int32 PreservedSchemaVersion = INDEX_NONE;
        if (!FOGSnapshotService::ValidateRecoveryImage(OutPreservedWorldPath, PreservedSchemaVersion, OutError) ||
            PreservedSchemaVersion != ExistingSchemaVersion)
        {
            CleanupStaging();
            OutError = FString::Printf(
                TEXT("The prior World recovery image was not validated; no replacement was attempted. %s"),
                *OutError);
            return false;
        }

        PreservedBackupId =
            FString::Printf(
                TEXT("pre_import:%s"),
                *ImportSessionId);

        FOGBackupCatalogEntry PreservedEntry;
        PreservedEntry.BackupId =
            PreservedBackupId;
        PreservedEntry.BackupPathOrUri =
            OutPreservedWorldPath;
        PreservedEntry.SchemaVersion =
            PreservedSchemaVersion;
        PreservedEntry.WorldIdentity =
            WorldIdentity;
        PreservedEntry.CreatedUtc =
            FDateTime::UtcNow().ToIso8601();
        PreservedEntry.ContentHash =
            HashFile(
                OutPreservedWorldPath);
        PreservedEntry.SourceBuildVersion =
            SourceBuildVersion;
        PreservedEntry.ValidationState =
            FName(TEXT("validated"));

        if (PreservedEntry.ContentHash.IsEmpty() ||
            !AddOrUpdateEntry(
                CatalogPath,
                PreservedEntry,
                OutError))
        {
            CleanupStaging();
            return false;
        }
    }

    if (!bPendingArmed &&
        !ArmIntent(bHadWorld ? TEXT("sqlite") : TEXT("empty"), bHadWorld ? TArray<FString>{TEXT("")} : TArray<FString>{}))
    {
        CleanupStaging();
        return false;
    }

    FOGSQLiteWorldStore TargetStore;
    if (!TargetStore.Open(
            WorldDatabasePath,
            OutError))
    {
        CleanupStaging();
        return false;
    }

    if (!TargetStore.RestoreFrom(
            StagingDatabasePath,
            OutError))
    {
        TargetStore.Close();
        CleanupStaging();
        return false;
    }

    // Before the pending intent can be retired, qualify the actual
    // canonical destination through the same full application validator.
    // The target must already match the staged schema; do not migrate it
    // again to conceal a mismatched or incomplete replacement.
    FString FinalApplicationReport;
    if (!TargetStore.RunApplicationValidation(FinalApplicationReport, OutError) ||
        TargetStore.GetSchemaVersion(OutError) != ImportedSchemaVersion)
    {
        TargetStore.Close();
        CleanupStaging();
        OutError = FString::Printf(
            TEXT("The restored canonical World failed validation or does not match the imported schema: %s"),
            *OutError);
        return false;
    }

    FString CheckpointError;
    if (!TargetStore.Checkpoint(
            CheckpointError))
    {
        TargetStore.Close();
        CleanupStaging();
        OutError =
            FString::Printf(
                TEXT("Imported world restored but checkpoint failed: %s"),
                *CheckpointError);
        return false;
    }
    TargetStore.Close();

    FOGBackupCatalogEntry ImportedEntry;
    ImportedEntry.BackupId =
        FString::Printf(
            TEXT("import_source:%s"),
            *ImportSessionId);
    ImportedEntry.BackupPathOrUri =
        SourceBackupPath;
    // Path and digest identify the original image, not its migrated copy.
    ImportedEntry.SchemaVersion =
        ImportBootstrap.SourceSchemaVersion;
    ImportedEntry.WorldIdentity =
        WorldIdentity;
    ImportedEntry.CreatedUtc =
        FDateTime::UtcNow().ToIso8601();
    ImportedEntry.ContentHash = StagedOriginalHash;
    ImportedEntry.SourceBuildVersion =
        SourceBuildVersion;
    ImportedEntry.ValidationState =
        FName(TEXT("validated"));

    if (!HasStandaloneImportSource() || !Files.FileExists(*SourceBackupPath) ||
        HashFile(SourceBackupPath) != StagedOriginalHash)
    {
        CleanupStaging();
        OutError = TEXT("The verified import source changed before publication; World recovery is required.");
        return false;
    }
    if (!AddOrUpdateEntry(
            CatalogPath,
            ImportedEntry,
            OutError))
    {
        CleanupStaging();
        return false;
    }

    if (!Files.Delete(*ImportIntentPath(WorldDatabasePath), true, true, true))
    {
        CleanupStaging();
        OutError = TEXT("Could not retire the pending World import record; the import did not commit.");
        return false;
    }
    bImportCommitted = true;
    if (OutCanonicalWorldSafeToOpen)
    {
        *OutCanonicalWorldSafeToOpen = true;
    }
    CleanupStaging();
    return true;
}

bool FOGRecoveryCatalogService::ClearWorld(
    const FString& WorldDatabasePath,
    const FString& CatalogPath,
    const FString& BackupDirectory,
    bool bDeleteBackups,
    FString& OutError,
    bool* OutPriorWorldRetired)
{
    OutError.Reset();
    if (OutPriorWorldRetired) *OutPriorWorldRetired = false;

    if (WorldDatabasePath.IsEmpty())
    {
        OutError =
            TEXT("World database path is empty.");
        return false;
    }

    IFileManager& Files =
        IFileManager::Get();

    if (HasInterruptedWorldImport(WorldDatabasePath))
    {
        OutError = TEXT("Resolve the interrupted World import before clearing the canonical World.");
        return false;
    }

    for (const TCHAR* Suffix : ImportDatabaseSuffixes)
    {
        const FString Path = WorldDatabasePath + Suffix;
        if (Files.DirectoryExists(*Path))
        {
            OutError = FString::Printf(TEXT("An unexpected directory occupies the World clear path: %s"), *Path);
            return false;
        }
    }

    // If the original database could not be retired, its SQLite sidecars may
    // still carry committed history. Never remove them or the recovery backups.
    const bool bHadWorld = Files.FileExists(*WorldDatabasePath);
    if (bHadWorld && !Files.Delete(*WorldDatabasePath, true, true, true))
    {
        OutError = TEXT("The prior World database could not be cleared; its sidecars and backups were preserved.");
        return false;
    }

    if (OutPriorWorldRetired) *OutPriorWorldRetired = bHadWorld;

    for (int32 Index = 1; Index < UE_ARRAY_COUNT(ImportDatabaseSuffixes); ++Index)
    {
        const FString Path = WorldDatabasePath + ImportDatabaseSuffixes[Index];
        if (Files.FileExists(*Path) &&
            !Files.Delete(*Path, true, true, true))
        {
            OutError = FString::Printf(TEXT("The prior World sidecar could not be cleared: %s"), *Path);
            return false;
        }
    }

    bool bOk = true;
    if (bDeleteBackups)
    {
        if (!BackupDirectory.IsEmpty() &&
            Files.DirectoryExists(
                *BackupDirectory))
        {
            bOk &=
                Files.DeleteDirectory(
                    *BackupDirectory,
                    false,
                    true);
        }

        if (!CatalogPath.IsEmpty())
        {
            FScopeLock Lock(&RecoveryCatalogPublicationLock);
            const FString Rollback=RecoveryCatalogRollbackPath(CatalogPath);
            const bool bRollbackRetired=!Files.DirectoryExists(*Rollback) &&
                (!Files.FileExists(*Rollback) || Files.Delete(*Rollback,true,true,true));
            bOk&=bRollbackRetired;
            // Do not remove the primary while a backup the reader can
            // resurrect still remains after an explicit catalog deletion.
            if (bRollbackRetired && Files.FileExists(*CatalogPath))
                bOk&=Files.Delete(*CatalogPath,true,true,true);
        }
    }

    if (!bOk)
    {
        OutError =
            TEXT("One or more requested world-clear file operations failed.");
    }

    return bOk;
}
