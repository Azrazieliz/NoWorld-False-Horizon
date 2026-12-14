#include "Persistence/OGRecoveryCatalogService.h"
#include "Persistence/OGRecoveryImageCustody.h"
#include "Content/OGDefinitionLibrary.h"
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
    return !Object.HasField(Field) || (Object.HasTypedField<EJson::String>(Field) &&
        Object.TryGetStringField(Field,Out) && Out.Len()==FCString::Strlen(*Out));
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

bool ReadExactCatalogBytes(const FString& Path,TArray<uint8>& Bytes,int64 MaxBytes=MAX_int32)
{
    Bytes.Reset();
    if (!OGRecoveryImageCustody::PlainPath(Path)) return false;
    TUniquePtr<IFileHandle> File(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*Path,false));
    if (!File) return false;
    const int64 Size=File->Size();
    // FString's existing catalog parser consumes an int32 byte count.
    // Read exactly the handle's bytes, without file-reader sentinel padding.
    if (Size<=0 || Size>MAX_int32 || Size>MaxBytes) return false;
    Bytes.SetNumUninitialized(static_cast<int32>(Size));
    if (!File->Read(Bytes.GetData(),Size) || File->Tell()!=Size || File->Size()!=Size)
    { Bytes.Reset(); return false; }
    return true;
}

bool ReadMatchingCatalogBytes(const FString& Path,const TArray<uint8>& Expected)
{
    TArray<uint8> Observed;
    return ReadExactCatalogBytes(Path,Observed,Expected.Num()) && Observed==Expected;
}

