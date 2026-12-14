#include "Runtime/OGPackageManagerService.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"
#include "Runtime/OGAndroidStorageMove.h"

#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Misc/LexFromString.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Serialization/Archive.h"

namespace
{
FOGEntityId UserActivationIntentId(const FOGContentId& PackageId)
{
    const FString Key=TEXT("noworld.package_user_activation.v1|")+PackageId.ToString();
    FTCHARToUTF8 Bytes(*Key); FMD5 Hash;
    Hash.Update(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length());
    uint8 Digest[16]; Hash.Final(Digest); FGuid Id;
    FGuid::ParseExact(BytesToHex(Digest,16),EGuidFormats::Digits,Id);
    return FOGEntityId(Id);
}

bool IsExternalInstallation(const FOGContentPackageRecord& Record)
{
    return !Record.InstallUri.IsEmpty() &&
        !Record.InstallUri.StartsWith(TEXT("embedded:"),ESearchCase::CaseSensitive);
}

bool MatchesStorageSource(const FOGContentPackageRecord& A,const FOGContentPackageRecord& B)
{
    return A.PackageId==B.PackageId && A.Version==B.Version &&
        A.ContentHash.Equals(B.ContentHash,ESearchCase::CaseSensitive) &&
        A.ManifestJson.Equals(B.ManifestJson,ESearchCase::CaseSensitive) &&
        A.InstallUri.Equals(B.InstallUri,ESearchCase::CaseSensitive) &&
        A.CompatibilityJson.Equals(B.CompatibilityJson,ESearchCase::CaseSensitive) &&
        A.Category==B.Category && A.StorageClass==B.StorageClass && A.SealedState==B.SealedState &&
        A.DownloadState==B.DownloadState && A.bInstalled==B.bInstalled &&
        A.bValidated==B.bValidated && A.bActivated==B.bActivated;
}

bool MayInvalidateActivation(const FOGContentPackageRecord& Record,bool bNativeWithdrawal,FString& Error)
{
    if (!Record.bActivated || !IsExternalInstallation(Record) || bNativeWithdrawal) return true;
    Error=TEXT("Withdraw the active external package through the verified native host: ")+Record.PackageId.ToString();
    return false;
}
}

bool FOGPackageManagerService::ReadUserActivationCutoff(const FOGContentId& PackageId,
    bool& bSuppressed,int64& LastDecisionTick,FString& Error) const
{
    bSuppressed=false; LastDecisionTick=-1; Error.Reset();
    if (!PackageId.IsValid())
    { Error=TEXT("User package intent requires an exact package ID."); return false; }
    bool Found=false; FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(UserActivationIntentId(PackageId),Found,Kind,State,Revision,Error)) return false;
    if (!Found) return true;
    TSharedPtr<FJsonObject> Json;
    FString Schema,StoredId,Tick;
    if (Kind!=TEXT("content_package_user_activation") ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(State),Json) || !Json ||
        !Json->HasTypedField<EJson::String>(TEXT("schema")) ||
        !Json->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.package_user_activation.v1") ||
        !Json->HasTypedField<EJson::String>(TEXT("package_id")) ||
        !Json->TryGetStringField(TEXT("package_id"),StoredId) ||
        !StoredId.Equals(PackageId.ToString(),ESearchCase::CaseSensitive) ||
        !Json->HasTypedField<EJson::String>(TEXT("world_tick_exact")) ||
        !Json->TryGetStringField(TEXT("world_tick_exact"),Tick) ||
        !LexTryParseString(LastDecisionTick,*Tick) || LastDecisionTick<0 || Tick!=LexToString(LastDecisionTick) ||
        !Json->HasTypedField<EJson::Boolean>(TEXT("suppressed")) ||
        !Json->TryGetBoolField(TEXT("suppressed"),bSuppressed))
    {
        bSuppressed=false; LastDecisionTick=-1;
        Error=TEXT("Canonical user package intent is malformed; automatic activation is withheld.");
        return false;
    }
    return true;
}

