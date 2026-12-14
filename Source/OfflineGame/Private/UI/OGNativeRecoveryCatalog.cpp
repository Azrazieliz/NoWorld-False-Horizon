#include "UI/OGNativeRecoveryCatalog.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"

namespace OGNativeRecoveryCatalog
{
namespace
{
bool ExactGeneratedId(const FString& Value,EGuidFormats Format)
{
    FGuid Guid;
    return FGuid::ParseExact(Value,Format,Guid) && Guid.IsValid() &&
        Guid.ToString(Format).Equals(Value,ESearchCase::CaseSensitive);
}

bool DirectChild(const FString& Path,const TCHAR* Folder)
{
    if (Path.IsEmpty() || !Path.EndsWith(TEXT(".db"),ESearchCase::CaseSensitive)) return false;
    const FString Root=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("OfflineGame"),Folder);
    const FString Expected=FPaths::Combine(Root,FPaths::GetCleanFilename(Path));
    return Path.Equals(Expected,ESearchCase::CaseSensitive) ||
        Path.Equals(FPaths::ConvertRelativePathToFull(Expected),ESearchCase::CaseSensitive);
}

bool Timestamp(const FString& Value)
{
    if (Value.Len()!=15 || Value[8]!=TEXT('T')) return false;
    for (int32 I=0;I<Value.Len();++I)
        if (I!=8 && !FChar::IsDigit(Value[I])) return false;
    return true;
}

bool DatedCopy(const FString& Base,const FString& Prefix)
{
    const FString Tail=Base.Mid(Prefix.Len());
    return Base.StartsWith(Prefix,ESearchCase::CaseSensitive) && Tail.Len()==48 &&
        Timestamp(Tail.Left(15)) && Tail[15]==TEXT('_') &&
        ExactGeneratedId(Tail.Mid(16),EGuidFormats::Digits);
}
}

bool IsImportPick(const FString& Path)
{
    return DirectChild(Path,TEXT("Import")) && ExactGeneratedId(FPaths::GetBaseFilename(Path),EGuidFormats::Digits);
}

FName Kind(const FOGBackupCatalogEntry& Entry)
{
    if (!Entry.WorldIdentity.Equals(TEXT("offlinegame:canonical_world"),ESearchCase::CaseSensitive) ||
        Entry.BackupId.IsEmpty() || Entry.BackupPathOrUri.IsEmpty()) return NAME_None;
    const FString& Id=Entry.BackupId;
    const FString& Path=Entry.BackupPathOrUri;
    const FString Base=FPaths::GetBaseFilename(Path);
    if (Base.Equals(Id,ESearchCase::CaseSensitive) && DatedCopy(Base,TEXT("world_")))
    {
        if (DirectChild(Path,TEXT("Snapshots"))) return TEXT("automatic");
        if (DirectChild(Path,TEXT("ManualBackups"))) return TEXT("manual");
    }
    if (Id.Equals(TEXT("pre_migration:")+Base,ESearchCase::CaseSensitive) &&
        DirectChild(Path,TEXT("MigrationRecovery")) &&
        DatedCopy(Base,FString::Printf(TEXT("pre_migration_schema_%d_"),Entry.SchemaVersion))) return TEXT("pre_migration");
    FString Token;
    FString Prefix;
    if (!Id.Split(TEXT(":"),&Prefix,&Token) || !ExactGeneratedId(Token,EGuidFormats::DigitsWithHyphensLower))
        return NAME_None;
    if (Prefix.Equals(TEXT("manual_export"),ESearchCase::CaseSensitive) && DirectChild(Path,TEXT("ExportStaging")) &&
        ExactGeneratedId(Base,EGuidFormats::Digits)) return TEXT("export");
    if (Prefix.Equals(TEXT("import_source"),ESearchCase::CaseSensitive) && IsImportPick(Path)) return TEXT("import");
    const FString PriorPrefix=TEXT("pre_import_");
    const FString PriorDate=Base.Mid(PriorPrefix.Len(),15);
    if (Prefix.Equals(TEXT("pre_import"),ESearchCase::CaseSensitive) && DirectChild(Path,TEXT("ImportRecovery")) &&
        Timestamp(PriorDate) && Base.Equals(PriorPrefix+PriorDate+TEXT("Z_")+Token,ESearchCase::CaseSensitive))
        return TEXT("pre_import");
    if (Prefix.Equals(TEXT("pre_import_unreadable"),ESearchCase::CaseSensitive) &&
        DirectChild(Path,TEXT("ImportRecovery")) &&
        Base.Equals(TEXT("pre_import_unreadable_")+Token,ESearchCase::CaseSensitive)) return TEXT("preserved");
    return NAME_None;
}

bool IsActionable(const FOGBackupCatalogEntry& Entry)
{
    const FName Type=Kind(Entry);
    return !Type.IsNone() && Type!=TEXT("preserved") && Entry.ValidationState==TEXT("validated") &&
        !Entry.ContentHash.IsEmpty() && IFileManager::Get().FileExists(*Entry.BackupPathOrUri);
}

bool IsSameEntry(const FOGBackupCatalogEntry& A,const FOGBackupCatalogEntry& B)
{
    return A.BackupId.Equals(B.BackupId,ESearchCase::CaseSensitive) &&
        A.BackupPathOrUri.Equals(B.BackupPathOrUri,ESearchCase::CaseSensitive) &&
        A.ContentHash.Equals(B.ContentHash,ESearchCase::CaseSensitive) &&
        A.ValidationState==B.ValidationState && A.SchemaVersion==B.SchemaVersion &&
        A.WorldIdentity.Equals(B.WorldIdentity,ESearchCase::CaseSensitive) &&
        A.SourceBuildVersion.Equals(B.SourceBuildVersion,ESearchCase::CaseSensitive) &&
        A.CreatedUtc.Equals(B.CreatedUtc,ESearchCase::CaseSensitive);
}
}