bool StoreFlushedCatalogImage(const FString& Path,const TArray<uint8>& Bytes,FString& Error)
{
    if (!OGRecoveryImageCustody::PlainPath(Path) || IFileManager::Get().FileExists(*Path))
    { Error=TEXT("The staged catalog path is not a new local file."); return false; }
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
    if (!OGRecoveryImageCustody::PlainPath(CatalogPath) ||
        !OGRecoveryImageCustody::PlainPath(RecoveryCatalogRollbackPath(CatalogPath)))
    { OutError=TEXT("The recovery catalog path changed. Prior records were retained."); return false; }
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
    if (!PreviousBytes.IsEmpty() && ReadMatchingCatalogBytes(Rollback,PreviousBytes))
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
    if (!OGRecoveryImageCustody::PlainPath(CatalogPath) || !OGRecoveryImageCustody::PlainPath(Rollback) ||
        Files.DirectoryExists(*CatalogPath) || Files.DirectoryExists(*Rollback))
    { OutError=TEXT("Recovery catalog or rollback is not a plain file location."); return false; }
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
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Json,OutError) ||
        !FJsonSerializer::Deserialize(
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
        if (!ReadOptionalCatalogText(**Object,TEXT("backup_id"),Entry.BackupId) || Entry.BackupId.IsEmpty() ||
            !ReadOptionalCatalogText(**Object,TEXT("path_or_uri"),Entry.BackupPathOrUri) || Entry.BackupPathOrUri.IsEmpty())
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
    if (!OGRecoveryImageCustody::PlainDatabasePaths(WorldDatabasePath) ||
        !OGRecoveryImageCustody::PlainDatabasePaths(DestinationBackupPath) ||
        !Files.FileExists(*WorldDatabasePath))
    {
        OutError =
            TEXT("The World or destination is missing or its file locations are ambiguous.");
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

    OGRecoveryImageCustody::FStandaloneImage ExportedImage;
    if (!ExportedImage.Capture(DestinationBackupPath, OutError)) return false;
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

    if (!ExportedImage.Matches(DestinationBackupPath, OutError) ||
        !AddOrUpdateEntry(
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

bool GeneratedArchiveName(const FString& Archive, bool bSqlite)
{
    const FString Prefix = bSqlite ? TEXT("pre_import_") : TEXT("pre_import_unreadable_");
    if (Archive.Len() != FCString::Strlen(*Archive) || !Archive.StartsWith(Prefix, ESearchCase::CaseSensitive) ||
        !Archive.EndsWith(TEXT(".db"), ESearchCase::CaseSensitive)) return false;
    FString Session = Archive.Mid(Prefix.Len()).LeftChop(3);
    if (bSqlite)
    {
        if (Session.Len() < 17 || Session[8] != 'T' || Session[15] != 'Z' || Session[16] != '_') return false;
        for (int32 Index = 0; Index < 15; ++Index)
            if (Index != 8 && (Session[Index] < '0' || Session[Index] > '9')) return false;
        Session = Session.Mid(17);
        // Historical intents before the full-session filename change used
        // the first eight hex digits. Never use a prefix to look up a file.
        if (Session.Len() == 8)
        {
            for (const TCHAR Digit : Session) if (!FChar::IsHexDigit(Digit)) return false;
            return true;
        }
    }
    FGuid Id;
    return FGuid::ParseExact(Session, EGuidFormats::DigitsWithHyphensLower, Id) && Id.IsValid() &&
        Session.Equals(Id.ToString(EGuidFormats::DigitsWithHyphensLower), ESearchCase::CaseSensitive);
}

bool ReadImportIntent(const FString& Path, TArray<uint8>& Image, FString& Mode,
    FString& Archive, TSharedPtr<FJsonObject>& Hashes)
{
    if (!ReadExactCatalogBytes(Path, Image, MaxImportIntentBytes)) return false;
    // All historical writers serialize ASCII keys, generated names and hashes
    // without a BOM. Never let a malformed byte or NUL truncate a path.
    for (const uint8 Byte : Image) if (!Byte || Byte > 127) return false;
    const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Image.GetData()), Image.Num());
    const FString Json(Converted.Length(), Converted.Get());
    FString Error;
    TSharedPtr<FJsonObject> Intent;
    const TSharedPtr<FJsonObject>* Digests = nullptr;
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Json, Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Intent) || !Intent.IsValid() ||
        Intent->Values.Num() != 3 || !Intent->HasTypedField<EJson::String>(TEXT("mode")) ||
        !Intent->HasTypedField<EJson::String>(TEXT("archive")) ||
        !ReadOptionalCatalogText(*Intent, TEXT("mode"), Mode) ||
        !ReadOptionalCatalogText(*Intent, TEXT("archive"), Archive) ||
        !Intent->TryGetObjectField(TEXT("hashes"), Digests) || !Digests || !Digests->IsValid()) return false;
    for (const auto& Pair : Intent->Values)
        if (!Pair.Key.Equals(TEXT("mode"), ESearchCase::CaseSensitive) &&
            !Pair.Key.Equals(TEXT("archive"), ESearchCase::CaseSensitive) &&
            !Pair.Key.Equals(TEXT("hashes"), ESearchCase::CaseSensitive)) return false;
    Hashes = *Digests;
    if (Mode.Equals(TEXT("empty"), ESearchCase::CaseSensitive)) return Archive.IsEmpty() && Hashes->Values.IsEmpty();
    const bool bSqlite = Mode.Equals(TEXT("sqlite"), ESearchCase::CaseSensitive);
    return (bSqlite || Mode.Equals(TEXT("raw"), ESearchCase::CaseSensitive)) &&
        GeneratedArchiveName(Archive, bSqlite) && Hashes->HasTypedField<EJson::String>(TEXT("")) &&
        (!bSqlite || Hashes->Values.Num() == 1);
}

bool FlushPlainImportCopy(const FString& Path)
{
    if (!OGRecoveryImageCustody::PlainPath(Path) || !IFileManager::Get().FileExists(*Path)) return false;
    TUniquePtr<IFileHandle> File(FPlatformFileManager::Get().GetPlatformFile().OpenWrite(*Path, true));
    return File && File->Flush(true);
}