bool FOGPackageManagerService::SetUserActivationCutoff(const FOGContentId& PackageId,
    bool bSuppressed,int64 WorldTick,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || WorldTick<0)
    { Error=TEXT("Explicit package intent requires its native lifecycle transaction and canonical tick."); return false; }
    FOGContentPackageRecord Package; bool Found=false,Previous=false; int64 PriorTick=-1;
    if (!Store.TryReadContentPackageRecord(PackageId,Found,Package,Error)) return false;
    if (!Found || !IsExternalInstallation(Package) || Package.bActivated==bSuppressed)
    { Error=TEXT("Explicit package intent must match its actual external activation transition."); return false; }
    if (!ReadUserActivationCutoff(PackageId,Previous,PriorTick,Error)) return false;
    if (PriorTick>WorldTick)
    { Error=TEXT("Explicit package intent cannot precede the retained decision."); return false; }
    if (Previous==bSuppressed) return true;
    auto Json=MakeShared<FJsonObject>();
    Json->SetStringField(TEXT("schema"),TEXT("noworld.package_user_activation.v1"));
    Json->SetStringField(TEXT("package_id"),PackageId.ToString());
    Json->SetStringField(TEXT("world_tick_exact"),LexToString(WorldTick));
    Json->SetBoolField(TEXT("suppressed"),bSuppressed);
    FString State;
    if (!FJsonSerializer::Serialize(Json,TJsonWriterFactory<>::Create(&State)))
    { Error=TEXT("Cannot encode canonical user package intent."); return false; }
    // Same canonical World store and transaction as activation/withdrawal.
    // Revision replacement and storage repair do not own this identity.
    return Store.UpsertEntity(UserActivationIntentId(PackageId),TEXT("content_package_user_activation"),
        WorldTick,State,Error);
}

bool FOGPackageManagerService::RegisterPackage(
    const FOGContentPackageRecord& Package,
    FString& OutError)
{
    return RegisterPackageInternal(Package,false,OutError);
}
bool FOGPackageManagerService::RegisterPackageInternal(
    const FOGContentPackageRecord& Package,bool bVerifiedRevision,FString& OutError)
{
    FOGContentPackageRecord Registered = Package;
    // Registration/update cannot bypass dependency-aware activation.
    Registered.bActivated = false;

    if (!Store.BeginTransaction(
            OutError))
    {
        return false;
    }

    TSet<FOGContentId> Visited;
    bool bFound=false;
    FOGContentPackageRecord Prior;
    // Catalog refresh or imported metadata must not displace a ready
    // external revision, even while inactive. Only the verified installer
    // has proved the replacement manifest and its durable receipt.
    const bool bReadPrior=Store.TryReadContentPackageRecord(Registered.PackageId,bFound,Prior,OutError);
    const bool bReplacesReadyExternal=bReadPrior && bFound &&
        Prior.bInstalled && Prior.bValidated && IsExternalInstallation(Prior);
    if (bReplacesReadyExternal && !bVerifiedRevision)
        OutError=TEXT("Only the verified native installer may replace a ready external package revision.");
    if (!bReadPrior || (bReplacesReadyExternal && !bVerifiedRevision) ||
        (bFound && !MayInvalidateActivation(Prior,false,OutError)) ||
        !Store.UpsertContentPackageRecord(
            Registered,
            OutError) ||
        !DeactivatePackageAndDependents(
            Registered.PackageId,
            Visited,
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    if (!Store.CommitTransaction(
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    return true;
}

bool FOGPackageManagerService::RegisterPackageWithDependencies(const FOGContentPackageRecord& Package,
    const TArray<FOGPackageDependencyRecord>& Dependencies,
    const FOGContentPackageRecord* ExpectedPrior,FString& Error,TFunctionRef<bool(FString&)> RecheckWorldClaims)
{
    Error.Reset();
    if (!IsExternalInstallation(Package))
    { Error=TEXT("Verified dependency replacement requires a native external installation."); return false; }
    TSet<FOGContentId> Seen;
    for (const auto& Edge:Dependencies)
    {
        if (Edge.PackageId!=Package.PackageId || !Edge.DependencyPackageId.IsValid() ||
            Edge.DependencyPackageId==Package.PackageId || Edge.MinimumVersion<=0 || Seen.Contains(Edge.DependencyPackageId))
        { Error=TEXT("Invalid or duplicate trusted installation dependency."); return false; }
        Seen.Add(Edge.DependencyPackageId);
    }
    if (!Store.BeginTransaction(Error)) return false;
    const auto Rollback=[&]()
    {
        FString Failure;
        if (!Store.RollbackTransaction(Failure)) Error+=TEXT(" Dependency replacement rollback failed: ")+Failure;
        return false;
    };
    FOGContentPackageRecord Current;
    bool bFound=false;
    if (!Store.TryReadContentPackageRecord(Package.PackageId,bFound,Current,Error)) return Rollback();
    // Native receipt/compatibility decisions were taken against the prior
    // canonical row before hashing/copying. The write lock must still protect
    // exactly that source (or its explicit absence) before replacing anything.
    if (bFound!=(ExpectedPrior!=nullptr) || (ExpectedPrior && !MatchesStorageSource(*ExpectedPrior,Current)))
    { Error=TEXT("Canonical package changed during verified native installation or recovery."); return Rollback(); }
    // Two different package IDs can race for a canonical location without
    // changing the reviewed prior for either ID. Recheck authenticated
    // competing declarations while this same canonical write lock is held.
    if (!RecheckWorldClaims(Error)) return Rollback();
    if (!RegisterPackageInternal(Package,true,Error) ||
        !Store.ClearPackageDependencies(Package.PackageId,Error)) return Rollback();
    for (const auto& Edge:Dependencies)
        if (!Store.UpsertPackageDependency(Edge,Error)) return Rollback();
    if (!ValidateDependencyGraphInternal(&Package.PackageId,false,Error) || !Store.CommitTransaction(Error)) return Rollback();
    return true;
}

bool FOGPackageManagerService::SetDependency(
    const FOGPackageDependencyRecord& Dependency,
    FString& OutError)
{
    if (!Store.BeginTransaction(
            OutError))
    {
        return false;
    }

    bool bFound=false;
    FOGContentPackageRecord Owner;
    if (!Store.TryReadContentPackageRecord(Dependency.PackageId,bFound,Owner,OutError) ||
        !bFound || IsExternalInstallation(Owner))
    {
        if (OutError.IsEmpty())
            OutError=TEXT("External package dependencies may only be set by the trusted installation manifest.");
        FString Failure;
        if (!Store.RollbackTransaction(Failure)) OutError+=TEXT(" Dependency edit rollback failed: ")+Failure;
        return false;
    }

    if (!Store.UpsertPackageDependency(
            Dependency,
            OutError) ||
        !ValidateDependencyGraphInternal(&Dependency.PackageId,false,OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    // Changing dependency semantics invalidates any prior activation proof for
    // this package and every package above it in the dependency graph.
    TSet<FOGContentId> Visited;
    if (!DeactivatePackageAndDependents(
            Dependency.PackageId,
            Visited,
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    if (!Store.CommitTransaction(
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    return true;
}

#if PLATFORM_ANDROID
bool FOGAndroidStorageMove::Matches(const FOGContentPackageRecord& A,const FOGContentPackageRecord& B)
{ return MatchesStorageSource(A,B); }
#endif

bool FOGPackageManagerService::MovePackageStorage(
    const FOGContentId& PackageId,
    const FString& DestinationRoot,
    FName DestinationStorageClass,
    FString& OutNewInstallUri,
    FString& OutError,
    const FOGContentPackageRecord* ExpectedSource)
{
    OutNewInstallUri.Reset();
    OutError.Reset();

    if (Store.IsWriteTransactionActive())
    {
        OutError=TEXT("Package relocation must own its durable persistence boundary.");
        return false;
    }
    if (!PackageId.IsValid() ||
        DestinationRoot.IsEmpty() ||
        DestinationStorageClass.IsNone())
    {
        OutError = TEXT("Package move requires a valid package, destination and storage class.");
        return false;
    }

    bool bFound = false;
    FOGContentPackageRecord Package;
    if (!Store.TryReadContentPackageRecord(
            PackageId,
            bFound,
            Package,
            OutError))
    {
        return false;
    }
    if (!bFound)
    {
        OutError = TEXT("Package move target is unknown.");
        return false;
    }
    if (ExpectedSource && !MatchesStorageSource(*ExpectedSource,Package))
    {
        OutError=TEXT("The verified package source changed before storage relocation.");
        return false;
    }
    if (!Package.bInstalled || !Package.bValidated)
    {
        OutError = TEXT("Only installed, validated packages can be moved.");
        return false;
    }
    if (Package.bActivated)
    {
        OutError = TEXT("Deactivate the package before moving its files.");
        return false;
    }
    if (Package.InstallUri.IsEmpty())
    {
        OutError = TEXT("Package has no movable install location.");
        return false;
    }

    IFileManager& FileManager = IFileManager::Get();
    IPlatformFile& PlatformFile =
        FPlatformFileManager::Get().GetPlatformFile();

    const bool bSourceFile =
        FileManager.FileExists(*Package.InstallUri);
    const bool bSourceDirectory =
        FileManager.DirectoryExists(*Package.InstallUri);
    if (!bSourceFile && !bSourceDirectory)
    {
        OutError = TEXT("Package install location no longer exists.");
        return false;
    }
    if (ExpectedSource && (!bSourceFile || bSourceDirectory))
    { OutError=TEXT("Verified native package storage requires a single managed archive."); return false; }
    const FOGContentPackageRecord OriginalSelection=Package;

    const FString SourcePath = FPaths::ConvertRelativePathToFull(Package.InstallUri);
    FString Leaf =
        FPaths::GetCleanFilename(Package.InstallUri);
    if (Leaf.IsEmpty())
    {
        Leaf = FPaths::MakeValidFileName(PackageId.ToString());
    }

    const FString DestinationPath = FPaths::ConvertRelativePathToFull(
        FPaths::Combine(DestinationRoot, Leaf));
    if (ExpectedSource && !FOGLocallyInstalledPackageProvider::CheckStorageMovePaths(
        Package,DestinationPath,DestinationRoot,OutError)) return false;
    if (FPaths::IsSamePath(SourcePath, DestinationPath))
    {
        OutNewInstallUri = Package.InstallUri;
        return true;
    }

    // An interruption after receipt publication but before canonical commit
    // leaves a known second file. Reuse it only under that native transition;
    // never merge with or overwrite an unrelated occupied destination.
    const bool bOccupied=FileManager.FileExists(*DestinationPath);
    const bool bReusingTransition=bOccupied && bSourceFile && ExpectedSource &&
        FOGLocallyInstalledPackageProvider::IsInterruptedMoveTarget(Package,DestinationPath,DestinationRoot);
    bool bPreparedCopy=false;
#if PLATFORM_ANDROID
    auto* const Move=FOGAndroidStorageMove::Current();
    if (Move)
    {
        if (!ExpectedSource || !bSourceFile || !bOccupied ||
            !Move->MatchCopy(Package,DestinationPath,DestinationStorageClass,bReusingTransition,OutError))
        { if (OutError.IsEmpty()) OutError=TEXT("The prepared storage copy is no longer available."); return false; }
        bPreparedCopy=true;
    }
#endif
    if ((bOccupied && !bReusingTransition && !bPreparedCopy) || FileManager.DirectoryExists(*DestinationPath))
    {
        OutError = TEXT("Package move destination already exists; existing files were preserved.");
        return false;
    }
    if (bSourceDirectory &&
        (FPaths::IsUnderDirectory(DestinationPath, SourcePath) ||
         FPaths::IsUnderDirectory(SourcePath, DestinationPath)))
    {
        OutError = TEXT("Package directory move cannot use a destination nested inside or around its source.");
        return false;
    }
    if (!PlatformFile.CreateDirectoryTree(*FPaths::GetPath(DestinationPath)))
    {
        OutError = TEXT("Unable to create the destination package directory.");
        return false;
    }

    const auto RemoveOwnedCopy = [&]()
    {
        if (bReusingTransition || bPreparedCopy) return; // Not created by this synchronous command.
        if (ExpectedSource && bSourceFile && FileManager.FileExists(*DestinationPath))
        {
            FString Failure;
            if (!FOGLocallyInstalledPackageProvider::VerifyStorageRetirement(Store,OriginalSelection,
                DestinationPath,DestinationRoot,nullptr,Failure))
            {
                OutError+=TEXT(" Both locations retained because cleanup authority was uncertain: ")+Failure;
                return;
            }
        }
        const bool bRemoved = bSourceFile
            ? (!FileManager.FileExists(*DestinationPath) ||
               PlatformFile.DeleteFile(*DestinationPath))
            : (!FileManager.DirectoryExists(*DestinationPath) ||
               PlatformFile.DeleteDirectoryRecursively(*DestinationPath));
        if (!bRemoved)
        {
            OutError += FString::Printf(
                TEXT(" Unreferenced copied files remain at '%s'; original storage is intact."),
                *DestinationPath);
        }
    };

    // Keep original storage untouched until a byte-verified copy is accepted by
    // the canonical store. Copy failure must never strand its old install URI.
    const bool bCopied = bPreparedCopy || bReusingTransition || (bSourceFile
        ? FileManager.Copy(*DestinationPath, *SourcePath, false, false) == COPY_OK
        : PlatformFile.CopyDirectoryTree(*DestinationPath, *SourcePath, false));
    if (!bCopied)
    {
        // A failed copy may also mean another writer acquired the destination
        // after the existence check. Never delete that unproven destination.
        OutError = FString::Printf(
            TEXT("Package copy failed; original storage remains authoritative. Inspect any partial destination at '%s' before cleanup."),
            *DestinationPath);
        return false;
    }

    const auto VerifyFileCopy = [&](const FString& From, const FString& To)
    {
        TUniquePtr<FArchive> Original(FileManager.CreateFileReader(*From));
        TUniquePtr<FArchive> Copied(FileManager.CreateFileReader(*To));
        if (!Original || !Copied || Original->TotalSize() < 0 ||
            Original->TotalSize() != Copied->TotalSize())
        {
            return false;
        }
        TArray<uint8> OriginalBytes;
        TArray<uint8> CopiedBytes;
        OriginalBytes.SetNumUninitialized(64 * 1024);
        CopiedBytes.SetNumUninitialized(64 * 1024);
        int64 Remaining = Original->TotalSize();
        while (Remaining > 0)
        {
            const int64 Chunk = FMath::Min<int64>(Remaining, OriginalBytes.Num());
            Original->Serialize(OriginalBytes.GetData(), Chunk);
            Copied->Serialize(CopiedBytes.GetData(), Chunk);
            if (Original->IsError() || Copied->IsError() ||
                FMemory::Memcmp(OriginalBytes.GetData(), CopiedBytes.GetData(), Chunk) != 0)
            {
                return false;
            }
            Remaining -= Chunk;
        }
        return !Original->IsError() && !Copied->IsError();
    };
    bool bVerified = bPreparedCopy || (bSourceFile
        ? VerifyFileCopy(SourcePath, DestinationPath)
        : PlatformFile.DirectoryExists(*DestinationPath));
    if (bVerified && bSourceDirectory)
    {
        FString SourceRoot = SourcePath;
        FPaths::NormalizeDirectoryName(SourceRoot);
        SourceRoot += TEXT("/");
        bVerified = PlatformFile.IterateDirectoryRecursively(*SourcePath,
            [&](const TCHAR* Entry, bool bIsDirectory)
            {
                FString RelativePath = FPaths::ConvertRelativePathToFull(Entry);
                if (!FPaths::MakePathRelativeTo(RelativePath, *SourceRoot))
                {
                    return false;
                }
                const FString CopiedPath = FPaths::Combine(DestinationPath, RelativePath);
                return bIsDirectory
                    ? PlatformFile.DirectoryExists(*CopiedPath)
                    : VerifyFileCopy(Entry, CopiedPath);
            });
    }
    if (!bVerified)
    {
        OutError = TEXT("Package copy verification failed; original storage remains authoritative.");
        RemoveOwnedCopy();
        return false;
    }

    // Native receipts are outside the importable world DB. Preserve their authority through
    // this existing storage operation; legacy/unreceipted packages gain no installation trust.
    FOGOptionalPackageStorageReceiptMove ReceiptMove;
    if (!FOGLocallyInstalledPackageProvider::PrepareStorageMove(
            Package, DestinationPath, FPaths::ConvertRelativePathToFull(DestinationRoot), ReceiptMove, OutError) ||
        (ExpectedSource && ReceiptMove.ReceiptFilename.IsEmpty()) ||
        (bReusingTransition && !FOGLocallyInstalledPackageProvider::IsInterruptedMoveTarget(
            Package,DestinationPath,DestinationRoot)))
    {
        if (OutError.IsEmpty()) OutError=TEXT("The native relocation receipt no longer matches both files.");
        RemoveOwnedCopy();
        return false;
    }
    if (!Store.BeginTransaction(OutError))
    {
        RemoveOwnedCopy();
        return false;
    }
    bool bReceiptPublished=false;
    const auto RollbackMove=[&]()
    {
        FString ReceiptError;
        if (!Store.RollbackTransaction(ReceiptError) || Store.IsWriteTransactionActive())
        {
            OutError+=TEXT(" Canonical rollback unconfirmed; both verified storage candidates retained: ")+ReceiptError;
            return false;
        }
        if (bReceiptPublished && !FOGLocallyInstalledPackageProvider::RollbackStorageMove(ReceiptMove,ReceiptError))
        {
            OutError+=TEXT(" Native receipt rollback unconfirmed; both verified storage candidates retained: ")+ReceiptError;
            return false;
        }
        RemoveOwnedCopy();
        return false;
    };
    FOGContentPackageRecord Current;
    bool bStillFound=false;
    if (!Store.TryReadContentPackageRecord(PackageId,bStillFound,Current,OutError)) return RollbackMove();
    if (!bStillFound || !MatchesStorageSource(Package,Current))
    { OutError=TEXT("The canonical package source changed while its storage was copied."); return RollbackMove(); }
#if PLATFORM_ANDROID
    if (Move && !Move->BeforePublish(ReceiptMove,OutError)) return RollbackMove();
#endif
    if (!FOGLocallyInstalledPackageProvider::PublishStorageMove(ReceiptMove,OutError)) return RollbackMove();
    bReceiptPublished=true;
    Package.InstallUri=DestinationPath;
    Package.StorageClass=DestinationStorageClass;
    if (!Store.UpsertContentPackageRecord(Package,OutError)) return RollbackMove();
#if PLATFORM_ANDROID
    if (Move && !Move->FilesCurrent())
    { OutError=TEXT("The storage copy changed during publication."); return RollbackMove(); }
#endif
    if (!Store.CommitTransaction(OutError)) return RollbackMove();
#if PLATFORM_ANDROID
    if (Move) Move->Committed(Package);
#endif

    OutNewInstallUri = DestinationPath;
    // The transitional receipt already authorizes either exact verified copy.
    // If finalization fails, retain both copies: reopening resolves the path
    // selected by the durable canonical record, without losing the source.
    FString FinalizeError;
    if (!FOGLocallyInstalledPackageProvider::FinalizeStorageMove(ReceiptMove,FinalizeError))
    {
        OutError=TEXT("Package destination committed; transitional receipt and original bytes retained: ")+FinalizeError;
        return false;
    }
    // A prepared Android request separately rereads both files after
    // commitment. The old copy stays until it finishes that proof.
    if (bPreparedCopy) return true;
    if (!ReceiptMove.ReceiptFilename.IsEmpty())
    {
        FOGContentPackageRecord Committed;
        bool bCommitted=false;
        if (!Store.TryReadContentPackageRecord(PackageId,bCommitted,Committed,FinalizeError) || !bCommitted ||
            !MatchesStorageSource(Package,Committed) ||
            !FOGLocallyInstalledPackageProvider::VerifyStorageRetirement(
                Store,Committed,SourcePath,FString(),&ReceiptMove,FinalizeError))
        {
            OutError=TEXT("Storage selection committed; both copies retained because retirement was not verified. ")+FinalizeError;
            return false;
        }
    }
    const bool bRemovedOriginal = bSourceFile
        ? PlatformFile.DeleteFile(*SourcePath)
        : PlatformFile.DeleteDirectoryRecursively(*SourcePath);
    if (!bRemovedOriginal)
    {
        // The verified destination is already canonical. Do not roll back to a
        // source directory that may have been only partially removed.
        OutError = FString::Printf(
            TEXT("Package is now stored at '%s', but old-storage cleanup at '%s' is incomplete. Preserve the new location; remove only the old remnants when safe."),
            *DestinationPath, *SourcePath);
        return false;
    }
    return true;
}

bool FOGPackageManagerService::ValidateDependencyGraph(
    FString& OutError) const
{
    return ValidateDependencyGraphInternal(
        nullptr,false,
        OutError);
}

bool FOGPackageManagerService::ValidateDependencyGraphInternal(
    const FOGContentId* GraphRoot,bool bRequireActivation,
    FString& OutError) const
{
    OutError.Reset();

    TArray<FOGContentPackageRecord> Packages;
    if (!Store.ListContentPackageRecords(
            Packages,
            OutError))
    {
        return false;
    }

    TMap<FOGContentId, FOGContentPackageRecord> ById;
    for (const FOGContentPackageRecord& Package :
         Packages)
    {
        ById.Add(
            Package.PackageId,
            Package);
    }

    TMap<FOGContentId, int32> VisitState;
    TFunction<bool(const FOGContentId&)> VisitForCycle =
        [&](const FOGContentId& PackageId)
        {
            const int32* ExistingState =
                VisitState.Find(PackageId);
            if (ExistingState && *ExistingState == 1)
            {
                OutError = FString::Printf(
                    TEXT("Package dependency cycle detected at %s."),
                    *PackageId.ToString());
                return false;
            }
            if (ExistingState && *ExistingState == 2)
            {
                return true;
            }

            if (!ById.Contains(PackageId))
            {
                OutError = FString::Printf(
                    TEXT("Package dependency graph references unknown package %s."),
                    *PackageId.ToString());
                return false;
            }

            VisitState.Add(PackageId, 1);

            TArray<FOGPackageDependencyRecord> Dependencies;
            if (!Store.ListPackageDependencies(
                    PackageId,
                    Dependencies,
                    OutError))
            {
                return false;
            }

            for (const FOGPackageDependencyRecord& Dependency :
                 Dependencies)
            {
                const FOGContentPackageRecord* Required =
                    ById.Find(Dependency.DependencyPackageId);
                if (!Required)
                {
                    OutError = FString::Printf(
                        TEXT("Package %s depends on missing package %s."),
                        *PackageId.ToString(),
                        *Dependency.DependencyPackageId.ToString());
                    return false;
                }

                if (Required->Version < Dependency.MinimumVersion)
                {
                    OutError = FString::Printf(
                        TEXT("Package %s requires %s version %d or newer; installed version is %d."),
                        *PackageId.ToString(),
                        *Dependency.DependencyPackageId.ToString(),
                        Dependency.MinimumVersion,
                        Required->Version);
                    return false;
                }

                if (!VisitForCycle(
                        Dependency.DependencyPackageId))
                {
                    return false;
                }
            }

            VisitState.Add(PackageId, 2);
            return true;
        };

    // Activation and dependency edits validate their own closure. An inactive
    // broken/unavailable unrelated package cannot disable the rest of the game.
    // The explicit whole-graph validator remains available for diagnostics.
    if (GraphRoot)
    {
        if (!VisitForCycle(*GraphRoot)) return false;
    }
    else
    {
        for (const auto& Package:Packages)
            if (!VisitForCycle(Package.PackageId)) return false;
    }
    if (!bRequireActivation) return true;
    if (!GraphRoot) { OutError=TEXT("Activation requires a graph root."); return false; }

    const FOGContentPackageRecord* Target =
        ById.Find(*GraphRoot);
    if (!Target)
    {
        OutError =
            TEXT("Package activation target is unknown.");
        return false;
    }

    if (!Target->bInstalled ||
        !Target->bValidated ||
        Target->DownloadState != FName(TEXT("installed")))
    {
        OutError =
            TEXT("Package must be installed, downloaded and validated before activation.");
        return false;
    }

    TSet<FOGContentId> ReadyVisited;
    TFunction<bool(const FOGContentId&)> ValidateReady =
        [&](const FOGContentId& PackageId)
        {
            if (ReadyVisited.Contains(PackageId))
            {
                return true;
            }
            ReadyVisited.Add(PackageId);

            TArray<FOGPackageDependencyRecord> Dependencies;
            if (!Store.ListPackageDependencies(
                    PackageId,
                    Dependencies,
                    OutError))
            {
                return false;
            }

            for (const FOGPackageDependencyRecord& Dependency :
                 Dependencies)
            {
                const FOGContentPackageRecord* Required =
                    ById.Find(Dependency.DependencyPackageId);
                if (!Required ||
                    Required->Version < Dependency.MinimumVersion ||
                    !Required->bInstalled ||
                    !Required->bValidated ||
                    Required->DownloadState != FName(TEXT("installed")) ||
                    !Required->bActivated)
                {
                    OutError = FString::Printf(
                        TEXT("Package %s dependency %s is not activation-ready at required version %d."),
                        *PackageId.ToString(),
                        *Dependency.DependencyPackageId.ToString(),
                        Dependency.MinimumVersion);
                    return false;
                }

                if (!ValidateReady(
                        Dependency.DependencyPackageId))
                {
                    return false;
                }
            }
            return true;
        };

    return ValidateReady(
        *GraphRoot);
}

bool FOGPackageManagerService::DeactivatePackageAndDependents(
    const FOGContentId& PackageId,
    TSet<FOGContentId>& Visited,
    FString& OutError,bool bNativeWithdrawal)
{
    if (!PackageId.IsValid())
    {
        OutError =
            TEXT("Package deactivation requires a valid ID.");
        return false;
    }

    if (Visited.Contains(
            PackageId))
    {
        return true;
    }
    Visited.Add(
        PackageId);
    bool bFound=false;
    FOGContentPackageRecord Current;
    if (!Store.TryReadContentPackageRecord(PackageId,bFound,Current,OutError) ||
        (bFound && !MayInvalidateActivation(Current,bNativeWithdrawal,OutError))) return false;

    TArray<FOGContentPackageRecord> Packages;
    if (!Store.ListContentPackageRecords(
            Packages,
            OutError))
    {
        return false;
    }

    for (const FOGContentPackageRecord& Candidate :
         Packages)
    {
        if (Candidate.PackageId ==
            PackageId)
        {
            continue;
        }

        TArray<FOGPackageDependencyRecord> Dependencies;
        if (!Store.ListPackageDependencies(
                Candidate.PackageId,
                Dependencies,
                OutError))
        {
            return false;
        }

        const bool bDependsOnTarget =
            Dependencies.ContainsByPredicate(
                [&PackageId](
                    const FOGPackageDependencyRecord& Dependency)
                {
                    return Dependency.DependencyPackageId ==
                        PackageId;
                });

        if (bDependsOnTarget &&
            !DeactivatePackageAndDependents(
                Candidate.PackageId,
                Visited,
                OutError,bNativeWithdrawal))
        {
            return false;
        }
    }

    return Store.SetContentPackageActivated(
        PackageId,
        false,
        OutError);
}

bool FOGPackageManagerService::ActivatePackage(const FOGContentId& PackageId,FString& OutError)
{
    return ActivatePackageInternal(PackageId,nullptr,OutError);
}

bool FOGPackageManagerService::ActivateVerifiedPackage(const FOGContentPackageRecord& Verified,FString& OutError)
{
    if (!Store.IsWriteTransactionActive())
    { OutError=TEXT("Verified package activation must use its native host transaction."); return false; }
    return ActivatePackageInternal(Verified.PackageId,&Verified,OutError);
}

bool FOGPackageManagerService::ActivatePackageInternal(const FOGContentId& PackageId,
    const FOGContentPackageRecord* Verified,FString& OutError)
{
    if (!PackageId.IsValid())
    { OutError=TEXT("Package activation requires a valid ID."); return false; }
    FOGContentPackageRecord Current;
    bool bFound=false;
    if (!Store.TryReadContentPackageRecord(PackageId,bFound,Current,OutError)) return false;
    if (!bFound)
    { OutError=TEXT("Package activation requires a registered installation."); return false; }
    if (IsExternalInstallation(Current) && !Verified)
    { OutError=TEXT("External package activation requires its verified native host."); return false; }
    if (Verified && (Current.PackageId!=Verified->PackageId || Current.Version!=Verified->Version ||
        !Current.ContentHash.Equals(Verified->ContentHash,ESearchCase::CaseSensitive) ||
        !Current.ManifestJson.Equals(Verified->ManifestJson,ESearchCase::CaseSensitive) ||
        !Current.InstallUri.Equals(Verified->InstallUri,ESearchCase::CaseSensitive)))
    { OutError=TEXT("Canonical installation changed before the verified activation commit."); return false; }
    if (!ValidateDependencyGraphInternal(&PackageId,true,OutError)) return false;
    return Store.SetContentPackageActivated(PackageId,true,OutError);
}

bool FOGPackageManagerService::DeactivateVerifiedClosure(const FOGContentId& PackageId,FString& OutError)
{
    if (!Store.IsWriteTransactionActive())
    { OutError=TEXT("Verified package deactivation must use its native host transaction."); return false; }
    TSet<FOGContentId> Visited;
    return DeactivatePackageAndDependents(PackageId,Visited,OutError,true);
}

bool FOGPackageManagerService::DeactivatePackage(
    const FOGContentId& PackageId,
    FString& OutError)
{
    if (!Store.BeginTransaction(
            OutError))
    {
        return false;
    }

    TSet<FOGContentId> Visited;
    if (!DeactivatePackageAndDependents(
            PackageId,
            Visited,
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    if (!Store.CommitTransaction(
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    return true;
}