// A failure may leave the player's previous World, a partial replacement, or
// orphaned journals at the destination. Preserve its exact bytes first. Never
// catalog that unproven image as a valid save. Retries reuse identical files.
bool PreserveInterruptedDestination(const FString& World, const FString& Directory, FString& Error)
{
    IFileManager& Files = IFileManager::Get();
    bool bOccupied = false;
    for (const TCHAR* Suffix : ImportDatabaseSuffixes) bOccupied |= Files.FileExists(*(World + Suffix));
    if (!bOccupied) return true;
    OGRecoveryImageCustody::FFileFamily Displaced;
    if (!Displaced.Capture(World, true, Error, true)) return false;
    const FString Folder = FPaths::Combine(Directory, TEXT("Interrupted"));
    const FString Copy = FPaths::Combine(Folder, TEXT("pending_") + Displaced.StorageKey() + TEXT("world.db"));
    if (!OGRecoveryImageCustody::PlainDatabasePaths(Copy) ||
        (!Files.MakeDirectory(*Folder, true) && !Files.DirectoryExists(*Folder)))
    { Error = TEXT("Could not reserve protected space for the interrupted World. Recovery remains pending."); return false; }
    for (const TCHAR* Suffix : ImportDatabaseSuffixes)
    {
        if (!Displaced.Contains(Suffix)) continue;
        const FString Target = Copy + Suffix;
        if (!Files.FileExists(*Target))
        {
            const FString TemporaryBase = Copy + TEXT(".tmp_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
            const FString Temporary = TemporaryBase + Suffix;
            ON_SCOPE_EXIT { if (OGRecoveryImageCustody::PlainPath(Temporary)) Files.Delete(*Temporary, false, true, true); };
            if (!OGRecoveryImageCustody::PlainPath(Temporary) ||
                Files.Copy(*Temporary, *(World + Suffix), false, true) != COPY_OK)
            { Error = TEXT("Could not retain the interrupted World. Free storage and retry recovery."); return false; }
            if (!FlushPlainImportCopy(Temporary))
            { Error = TEXT("Could not flush a retained recovery image. No recovery replacement was authorized."); return false; }
            if (!Displaced.MatchesFile(TemporaryBase, Suffix) ||
                !Files.Move(*Target, *Temporary, false, false, false, true))
            { Error = TEXT("Could not publish the retained interrupted image. Recovery remains pending."); return false; }
        }
        if (!Displaced.MatchesFile(Copy, Suffix))
        { Error = TEXT("The retained interrupted image could not be verified. No World was replaced."); return false; }
    }
    return Displaced.Matches(Copy, Error) && Displaced.Matches(World, Error);
}

bool WriteImportIntent(const FString& WorldPath, const FString& Mode, const FString& ArchivePath,
    const TArray<FString>& Suffixes, TArray<uint8>& Published, FString& OutError)
{
    Published.Reset();
    IFileManager& Files = IFileManager::Get();
    const FString Path = ImportIntentPath(WorldPath);
    if (!OGRecoveryImageCustody::PlainPath(Path) || Files.FileExists(*Path) || Files.DirectoryExists(*Path))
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
            ReadExactCatalogBytes(Candidate, Bytes, MaxImportIntentBytes) && Bytes.Num() == Utf8.Length() &&
            FMemory::Memcmp(Bytes.GetData(), Utf8.Get(), Utf8.Length()) == 0;
    };

    const FString Temporary = Path + TEXT(".tmp_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    if (!OGRecoveryImageCustody::PlainPath(Temporary) || Files.FileExists(*Temporary))
    { OutError = TEXT("Could not reserve a World import marker."); return false; }
    ON_SCOPE_EXIT { Files.Delete(*Temporary, false, true, true); };
    {
        TUniquePtr<IFileHandle> File(FPlatformFileManager::Get().GetPlatformFile().OpenWrite(*Temporary));
        if (!File || !File->Write(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length()) || !File->Flush(true))
        {
            OutError = TEXT("Could not flush the World import recovery intent; no World was replaced.");
            return false;
        }
    }

    TArray<uint8> CheckImage;
    FString CheckMode, CheckArchive;
    TSharedPtr<FJsonObject> CheckHashes;
    if (!MatchesIntent(Temporary) ||
        !ReadImportIntent(Temporary, CheckImage, CheckMode, CheckArchive, CheckHashes) ||
        !CheckMode.Equals(Mode, ESearchCase::CaseSensitive) ||
        !CheckArchive.Equals(FPaths::GetCleanFilename(ArchivePath), ESearchCase::CaseSensitive) ||
        CheckHashes->Values.Num() != Suffixes.Num() ||
        !Files.Move(*Path, *Temporary, false, false, false, true) ||
        !MatchesIntent(Path))
    {
        OutError = TEXT("Could not publish the World import recovery intent; no World was replaced.");
        return false;
    }
    Published.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
    return true;
}
}

bool FOGRecoveryCatalogService::HasInterruptedWorldImport(const FString& WorldPath)
{
    const FString Path = ImportIntentPath(WorldPath);
    IFileManager& Files = IFileManager::Get();
    return !OGRecoveryImageCustody::PlainPath(Path) || Files.FileExists(*Path) || Files.DirectoryExists(*Path);
}

bool FOGRecoveryCatalogService::ResolveInterruptedWorldImport(
    const FString& WorldPath, const FString& ArchiveDirectory, bool bExplicitImportRetry, FString& OutError)
{
    OutError.Reset();
    IFileManager& Files = IFileManager::Get();
    const FString Path = ImportIntentPath(WorldPath);
    if (!HasInterruptedWorldImport(WorldPath)) return true;

    FString Mode, Archive;
    TArray<uint8> IntentImage;
    TSharedPtr<FJsonObject> Hashes;
    if (!ReadImportIntent(Path, IntentImage, Mode, Archive, Hashes) ||
        !OGRecoveryImageCustody::PlainPath(ArchiveDirectory) ||
        !OGRecoveryImageCustody::PlainDatabasePaths(WorldPath))
    {
        OutError = TEXT("The pending World import record is invalid. No World was opened or replaced.");
        return false;
    }

    const auto& HashObject = *Hashes;
    const bool bEmpty = Mode.Equals(TEXT("empty"), ESearchCase::CaseSensitive);
    const bool bSqlite = Mode.Equals(TEXT("sqlite"), ESearchCase::CaseSensitive);
    const FString ArchivePath = FPaths::Combine(ArchiveDirectory, Archive);
    OGRecoveryImageCustody::FFileFamily Preserved;
    if (!bEmpty && (FPaths::IsSamePath(ArchivePath, WorldPath) ||
        (bSqlite && !OGRecoveryImageCustody::Standalone(ArchivePath)) ||
        !Preserved.Capture(ArchivePath, !bSqlite, OutError)))
    { OutError = TEXT("The pending World archive is absent, live or ambiguous. Recovery remains pending."); return false; }
    for (const auto& Pair : HashObject.Values)
    {
        const bool bKnownSuffix = Pair.Key.IsEmpty() || Pair.Key.Equals(TEXT("-wal"), ESearchCase::CaseSensitive) ||
            Pair.Key.Equals(TEXT("-shm"), ESearchCase::CaseSensitive) || Pair.Key.Equals(TEXT("-journal"), ESearchCase::CaseSensitive);
        FString Expected;
        const FString File = ArchivePath + Pair.Key;
        if (!bKnownSuffix || Pair.Key.Len() != FCString::Strlen(*Pair.Key) ||
            !ReadOptionalCatalogText(HashObject, *Pair.Key, Expected) || Expected.Len() != 32 ||
            !Files.FileExists(*File) || HashFile(File) != Expected)
        {
            OutError = TEXT("The protected World import archive is unavailable or changed. The import remains pending.");
            return false;
        }
    }

    for (const TCHAR* Suffix : ImportDatabaseSuffixes)
    {
        if (!bEmpty && !bSqlite && Preserved.Contains(Suffix) != HashObject.HasField(Suffix))
        { OutError = TEXT("The pending raw World journal set changed. Recovery remains pending."); return false; }
        const FString Target = WorldPath + Suffix;
        if (Files.DirectoryExists(*Target))
        {
            OutError = FString::Printf(TEXT("An unexpected directory occupies a World recovery path: %s. The import remains pending."), *Target);
            return false;
        }
    }

    const auto RetainedAuthority = [&]()
    {
        if (ReadMatchingCatalogBytes(Path, IntentImage) && OGRecoveryImageCustody::PlainDatabasePaths(WorldPath) &&
            (bEmpty || ((!bSqlite || OGRecoveryImageCustody::Standalone(ArchivePath)) &&
                Preserved.Matches(ArchivePath, OutError)))) return true;
        OutError = TEXT("The World import intent, rollback files or destination changed. Recovery remains pending.");
        return false;
    };
    if (!RetainedAuthority() || !PreserveInterruptedDestination(WorldPath, ArchiveDirectory, OutError) ||
        !RetainedAuthority()) return false;

    if (bSqlite)
    {
        // The SQLite destination transaction can be attempted again after an
        // interruption: the protected source is not itself modified.
        FOGSQLiteWorldStore RestoreStore;
        FString Report;
        if (!RestoreStore.Open(WorldPath, OutError) || !RetainedAuthority() ||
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
            if (!ReadMatchingCatalogBytes(Path, IntentImage) || !OGRecoveryImageCustody::PlainDatabasePaths(WorldPath))
            { OutError = TEXT("The World recovery intent changed during restoration."); return false; }
            const FString Target = WorldPath + Suffix;
            FString Expected;
            if (HashObject.TryGetStringField(Suffix, Expected))
            {
                if (!Preserved.MatchesFile(ArchivePath, Suffix) ||
                    Files.Copy(*Target, *(ArchivePath + Suffix), true, true) != COPY_OK || !FlushPlainImportCopy(Target) ||
                    HashFile(Target) != Expected || !Preserved.MatchesFile(WorldPath, Suffix))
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
        if (!RetainedAuthority() || (!bEmpty && !Preserved.Matches(WorldPath, OutError))) return false;
        if (bEmpty)
        {
            // Keep the empty-origin intent until an explicitly selected new
            // import commits. A normal restart must not silently create a save.
            if (bExplicitImportRetry) return true;
            OutError = TEXT("The first World import was interrupted. Choose Import Backup again.");
            return false;
        }
    }

    if (!RetainedAuthority() || !ReadMatchingCatalogBytes(Path, IntentImage) ||
        !Files.Delete(*Path, true, true, true))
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
    if (!OGRecoveryImageCustody::PlainDatabasePaths(SourceBackupPath) ||
        !OGRecoveryImageCustody::PlainDatabasePaths(WorldDatabasePath) ||
        !OGRecoveryImageCustody::PlainPath(ProtectedArchiveDirectory) ||
        !OGRecoveryImageCustody::PlainPath(CatalogPath))
    {
        if (OutCanonicalWorldSafeToOpen && !OGRecoveryImageCustody::PlainDatabasePaths(WorldDatabasePath))
            *OutCanonicalWorldSafeToOpen = false;
        OutError = TEXT("The import source or a recovery location is not a plain file path.");
        return false;
    }
    if (SourceFull.Equals(
            TargetFull,
            ESearchCase::IgnoreCase))
    {
        OutError =
            TEXT("Import source must not be the canonical world database itself.");
        return false;
    }
    for (const TCHAR* Suffix : ImportDatabaseSuffixes)
    {
        if (FPaths::IsSamePath(SourceFull, TargetFull + Suffix) ||
            FPaths::IsSamePath(SourceFull + Suffix, TargetFull) ||
            FPaths::IsSamePath(SourceFull, ImportIntentPath(TargetFull)) ||
            FPaths::IsSamePath(SourceFull, CatalogPath) ||
            FPaths::IsSamePath(SourceFull, RecoveryCatalogRollbackPath(CatalogPath)))
        { OutError = TEXT("The selected source overlaps a live World or a recovery control file."); return false; }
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
    if (!OGRecoveryImageCustody::PlainPath(StagingDirectory) ||
        Files.DirectoryExists(*StagingDirectory) || Files.FileExists(*StagingDirectory) ||
        !Files.MakeDirectory(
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

    FOGWorldBootstrapResult ImportBootstrap;
    OGRecoveryImageCustody::FStandaloneImage SelectedSource, ValidatedStage, IsolatedFallback;
    FString IsolatedReportDigest;
    auto CleanupStaging = [&]()
    {
        // Never recursively delete an import directory. Only retire the
        // exact scratch images created in this request, not changed files,
        // a live journal, or a separately retained original.
        if (!OGRecoveryImageCustody::PlainPath(StagingDirectory)) return;
        FString Ignored;
        const auto Retire = [&](const FString& Image)
        {
            for (const TCHAR* Suffix : {TEXT("-wal"), TEXT("-shm"), TEXT("-journal"), TEXT("")})
                Files.Delete(*(Image + Suffix), false, true, true);
        };
        if (ValidatedStage.Matches(StagingDatabasePath, Ignored) ||
            SelectedSource.Matches(StagingDatabasePath, Ignored)) Retire(StagingDatabasePath);
        const FString RecoveryDirectory = FPaths::Combine(StagingDirectory, TEXT("MigrationRecovery"));
        if (OGRecoveryImageCustody::PlainPath(RecoveryDirectory))
        {
            if (!ImportBootstrap.RecoveryDatabasePath.IsEmpty() &&
                FPaths::IsUnderDirectory(ImportBootstrap.RecoveryDatabasePath, RecoveryDirectory) &&
                IsolatedFallback.Matches(ImportBootstrap.RecoveryDatabasePath, Ignored))
                Retire(ImportBootstrap.RecoveryDatabasePath);
            FString ReportDigest;
            if (!IsolatedReportDigest.IsEmpty() &&
                FPaths::IsUnderDirectory(ImportBootstrap.MigrationReportPath, RecoveryDirectory) &&
                OGRecoveryImageCustody::Measure(ImportBootstrap.MigrationReportPath, ReportDigest) &&
                ReportDigest.Equals(IsolatedReportDigest, ESearchCase::CaseSensitive))
                Files.Delete(*ImportBootstrap.MigrationReportPath, false, true, true);
            Files.DeleteDirectory(*RecoveryDirectory, false, false);
        }
        Files.DeleteDirectory(*StagingDirectory, false, false);
    };

    // Import accepts a standalone backup image, not a live SQLite database.
    // Copying only the main file can silently omit committed WAL pages (or
    // bypass a rollback journal) while the copied image still passes integrity.
    const auto HasStandaloneImportSource = [&]()
    {
        if (!OGRecoveryImageCustody::PlainDatabasePaths(SourceBackupPath)) return false;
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
    if (!SelectedSource.Capture(SourceBackupPath, OutError))
    { CleanupStaging(); return false; }
    const FString RequestedSourceHash = HashFile(SourceBackupPath);
    if (!ExpectedSourceHash.IsEmpty() && RequestedSourceHash != ExpectedSourceHash)
    {
        CleanupStaging();
        OutError = TEXT("The backup bytes no longer match the confirmed catalog entry. No World was replaced.");
        return false;
    }
    if (RequestedSourceHash.IsEmpty() || !OGRecoveryImageCustody::PlainDatabasePaths(StagingDatabasePath) ||
        Files.Copy(
            *StagingDatabasePath,
            *SourceBackupPath,
            false,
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
        !HasStandaloneImportSource() || !SelectedSource.Matches(StagingDatabasePath, OutError))
    {
        CleanupStaging();
        OutError = TEXT("The import source changed while it was being copied. No World was replaced.");
        return false;
    }

    if (!FOGWorldBootstrap::PrepareWorld(
            StagingDatabasePath,
            ImportBootstrap,
            OutError))
    {
        CleanupStaging();
        return false;
    }
    if (ImportBootstrap.bMigrationPerformed)
    {
        if (!IsolatedFallback.Capture(ImportBootstrap.RecoveryDatabasePath, OutError))
        { CleanupStaging(); return false; }
        OGRecoveryImageCustody::Measure(ImportBootstrap.MigrationReportPath, IsolatedReportDigest);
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
    if (!StagedStore.Checkpoint(OutError))
    {
        StagedStore.Close();
        CleanupStaging();
        return false;
    }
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

    if (!ValidatedStage.Capture(StagingDatabasePath, OutError))
    { CleanupStaging(); return false; }
    if (!HasStandaloneImportSource() || HashFile(SourceBackupPath) != StagedOriginalHash ||
        !SelectedSource.Matches(SourceBackupPath, OutError))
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
        if (!HasStandaloneImportSource() || HashFile(SourceBackupPath) != StagedOriginalHash ||
            !SelectedSource.Matches(SourceBackupPath, OutError) ||
            !ValidatedStage.Matches(StagingDatabasePath, OutError))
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

    if (!OGRecoveryImageCustody::PlainDatabasePaths(WorldDatabasePath) ||
        !ValidatedStage.Matches(StagingDatabasePath, OutError))
    {
        if (OutCanonicalWorldSafeToOpen) *OutCanonicalWorldSafeToOpen = false;
        if (OutError.IsEmpty()) OutError = TEXT("The import destination changed during recovery.");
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
    const FString ArmedPath = ImportIntentPath(WorldDatabasePath);
    TArray<uint8> ArmedImage;
    OGRecoveryImageCustody::FFileFamily PriorBytes;
    OGRecoveryImageCustody::FStandaloneImage PriorBackup;
    const bool bEarlierIntent = HasInterruptedWorldImport(WorldDatabasePath);
    if (bEarlierIntent)
    {
        FString PriorMode, PriorArchive;
        TSharedPtr<FJsonObject> PriorHashes;
        if (OutCanonicalWorldSafeToOpen) *OutCanonicalWorldSafeToOpen = false;
        if (bHadWorld || !ReadImportIntent(ArmedPath, ArmedImage, PriorMode, PriorArchive, PriorHashes) ||
            !PriorMode.Equals(TEXT("empty"), ESearchCase::CaseSensitive))
        {
            CleanupStaging();
            OutError = TEXT("Another import still owns recovery. The selected World was not installed.");
            return false;
        }
    }
    bool bPendingArmed = bEarlierIntent;
    bool bImportCommitted = false;
    bool bReplacementStarted = false;
    const auto ExactRollback = [&](FString& Error)
    {
        if (!bHadWorld) return true;
        return bPreserveUnreadableWorld ? PriorBytes.Matches(OutPreservedWorldPath, Error) :
            PriorBackup.Matches(OutPreservedWorldPath, Error);
    };
    const auto BoundIntent = [&](FString& Error)
    {
        if (bPendingArmed && ExactRollback(Error) && OGRecoveryImageCustody::PlainDatabasePaths(WorldDatabasePath) &&
            ReadMatchingCatalogBytes(ArmedPath, ArmedImage)) return true;
        Error = TEXT("The exact World recovery marker, destination or protected files changed. Recovery remains pending.");
        return false;
    };
    const auto ArmIntent = [&](const FString& Mode, const TArray<FString>& Suffixes)
    {
        if (!bPendingArmed)
        {
            bPendingArmed = ValidatedStage.Matches(StagingDatabasePath, OutError) && ExactRollback(OutError) &&
                (!bHadWorld || PriorBytes.Matches(WorldDatabasePath, OutError)) &&
                WriteImportIntent(WorldDatabasePath, Mode, OutPreservedWorldPath, Suffixes, ArmedImage, OutError);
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
        // A changed marker cannot supply new rollback authority to this
        // operation. A new marker can be retired without rollback only when
        // this invocation never started displacing the prior World.
        const bool bRolledBack = BoundIntent(RollbackError) && (bReplacementStarted ?
            ResolveInterruptedWorldImport(WorldDatabasePath, ProtectedArchiveDirectory, false, RollbackError) :
            (!bEarlierIntent && Files.Delete(*ArmedPath, true, true, true)));
        if (OutCanonicalWorldSafeToOpen) *OutCanonicalWorldSafeToOpen = bRolledBack && bHadWorld && !bPreserveUnreadableWorld;
        if (!bRolledBack)
        {
            if (RollbackError.IsEmpty()) RollbackError = TEXT("The existing recovery marker could not be retired.");
            OutError += FString::Printf(TEXT(" World restart recovery remains pending: %s"), *RollbackError);
        }
    };

    if (bPreserveUnreadableWorld && Files.FileExists(*WorldDatabasePath))
    {
        OutPreservedWorldPath = FPaths::Combine(
            ProtectedArchiveDirectory, TEXT("pre_import_unreadable_") + ImportSessionId + TEXT(".db"));
        if (!OGRecoveryImageCustody::PlainDatabasePaths(OutPreservedWorldPath) ||
            !PriorBytes.Capture(WorldDatabasePath, true, OutError))
        {
            CleanupStaging();
            if (OutError.IsEmpty()) OutError = TEXT("The unreadable World archive path is not a plain file location.");
            return false;
        }
        for (const TCHAR* Suffix : {TEXT(""), TEXT("-wal"), TEXT("-shm"), TEXT("-journal")})
        {
            const FString Original = WorldDatabasePath + Suffix;
            if (!Files.FileExists(*Original)) continue;
            const FString Archive = OutPreservedWorldPath + Suffix;
            const FString OriginalHash = HashFile(Original);
            if (OriginalHash.IsEmpty() || !PriorBytes.MatchesFile(WorldDatabasePath, Suffix) ||
                Files.Copy(*Archive, *Original, false, true) != COPY_OK || !FlushPlainImportCopy(Archive) ||
                HashFile(Archive) != OriginalHash || !PriorBytes.MatchesFile(OutPreservedWorldPath, Suffix))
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
        if (!ExactRollback(OutError) || !PriorBytes.Matches(WorldDatabasePath, OutError) ||
            !AddOrUpdateEntry(CatalogPath, PreservedEntry, OutError))
        {
            CleanupStaging();
            return false;
        }

        // Incoming save is already validated. Archive every original file
        // before opening a replacement SQLite database at the canonical path.
        if (!ArmIntent(TEXT("raw"), ArchivedRawSuffixes) || !BoundIntent(OutError) ||
            !PriorBytes.Matches(WorldDatabasePath, OutError))
        {
            CleanupStaging();
            return false;
        }
        for (const FString& Suffix : ArchivedRawSuffixes)
        {
            if (!PriorBytes.MatchesFile(OutPreservedWorldPath, Suffix) ||
                !PriorBytes.MatchesFile(WorldDatabasePath, Suffix) || !ReadMatchingCatalogBytes(ArmedPath, ArmedImage))
            {
                CleanupStaging();
                OutError = TEXT("The original World, journal or import record changed during protected replacement.");
                return false;
            }
            bReplacementStarted = true;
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
        // Import is not permission to migrate the prior World in place.
        // The normal bootstrap owns that protected migration.
        if (!OGRecoveryImageCustody::PlainDatabasePaths(OutPreservedWorldPath) ||
            !ExistingStore.OpenReadOnlyExisting(WorldDatabasePath, OutError))
        {
            CleanupStaging();
            if (OutError.IsEmpty()) OutError = TEXT("The prior World requires separate recovery before replacement.");
            return false;
        }
        ExistingStore.Close();
        for (const TCHAR* Suffix : ImportDatabaseSuffixes)
        {
            if (Files.FileExists(*(OutPreservedWorldPath + Suffix)))
            {
                CleanupStaging();
                OutError = TEXT("A retained World already owns the proposed backup location.");
                return false;
            }
        }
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
        FOGCanonicalReadStamp BeforeCopy, AfterCopy;
        if (!ExistingSchemaError.IsEmpty() ||
            ExistingSchemaVersion <= 0 ||
            !ExistingStore.TryGetCanonicalReadStamp(BeforeCopy) ||
            !ExistingStore.BackupTo(
                OutPreservedWorldPath,
                OutError) ||
            !ExistingStore.TryGetCanonicalReadStamp(AfterCopy) || BeforeCopy != AfterCopy ||
            !ExistingStore.Checkpoint(OutError))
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
        if (!PriorBytes.Capture(WorldDatabasePath, false, OutError) ||
            !FOGSnapshotService::ValidateRecoveryImage(OutPreservedWorldPath, PreservedSchemaVersion, OutError) ||
            PreservedSchemaVersion != ExistingSchemaVersion ||
            !PriorBackup.Capture(OutPreservedWorldPath, OutError))
        {
            CleanupStaging();
            OutError = FString::Printf(
                TEXT("The prior World recovery image was not validated; no replacement was attempted. %s"),
                *OutError);
            return false;
        }

        const FString PreservedBackupId =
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

    if (!BoundIntent(OutError) || !ValidatedStage.Matches(StagingDatabasePath, OutError) ||
        (bHadWorld && !bPreserveUnreadableWorld && !PriorBytes.Matches(WorldDatabasePath, OutError)))
    { CleanupStaging(); return false; }
    if (!bHadWorld || bPreserveUnreadableWorld)
    {
        for (const TCHAR* Suffix : ImportDatabaseSuffixes)
        {
            if (Files.FileExists(*(WorldDatabasePath + Suffix)))
            {
                CleanupStaging();
                OutError = TEXT("A World file appeared before replacement. Recovery was stopped to preserve it.");
                return false;
            }
        }
    }

    bReplacementStarted = true;
    FOGSQLiteWorldStore TargetStore;
    if (!TargetStore.Open(
            WorldDatabasePath,
            OutError))
    {
        CleanupStaging();
        return false;
    }

    if (!BoundIntent(OutError) || !ValidatedStage.Matches(StagingDatabasePath, OutError) ||
        !TargetStore.RestoreFrom(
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
        HashFile(SourceBackupPath) != StagedOriginalHash || !SelectedSource.Matches(SourceBackupPath, OutError) ||
        !ValidatedStage.Matches(StagingDatabasePath, OutError) || !BoundIntent(OutError))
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

    if (!BoundIntent(OutError) ||
        !Files.Delete(*ImportIntentPath(WorldDatabasePath), true, true, true))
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
