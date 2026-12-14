#include "Runtime/OGLocallyInstalledPackageProvider.h"
#include "Runtime/OGAndroidDeliveryCopy.h"
#include "Runtime/OGAndroidPackageAccess.h"
#include "Runtime/OGAndroidStorageMove.h"
#include "UObject/UObjectGlobals.h"
#include "Content/OGDefinitionLibrary.h"
#include "Characters/OGCharacterAppearanceDefinition.h"
#include "UI/OGGate12CharacterVisualCatalog.h"
#include "World/OGWorldRegionManifest.h"
#include "Runtime/OGPackageManagerService.h"
#include "Persistence/OGWorldStore.h"
#include "ContentStreaming.h"
#include "Containers/StringConv.h"
#include "AssetRegistry/AssetRegistryState.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "IPlatformCrypto.h"
#include "IPlatformFilePak.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "PlatformCryptoTypes.h"
#include "Serialization/Archive.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/GarbageCollection.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"
#if PLATFORM_ANDROID
#include <cstdio>
#endif


namespace
{
FString Normalize(const FString& Path)
{
    FString Result = FPaths::ConvertRelativePathToFull(Path);
    FPaths::NormalizeFilename(Result);
    if (!FPaths::CollapseRelativeDirectories(Result)) return FString();
    return Result;
}
bool SafePath(const FString& Path, const FString& ManagedRoot, FString& Error)
{
    const FString Full = Normalize(Path), Base = Normalize(ManagedRoot);
    if (Path.IsEmpty() || FPaths::IsRelative(Path) || Full.IsEmpty() || Base.IsEmpty() ||
        !FPaths::IsUnderDirectory(Full, Base))
    { Error = TEXT("Optional payload must remain in its native-approved managed storage root."); return false; }
    // Reject symlink/junction substitution, including ancestors of a native-approved root.
    IPlatformFile& Files = FPlatformFileManager::Get().GetPlatformFile();
    FString Current = Full;
    while (!Current.IsEmpty())
    {
        if (Files.IsSymlink(*Current) == ESymlinkResult::Symlink)
        { Error = TEXT("Optional managed storage cannot traverse symbolic links."); return false; }
        const FString Parent = FPaths::GetPath(Current);
        if (Parent == Current) break;
        Current = Parent;
    }
    return true;
}
bool IsSha256(const FString& Hash)
{
    if (Hash.Len() != 64) return false;
    for (TCHAR C : Hash) if (!FChar::IsHexDigit(C)) return false;
    return true;
}
bool IsRegistryPathToken(const FString& Token)
{
    if (Token.IsEmpty()) return false;
    for (const TCHAR C:Token)
        if (!((C>=TEXT('A') && C<=TEXT('Z')) || (C>=TEXT('a') && C<=TEXT('z')) ||
              (C>=TEXT('0') && C<=TEXT('9')) || C==TEXT('_'))) return false;
    return true;
}
bool ParseCookedRegistry(const FString& ManifestJson,FOGOptionalPackageContainer& Container,FString& Error)
{
    Container.bRequireBaseClosure=false;
    Container.CookedRegistryFile.Reset(); Container.CookedRegistrySha256.Reset(); Container.BaseRegistrySha256.Reset();
    TSharedPtr<FJsonObject> Manifest;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(ManifestJson),Manifest) || !Manifest)
    { Error=TEXT("Invalid trusted native package manifest."); return false; }
    if (!Manifest->HasField(TEXT("cooked_registry"))) return true; // Legacy evidence is not registry-qualified.
    const TSharedPtr<FJsonObject>* Row=nullptr;
    FString Relative,Hash,BaseHash;
    if (!Manifest->TryGetObjectField(TEXT("cooked_registry"),Row) || !Row || !*Row ||
        !(*Row)->TryGetStringField(TEXT("path"),Relative) ||
        !(*Row)->TryGetStringField(TEXT("sha256"),Hash) || !IsSha256(Hash) ||
        !(*Row)->TryGetStringField(TEXT("base_sha256"),BaseHash) || !IsSha256(BaseHash) ||
        !FPaths::IsRelative(Relative) || Relative.Contains(TEXT("\\")) || Relative.Contains(TEXT(":")) ||
        !Relative.EndsWith(TEXT(".assetregistry.bin"),ESearchCase::CaseSensitive))
    { Error=TEXT("Cooked registry evidence requires an exact Content-relative .assetregistry.bin, its SHA256 and the base application registry SHA256."); return false; }
    if ((*Row)->HasField(TEXT("contract")))
    {
        FString Contract;
        if (!(*Row)->HasTypedField<EJson::String>(TEXT("contract")) ||
            !(*Row)->TryGetStringField(TEXT("contract"),Contract) ||
            !Contract.Equals(TEXT("cooked_registry_v2"),ESearchCase::CaseSensitive) || (*Row)->Values.Num()!=4)
        { Error=TEXT("Unsupported or ambiguous cooked dependency contract."); return false; }
        Container.bRequireBaseClosure=true;
    }
    TArray<FString> Segments; Relative.ParseIntoArray(Segments,TEXT("/"),false);
    if (!Relative.StartsWith(TEXT("NoWorld/Packages/"),ESearchCase::CaseSensitive) || Segments.Num()<3)
    { Error=TEXT("Cooked registry evidence must belong to the exact optional package namespace."); return false; }
    for (int32 I=2; I<Segments.Num(); ++I)
    {
        const FString Stem=I==Segments.Num()-1?Segments[I].LeftChop(FCString::Strlen(TEXT(".assetregistry.bin"))):Segments[I];
        if (!IsRegistryPathToken(Stem))
        { Error=TEXT("Invalid exact cooked registry evidence path component."); return false; }
    }
    const FString Root=Normalize(FPaths::ProjectContentDir());
    Container.CookedRegistryFile=Normalize(FPaths::Combine(Root,Relative));
    Container.CookedRegistrySha256=Hash.ToLower(); Container.BaseRegistrySha256=BaseHash.ToLower();
    if (Root.IsEmpty() || Container.CookedRegistryFile.IsEmpty() ||
        !FPaths::IsUnderDirectory(Container.CookedRegistryFile,Root))
    { Error=TEXT("Cooked registry evidence escapes project Content."); return false; }
    return true;
}
FString ReceiptFile(const FString& Root, const FOGContentPackageRecord& Package)
{
    // The receipt body also checks the full identity: this index is never provenance.
    const FString Key = Package.PackageId.ToString() + TEXT("|") + FString::FromInt(Package.Version) + TEXT("|") + Package.ContentHash;
    return FPaths::Combine(Root, TEXT("Receipts"), FMD5::HashAnsiString(*Key) + TEXT(".json"));
}
FString SerializeReceipt(const TSharedPtr<FJsonObject>& Object);
bool ReadReceipt(const FString& Root, const FOGContentPackageRecord& Package,
    TSharedPtr<FJsonObject>& Receipt, FString& Json,FString& Error,FString* OutRawReceipt=nullptr)
{
    const FString Filename = ReceiptFile(Root, Package);
    if (!SafePath(Filename, Root, Error)) return false;
    if (!FFileHelper::LoadFileToString(Json, *Filename) ||
        !UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Receipt) || !Receipt)
    { if (Error.IsEmpty()) Error=TEXT("No native installation receipt exists for this optional package."); return false; }
    // A caller preparing another transition must retain the actual on-disk
    // prior receipt, not the normalized view of its selected path.
    FString RawReceipt=OutRawReceipt?Json:FString();
    FString Id, Hash, Manifest, Path, ManagedRoot;
    double Version = 0., ReceiptVersion = 0., Order = -1.;
    if (!Receipt->TryGetNumberField(TEXT("receipt_version"), ReceiptVersion) || ReceiptVersion != 1 ||
        !Receipt->TryGetStringField(TEXT("package_id"), Id) || !Id.Equals(Package.PackageId.ToString(),ESearchCase::CaseSensitive) ||
        !Receipt->TryGetNumberField(TEXT("version"), Version) || Version != Package.Version ||
        !Receipt->TryGetStringField(TEXT("sha256"), Hash) || !IsSha256(Hash) ||
        !Package.ContentHash.Equals(TEXT("sha256:")+Hash,ESearchCase::CaseSensitive) ||
        !Receipt->TryGetStringField(TEXT("manifest"), Manifest) || !Manifest.Equals(Package.ManifestJson,ESearchCase::CaseSensitive) ||
        !Receipt->TryGetStringField(TEXT("path"), Path) ||
        !Receipt->TryGetStringField(TEXT("managed_root"), ManagedRoot) ||
        !Receipt->TryGetNumberField(TEXT("mount_order"), Order) ||
        !FMath::IsFinite(Order) || Order < 0. || Order > 100. ||
        Order != static_cast<int32>(Order) ||
        Package.InstallUri.IsEmpty() || FPaths::IsRelative(Package.InstallUri))
    { if (Error.IsEmpty()) Error = TEXT("Imported package metadata does not match native installation provenance."); return false; }
    const FString Requested=Normalize(Package.InstallUri);
    const bool bTransition=Receipt->HasField(TEXT("move_previous_path")) || Receipt->HasField(TEXT("move_previous_root"));
    FString PreviousPath,PreviousRoot;
    if (bTransition &&
        (!Receipt->TryGetStringField(TEXT("move_previous_path"),PreviousPath) ||
         !Receipt->TryGetStringField(TEXT("move_previous_root"),PreviousRoot) ||
         PreviousPath!=Normalize(PreviousPath) || PreviousRoot!=Normalize(PreviousRoot) ||
         !SafePath(PreviousPath,PreviousRoot,Error)))
    { if (Error.IsEmpty()) Error=TEXT("Invalid interrupted package relocation receipt."); return false; }
    if (Path!=Normalize(Path) || ManagedRoot!=Normalize(ManagedRoot) || !SafePath(Path,ManagedRoot,Error))
    { if (Error.IsEmpty()) Error=TEXT("Invalid native receipt destination."); return false; }
    if (!FPaths::IsSamePath(Requested,Path))
    {
        if (!bTransition || !FPaths::IsSamePath(Requested,PreviousPath))
        { Error=TEXT("Imported package URI does not match either native-authorized location."); return false; }
        Path=PreviousPath; ManagedRoot=PreviousRoot;
    }
    // A native-authored transitional receipt permits either durable DB outcome,
    // never an arbitrary imported path. Return the selected stable identity.
    if (bTransition)
    {
        Receipt->SetStringField(TEXT("path"),Path);
        Receipt->SetStringField(TEXT("managed_root"),ManagedRoot);
        Receipt->RemoveField(TEXT("move_previous_path"));
        Receipt->RemoveField(TEXT("move_previous_root"));
        Json=SerializeReceipt(Receipt);
    }
    if (OutRawReceipt) *OutRawReceipt=MoveTemp(RawReceipt);
    return true;
}
bool HasNativeReceipt(const FString& Root,const FOGContentPackageRecord& Package)
{
    TSharedPtr<FJsonObject> Receipt;
    FString Raw,Error;
    return ReadReceipt(Root,Package,Receipt,Raw,Error);
}
bool HasConflictingRetainedVersion(const FString& Root,const FOGContentPackageRecord& Requested)
{
    // Receipt filenames index the artifact hash as well as the version, so
    // checking only the selected World row misses later revisions retained
    // after rollback. Use the existing receipt ledger, not imported state.
    const FString Receipts=FPaths::Combine(Root,TEXT("Receipts"));
    TArray<FString> Names;
    IFileManager::Get().FindFiles(Names,*FPaths::Combine(Receipts,TEXT("*.json")),true,false);
    for (const FString& Name:Names)
    {
        const FString Filename=FPaths::Combine(Receipts,Name);
        FString Raw,Error;
        TSharedPtr<FJsonObject> Candidate;
        if (!SafePath(Filename,Root,Error) || !FFileHelper::LoadFileToString(Raw,*Filename) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Raw),Candidate) || !Candidate) continue;
        FString Id,Hash;
        double Version=0.;
        FOGContentPackageRecord Native=Requested;
        if (!Candidate->TryGetStringField(TEXT("package_id"),Id) ||
            !Id.Equals(Requested.PackageId.ToString(),ESearchCase::CaseSensitive) ||
            !Candidate->TryGetNumberField(TEXT("version"),Version) || Version!=Requested.Version ||
            !Candidate->TryGetStringField(TEXT("sha256"),Hash) || !IsSha256(Hash) ||
            !Candidate->TryGetStringField(TEXT("manifest"),Native.ManifestJson) ||
            !Candidate->TryGetStringField(TEXT("path"),Native.InstallUri)) continue;
        Native.ContentHash=TEXT("sha256:")+Hash;
        // A filename alone or unrelated/corrupt catalog entry cannot veto a
        // new install. Recheck the exact receipt and native managed path.
        if (!Native.ContentHash.Equals(Requested.ContentHash,ESearchCase::CaseSensitive) &&
            FPaths::IsSamePath(Filename,ReceiptFile(Root,Native)) &&
            UOGDefinitionLibrary::ValidateUnambiguousJson(Raw,Error) &&
            HasNativeReceipt(Root,Native)) return true;
    }
    return false;
}
FString SerializeReceipt(const TSharedPtr<FJsonObject>& Object)
{
    FString Json;
    FJsonSerializer::Serialize(Object.ToSharedRef(), TJsonWriterFactory<>::Create(&Json));
    return Json;
}
bool WriteReceipt(const FString& Filename,const FString& Json,FString& Error,bool bAllowReplace=true)
{
    IFileManager& Files = IFileManager::Get();
    const FString Folder=FPaths::GetPath(Filename);
    if ((!Files.MakeDirectory(*Folder,true) && !Files.DirectoryExists(*Folder)) || Json.IsEmpty())
    { Error = TEXT("Cannot create the native receipt directory."); return false; }
    const FString Temp = Filename + TEXT(".") + FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".tmp");
    const FTCHARToUTF8 Bytes(*Json);
    if (!SafePath(Temp,Folder,Error) || !SafePath(Filename,Folder,Error) || Files.FileExists(*Temp)) return false;
    TUniquePtr<IFileHandle> File(FPlatformFileManager::Get().GetPlatformFile().OpenWrite(*Temp));
    const bool bWritten=File && File->Write(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length()) && File->Flush(true);
    File.Reset();
    FString RoundTrip;
    if (!bWritten || !FFileHelper::LoadFileToString(RoundTrip,*Temp) || !RoundTrip.Equals(Json,ESearchCase::CaseSensitive))
    { Files.Delete(*Temp); Error=TEXT("Cannot flush and verify the native installation receipt."); return false; }
    bool bPublished=false;
#if PLATFORM_ANDROID
    // Replacement through a generic delete-then-move can lose both receipt
    // states on process death. Replace the closed, synced sibling atomically.
    if (bAllowReplace)
    {
        const FString From=Files.ConvertToAbsolutePathForExternalAppForWrite(*Temp);
        const FString To=Files.ConvertToAbsolutePathForExternalAppForWrite(*Filename);
        bPublished=!From.IsEmpty() && !To.IsEmpty() && From!=To && FPaths::GetPath(From)==FPaths::GetPath(To) &&
            std::rename(TCHAR_TO_UTF8(*From),TCHAR_TO_UTF8(*To))==0;
    }
    else
#endif
    {
        bPublished=Files.Move(*Filename,*Temp,bAllowReplace,true);
    }
    if (!bPublished)
    { Files.Delete(*Temp); Error = TEXT("Cannot publish the native installation receipt."); return false; }
    return true;
}
bool WriteReceiptIfUnchanged(const FString& Filename,const FString& ExpectedJson,const FString& NewJson,FString& Error)
{
    FString Current;
    if (!FFileHelper::LoadFileToString(Current,*Filename) || !Current.Equals(ExpectedJson,ESearchCase::CaseSensitive))
    { Error=TEXT("Native receipt changed; retain the existing recovery paths."); return false; }
    return WriteReceipt(Filename,NewJson,Error);
}
bool RequireUniqueWorldLocationClaims(IOGWorldStore& Store,const FString& ReceiptRoot,
    const FOGContentId& CandidateId,const TArray<FOGPackagedWorldRegion>& Regions,FString& Error)
{
    if (Regions.IsEmpty()) return true;
    TSet<FOGEntityId> CandidateLocations;
    for (const auto& Region:Regions) CandidateLocations.Add(Region.LocationId);
    TArray<FOGContentPackageRecord> Current;
    if (!Store.ListContentPackageRecords(Current,Error)) return false;
    for (const auto& Other:Current)
    {
        if (Other.PackageId==CandidateId || !Other.bInstalled || !Other.bValidated ||
            Other.DownloadState!=FName(TEXT("installed")) || Other.InstallUri.IsEmpty() ||
            Other.InstallUri.StartsWith(TEXT("embedded:"),ESearchCase::CaseSensitive) ||
            FPaths::GetExtension(Other.InstallUri).ToLower()!=TEXT("pak"))
            continue;
        TArray<FOGPackagedWorldRegion> ExistingRegions;
        FString Ignored;
        if (!FOGWorldRegionManifest::Parse(Other.ManifestJson,ExistingRegions,Ignored)) continue;
        const auto* Conflict=ExistingRegions.FindByPredicate([&](const auto& Region)
        { return CandidateLocations.Contains(Region.LocationId); });
        if (!Conflict) continue;
        TSharedPtr<FJsonObject> Receipt;
        FString Json;
        // An imported save's claim is a lookup hint, not an authentic veto.
        if (!ReadReceipt(ReceiptRoot,Other,Receipt,Json,Ignored)) continue;
        Error=TEXT("Canonical World location is already claimed by an authenticated package: ")+
            Conflict->LocationId.ToString();
        return false;
    }
    return true;
}
FPakPlatformFile* PakBackend()
{
    return static_cast<FPakPlatformFile*>(FPlatformFileManager::Get().FindPlatformFile(FPakPlatformFile::GetTypeName()));
}
bool IsMountedNativePakPath(const FString& Path)
{
    if (FPakPlatformFile* Backend=PakBackend())
    {
        TArray<FString> Mounted;
        Backend->GetMountedPakFilenames(Mounted);
        for (const FString& Filename:Mounted)
            if (FPaths::IsSamePath(Normalize(Filename),Path)) return true;
    }
    return false;
}

bool ReadRetainedRevisionCandidates(const FString& Root,const FOGContentPackageRecord& Package,
    const FOGContentPackageRecord* Previous,TSharedPtr<FJsonObject>& Stored,FString& Raw,
    TArray<FString>& Candidates,FString& Error)
{
    Candidates.Reset();
    const FString Filename=ReceiptFile(Root,Package);
    if (!SafePath(Filename,Root,Error) || !FFileHelper::LoadFileToString(Raw,*Filename) ||
        !UOGDefinitionLibrary::ValidateUnambiguousJson(Raw,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Raw),Stored) || !Stored)
    { if (Error.IsEmpty()) Error=TEXT("Retained native revision receipt is unavailable."); return false; }
    // A prior DB path is only a preference. Resolve/ReadReceipt must still
    // authenticate it against the native receipt before it can be used.
    if (Previous && Previous->Version==Package.Version && Previous->ContentHash.Equals(Package.ContentHash,ESearchCase::CaseSensitive) &&
        Previous->ManifestJson.Equals(Package.ManifestJson,ESearchCase::CaseSensitive))
        Candidates.Add(Previous->InstallUri);
    FString Candidate;
    if (Stored->TryGetStringField(TEXT("path"),Candidate)) Candidates.AddUnique(Candidate);
    if (Stored->TryGetStringField(TEXT("move_previous_path"),Candidate)) Candidates.AddUnique(Candidate);
    if (Candidates.IsEmpty())
    { Error=TEXT("Retained native revision receipt has no candidate paths."); return false; }
    return true;
}

bool HasMountedRetainedRevision(const FString& Root,const FOGContentId& PackageId)
{
    auto* Backend=PakBackend();
    if (!Backend) return false;
    TArray<FString> Mounted;
    Backend->GetMountedPakFilenames(Mounted);
    if (Mounted.IsEmpty()) return false;
    for (FString& Path:Mounted) Path=Normalize(Path);
    const FString Receipts=FPaths::Combine(Root,TEXT("Receipts"));
    TArray<FString> Names;
    IFileManager::Get().FindFiles(Names,*FPaths::Combine(Receipts,TEXT("*.json")),true,false);
    for (const FString& Name:Names)
    {
        const FString Filename=FPaths::Combine(Receipts,Name);
        FString Raw,Error;
        TSharedPtr<FJsonObject> Candidate;
        if (!SafePath(Filename,Root,Error) || !FFileHelper::LoadFileToString(Raw,*Filename) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Raw),Candidate) || !Candidate) continue;
        FString Id,Hash,CurrentPath,PreviousPath;
        double Version=0.;
        FOGContentPackageRecord Native;
        if (!Candidate->TryGetStringField(TEXT("package_id"),Id) ||
            !Id.Equals(PackageId.ToString(),ESearchCase::CaseSensitive) ||
            !Candidate->TryGetNumberField(TEXT("version"),Version) ||
            !FMath::IsFinite(Version) || Version<1. || Version>double(MAX_int32) ||
            Version!=static_cast<int32>(Version) ||
            !Candidate->TryGetStringField(TEXT("sha256"),Hash) || !IsSha256(Hash) ||
            !Candidate->TryGetStringField(TEXT("manifest"),Native.ManifestJson) ||
            !Candidate->TryGetStringField(TEXT("path"),CurrentPath)) continue;
        Candidate->TryGetStringField(TEXT("move_previous_path"),PreviousPath);
        Native.PackageId=PackageId;
        Native.Version=static_cast<int32>(Version);
        Native.ContentHash=TEXT("sha256:")+Hash;
        if (!FPaths::IsSamePath(Filename,ReceiptFile(Root,Native))) continue;
        for (const FString& Path:{CurrentPath,PreviousPath})
        {
            if (Path.IsEmpty()) continue;
            const FString Normalized=Normalize(Path);
            if (!Mounted.ContainsByPredicate([&](const FString& MountedPath)
                { return FPaths::IsSamePath(MountedPath,Normalized); })) continue;
            Native.InstallUri=Path;
            // Each path must independently authenticate against the existing
            // stable or transitional receipt. A filename is not authority.
            if (HasNativeReceipt(Root,Native)) return true;
        }
    }
    return false;
}

// Serialized form of the existing FOGContentPackageManifest::Dependencies.
// Native receipt binds the entire JSON, including these exact minimum versions.
// A missing declaration means no dependencies, never an imported wildcard.
struct FTrustedDependencyPin
{
    FOGContentId Id;
    int32 ExactVersion=0;
    FString ExactContentHash;
};

bool ParseTrustedDependencies(const FString& Json,const FOGContentId& PackageId,
    TArray<FOGPackageDependencyRecord>& Out,FString& Error,TArray<FTrustedDependencyPin>* Pins=nullptr)
{
    Out.Reset();
    if (Pins) Pins->Reset();
    TSharedPtr<FJsonObject> Root;
    if (!PackageId.IsValid() || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Root) || !Root)
    { Error=TEXT("Invalid trusted package dependency manifest."); return false; }
    if (!Root->HasField(TEXT("dependencies"))) return true;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Root->TryGetArrayField(TEXT("dependencies"),Rows) || !Rows)
    { Error=TEXT("Package dependencies must be an array."); return false; }
    TSet<FOGContentId> Seen;
    for (const auto& Value:*Rows)
    {
        const TSharedPtr<FJsonObject>* Row=nullptr;
        FString Id;
        double Minimum=0.;
        if (!Value || !Value->TryGetObject(Row) || !Row || !Row->IsValid() ||
            !(*Row)->TryGetStringField(TEXT("package_id"),Id) ||
            !(*Row)->TryGetNumberField(TEXT("minimum_version"),Minimum) ||
            !FMath::IsFinite(Minimum) || Minimum<1. || Minimum>MAX_int32 ||
            Minimum!=static_cast<int32>(Minimum))
        { Error=TEXT("A trusted dependency requires package_id and an exact positive minimum_version."); return false; }
        FOGPackageDependencyRecord Edge;
        Edge.PackageId=PackageId; Edge.DependencyPackageId=FOGContentId(MoveTemp(Id)); Edge.MinimumVersion=static_cast<int32>(Minimum);
        if (!Edge.DependencyPackageId.IsValid() || Edge.DependencyPackageId==PackageId || Seen.Contains(Edge.DependencyPackageId))
        { Error=TEXT("Invalid, duplicate or self-referential package dependency."); return false; }
        FTrustedDependencyPin Pin;
        Pin.Id=Edge.DependencyPackageId;
        if ((*Row)->HasField(TEXT("exact_version")))
        {
            double Exact=0.;
            if (!(*Row)->TryGetNumberField(TEXT("exact_version"),Exact) ||
                !FMath::IsFinite(Exact) || Exact<Minimum || Exact>MAX_int32 ||
                Exact!=static_cast<int32>(Exact))
            { Error=TEXT("A dependency exact_version must be an integer at least minimum_version."); return false; }
            Pin.ExactVersion=static_cast<int32>(Exact);
        }
        if ((*Row)->HasField(TEXT("exact_content_hash")))
        {
            if (!(*Row)->TryGetStringField(TEXT("exact_content_hash"),Pin.ExactContentHash) ||
                !Pin.ExactContentHash.StartsWith(TEXT("sha256:"),ESearchCase::CaseSensitive) ||
                !IsSha256(Pin.ExactContentHash.RightChop(7)))
            { Error=TEXT("A dependency exact_content_hash must identify SHA256 bytes."); return false; }
            Pin.ExactContentHash=Pin.ExactContentHash.ToLower();
        }
        if (Pins && (Pin.ExactVersion>0 || !Pin.ExactContentHash.IsEmpty())) Pins->Add(MoveTemp(Pin));
        Seen.Add(Edge.DependencyPackageId); Out.Add(MoveTemp(Edge));
    }
    return true;
}

bool VerifyTrustedDependencies(IOGWorldStore& Store,const FOGContentPackageRecord& Package,FString& Error,
    bool bRequireExactCompatibility=false)
{
    TArray<FOGPackageDependencyRecord> Expected,Actual;
    TArray<FTrustedDependencyPin> Pins;
    if (!ParseTrustedDependencies(Package.ManifestJson,Package.PackageId,Expected,Error,&Pins) ||
        !Store.ListPackageDependencies(Package.PackageId,Actual,Error)) return false;
    TMap<FOGContentId,int32> ById;
    for (const auto& Edge:Expected) ById.Add(Edge.DependencyPackageId,Edge.MinimumVersion);
    if (Actual.Num()!=Expected.Num() || Actual.ContainsByPredicate([&](const auto& Edge)
        {
            const int32* Required=ById.Find(Edge.DependencyPackageId);
            return !Required || *Required!=Edge.MinimumVersion;
        }))
    { Error=TEXT("Canonical dependency records do not match the native-approved package manifest."); return false; }
    // The full authored declaration is already authenticated by the native
    // receipt. Persisted minimum-version edges remain the graph index; exact
    // constraints need no duplicate or independently editable save authority.
    // Inactive installation/repair/export may precede dependency availability.
    if (!bRequireExactCompatibility) return true;
    for (const auto& Pin:Pins)
    {
        bool Found=false;
        FOGContentPackageRecord Dependency;
        if (!Store.TryReadContentPackageRecord(Pin.Id,Found,Dependency,Error)) return false;
        if (!Found || (Pin.ExactVersion>0 && Dependency.Version!=Pin.ExactVersion))
        { Error=TEXT("Exact dependency revision is unavailable: ")+Pin.Id.ToString(); return false; }
        if (!Pin.ExactContentHash.IsEmpty() &&
            (Dependency.InstallUri.IsEmpty() || Dependency.InstallUri.StartsWith(TEXT("embedded:"),ESearchCase::CaseSensitive) ||
             !Dependency.ContentHash.Equals(Pin.ExactContentHash,ESearchCase::CaseSensitive)))
        { Error=TEXT("Exact external dependency artifact is unavailable: ")+Pin.Id.ToString(); return false; }
        // Acquire verifies the actual native receipt and bytes of every
        // external dependency in this same closure before mounting anything.
    }
    return true;
}

// An explicit graph change is a compatibility operation, not a way to
// rewrite World identities. The old manifest and its minimum-version index
// must agree; the replacement manifest already carries the new canonical
// edges. Keep exact pins in the signed declaration, never in a parallel DB.
struct FDeliveryEdge
{
    int32 Minimum=0,Exact=0;
    FString Artifact;
};
using FDeliveryEdges=TMap<FOGContentId,FDeliveryEdge>;

bool ReadDeliveryEdges(const FString& Json,const FOGContentId& Id,FDeliveryEdges& Out,FString& Error)
{
    TArray<FOGPackageDependencyRecord> Edges;
    TArray<FTrustedDependencyPin> Pins;
    if (!ParseTrustedDependencies(Json,Id,Edges,Error,&Pins)) return false;
    for (const auto& Edge:Edges) Out.Add(Edge.DependencyPackageId,FDeliveryEdge{Edge.MinimumVersion,0,FString()});
    for (const auto& Pin:Pins)
    {
        auto* Target=Out.Find(Pin.Id);
        if (!Target) return false;
        Target->Exact=Pin.ExactVersion;
        Target->Artifact=Pin.ExactContentHash;
    }
    return true;
}

bool SameDeliveryEdges(const FDeliveryEdges& Left,const FDeliveryEdges& Right)
{
    if (Left.Num()!=Right.Num()) return false;
    for (const auto& Pair:Left)
    {
        const auto* Target=Right.Find(Pair.Key);
        if (!Target || Target->Minimum!=Pair.Value.Minimum || Target->Exact!=Pair.Value.Exact ||
            !Target->Artifact.Equals(Pair.Value.Artifact,ESearchCase::CaseSensitive)) return false;
    }
    return true;
}

bool MatchesDeliveryManifest(const FString& Json,const FString& Expected)
{
    if (!IsSha256(Expected)) return false;
    const FTCHARToUTF8 Utf8(*Json);
    auto Context=IPlatformCrypto::Get().CreateContext();
    if (!Context) return false;
    auto Hasher=Context->CreateSHA256Hasher();
    uint8 Digest[32];
    return Hasher.Init()==EPlatformCryptoResult::Success &&
        Hasher.Update(MakeArrayView<const uint8>(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length()))==EPlatformCryptoResult::Success &&
        Hasher.Finalize(MakeArrayView(Digest))==EPlatformCryptoResult::Success &&
        BytesToHex(Digest,UE_ARRAY_COUNT(Digest)).ToLower().Equals(Expected,ESearchCase::CaseSensitive);
}

bool CheckSignedDeliveryTransition(const FString& Root,bool bFound,const FOGContentPackageRecord& Previous,
    const FOGTrustedOptionalPackageInstall& Expected,FString& Error);

bool ReviewDependencyTransition(IOGWorldStore& Store,const FString& Root,bool bFound,
    const FOGContentPackageRecord& Previous,const FOGTrustedOptionalPackageInstall& Expected,
    bool bRetainedSelection,FString& Error)
{
    // Exact repairs, historical rollbacks and an initial installation do not
    // rewrite a predecessor graph. The signed update path checks predecessor
    // presence separately, before this policy is reached.
    if (!bFound || Expected.Version<=Previous.Version) return true;
    TSharedPtr<FJsonObject> Manifest;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Expected.ManifestJson),Manifest) || !Manifest)
    { Error=TEXT("Cannot read the proposed package revision."); return false; }
    const bool bDeclared=Manifest->HasField(TEXT("dependency_transition"));
    if (!bDeclared && !Expected.bAuthenticatedDelivery) return true; // Original retained or native-authored path.
    if (bDeclared && !Expected.bAuthenticatedDelivery && !bRetainedSelection)
    { Error=TEXT("A new package graph transition requires a signed delivery."); return false; }
    FDeliveryEdges Prior,Next,Declared;
    if (!ReadDeliveryEdges(Previous.ManifestJson,Expected.PackageId,Prior,Error) ||
        !ReadDeliveryEdges(Expected.ManifestJson,Expected.PackageId,Next,Error)) return false;
    if (SameDeliveryEdges(Prior,Next))
    {
        if (!bDeclared) return true;
        Error=TEXT("The graph transition does not apply to the selected revision."); return false;
    }

    const TSharedPtr<FJsonObject>* Change=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Providers=nullptr;
    FString Schema,FromArtifact,FromManifest;
    double FromVersion=0;
    FOGOptionalPackageContainer Baseline,Candidate;
    if (!bDeclared || !Manifest->TryGetObjectField(TEXT("dependency_transition"),Change) ||
        !Change || !Change->IsValid() || (*Change)->Values.Num()!=6 ||
        !(*Change)->TryGetStringField(TEXT("schema"),Schema) ||
        !Schema.Equals(TEXT("noworld.package-edges.v1"),ESearchCase::CaseSensitive) ||
        !(*Change)->HasTypedField<EJson::Number>(TEXT("from_version")) ||
        !(*Change)->TryGetNumberField(TEXT("from_version"),FromVersion) || FromVersion!=Previous.Version ||
        !(*Change)->TryGetStringField(TEXT("from_pak_sha256"),FromArtifact) || !IsSha256(FromArtifact) ||
        !Previous.ContentHash.Equals(TEXT("sha256:")+FromArtifact,ESearchCase::CaseSensitive) ||
        !(*Change)->TryGetStringField(TEXT("from_manifest_sha256"),FromManifest) ||
        !MatchesDeliveryManifest(Previous.ManifestJson,FromManifest) ||
        !(*Change)->HasTypedField<EJson::Array>(TEXT("dependencies")) ||
        !(*Change)->TryGetArrayField(TEXT("providers"),Providers) || !Providers || Providers->Num()!=Next.Num() ||
        !ReadDeliveryEdges(SerializeReceipt(*Change),Expected.PackageId,Declared,Error) ||
        !SameDeliveryEdges(Prior,Declared) || !HasNativeReceipt(Root,Previous) ||
        !VerifyTrustedDependencies(Store,Previous,Error) ||
        !ParseCookedRegistry(Previous.ManifestJson,Baseline,Error) || !Baseline.bRequireBaseClosure ||
        !ParseCookedRegistry(Expected.ManifestJson,Candidate,Error) || !Candidate.bRequireBaseClosure ||
        !Candidate.BaseRegistrySha256.Equals(Baseline.BaseRegistrySha256,ESearchCase::CaseSensitive))
    {
        if (Error.IsEmpty()) Error=TEXT("The new dependency graph needs its exact signed and retained predecessor.");
        return false;
    }
    if (Expected.bAuthenticatedDelivery &&
        (Expected.PreviousVersion!=Previous.Version ||
         !Expected.PreviousSha256.Equals(FromArtifact,ESearchCase::CaseSensitive) ||
         !Expected.PreviousManifestSha256.Equals(FromManifest,ESearchCase::CaseSensitive)))
    { Error=TEXT("The signed predecessor disagrees with the dependency transition."); return false; }

    TSet<FOGContentId> Seen;
    for (const auto& Value:*Providers)
    {
        const TSharedPtr<FJsonObject>* Row=nullptr;
        FString Id,Artifact,ManifestHash;
        double Version=0;
        if (!Value || !Value->TryGetObject(Row) || !Row || !Row->IsValid() || (*Row)->Values.Num()!=4 ||
            !(*Row)->TryGetStringField(TEXT("package_id"),Id) ||
            !(*Row)->HasTypedField<EJson::Number>(TEXT("version")) ||
            !(*Row)->TryGetNumberField(TEXT("version"),Version) ||
            !(*Row)->TryGetStringField(TEXT("pak_sha256"),Artifact) || !IsSha256(Artifact) ||
            !(*Row)->TryGetStringField(TEXT("manifest_sha256"),ManifestHash) || !IsSha256(ManifestHash))
        { Error=TEXT("Incomplete dependency transition provider."); return false; }
        const FOGContentId ProviderId(Id);
        const auto* Edge=Next.Find(ProviderId);
        bool bPresent=false;
        FOGContentPackageRecord Selected;
        FOGOptionalPackageContainer Evidence;
        if (!Edge || Seen.Contains(ProviderId) || !Store.TryReadContentPackageRecord(ProviderId,bPresent,Selected,Error) ||
            !bPresent || !Selected.bInstalled || !Selected.bValidated || Selected.DownloadState!=FName(TEXT("installed")) ||
            Version!=Selected.Version || Selected.Version<Edge->Minimum ||
            (Edge->Exact && Edge->Exact!=Selected.Version) ||
            !Selected.ContentHash.Equals(TEXT("sha256:")+Artifact,ESearchCase::CaseSensitive) ||
            (!Edge->Artifact.IsEmpty() && !Selected.ContentHash.Equals(Edge->Artifact,ESearchCase::CaseSensitive)) ||
            !MatchesDeliveryManifest(Selected.ManifestJson,ManifestHash) || !HasNativeReceipt(Root,Selected) ||
            !ParseCookedRegistry(Selected.ManifestJson,Evidence,Error) || !Evidence.bRequireBaseClosure ||
            !Evidence.BaseRegistrySha256.Equals(Candidate.BaseRegistrySha256,ESearchCase::CaseSensitive) ||
            IFileManager::Get().FileSize(*Selected.InstallUri)<=0 || !VerifyTrustedDependencies(Store,Selected,Error,true))
        {
            if (Error.IsEmpty()) Error=TEXT("Install the exact reviewed dependency revisions before changing this graph.");
            return false;
        }
        Seen.Add(ProviderId);
    }
    // This witness cannot mount a dependency or replace activation's real
    // archive/index checks. The manager validates the resulting graph and
    // commits the new minimum edges with the package row, or rolls both back.
    return true;
}

bool ParseBundlePaths(const FString& Json,TArray<FSoftObjectPath>& Out,FString& Error)
{
    Out.Reset();
    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Root) || !Root)
    { Error=TEXT("Invalid trusted package manifest."); return false; }
    if (!Root->HasField(TEXT("definition_bundles"))) return true;
    const TArray<TSharedPtr<FJsonValue>>* Paths=nullptr;
    if (!Root->TryGetArrayField(TEXT("definition_bundles"),Paths) || !Paths)
    { Error=TEXT("definition_bundles must be an array of exact cooked object paths."); return false; }
    TSet<FName> SeenPackages;
    for (const auto& Value:*Paths)
    {
        FString Name;
        if (!Value || !Value->TryGetString(Name) || !UOGDefinitionLibrary::IsOptionalBundlePath(Name))
        { Error=TEXT("Duplicate or invalid optional definition bundle path."); return false; }
        FSoftObjectPath Path(Name);
        if (!Path.IsValid() || !Path.GetSubPathString().IsEmpty() ||
            !FPackageName::IsValidLongPackageName(Path.GetLongPackageName()))
        { Error=TEXT("Invalid cooked bundle object identity."); return false; }
        const FName PackageKey(*Path.GetLongPackageName());
        if (SeenPackages.Contains(PackageKey))
        { Error=TEXT("Duplicate native object package claim in trusted definition manifest."); return false; }
        SeenPackages.Add(PackageKey); Out.Add(MoveTemp(Path));
    }
    return true;
}
bool PakOwnsAsset(const FPakFile& Pak,const FSoftObjectPath& Path,const TCHAR* Extension=TEXT(".uasset"))
{
    const FString Candidate=FPackageName::LongPackageNameToFilename(Path.GetLongPackageName(),Extension);
    FString Relative=Normalize(Candidate), Mount=Normalize(Pak.GetMountPoint());
    FPaths::NormalizeDirectoryName(Mount); Mount+=TEXT("/");
    const bool Under=FPaths::IsUnderDirectory(Relative,Mount) && FPaths::MakePathRelativeTo(Relative,*Mount);
    return Pak.Find(Candidate,nullptr)==FPakFile::EFindResult::Found ||
        (Under && Pak.Find(FPaths::Combine(Pak.GetMountPoint(),Relative),nullptr)==FPakFile::EFindResult::Found);
}
// Only game-content files belong in a content-only update. The application owns
// engine/configuration/executable files. An optional pack may supply arbitrary
// authored data under the project Content root, but may never patch base files.
bool InspectCompletePakIndex(FPakFile& Pak,FOGOptionalPackageContainer& Container,FString& Error)
{
    if (!Pak.IsValid() || (!Pak.HasFilenames() && Pak.GetNumFiles()!=0))
    { Error=TEXT("Optional content requires a complete named pak index; pruned or invalid indexes cannot prove ownership."); return false; }
    FString ContentRoot=Normalize(FPaths::ProjectContentDir());
    if (ContentRoot.IsEmpty())
    { Error=TEXT("Cannot establish the project Content root."); return false; }
    FPaths::NormalizeDirectoryName(ContentRoot);
    ContentRoot+=TEXT("/");
    const FString Mount=Normalize(Pak.GetMountPoint());
    if (Mount.IsEmpty())
    { Error=TEXT("Optional pak has an invalid native mount point."); return false; }
    TArray<FString> Files;
    TSet<FString> FileKeys;
    TSet<FName> PackageHeaders,SidecarPackages;
    int32 CookedRegistryClaims=0;
    {
        FPakFile::FScopedPakDirectoryIndexAccess Access(Pak);
        for (FPakFile::FFilenameIterator It(Pak,true); It; ++It)
        {
            const FString Relative=It.Filename();
            if (Relative.IsEmpty() || !FPaths::IsRelative(Relative) || It.Info().IsDeleteRecord())
            { Error=TEXT("Optional content contains an invalid relative filename or patch deletion record."); return false; }
            // Validate relative path segments before collapsing them. A mount may
            // use UE's standard ../../.. prefix; entries themselves cannot escape it.
            FString Clean=Relative; FPaths::NormalizeFilename(Clean);
            TArray<FString> Parts; Clean.ParseIntoArray(Parts,TEXT("/"),false);
            if (Parts.Contains(TEXT("..")) || Parts.Contains(TEXT(".")) || Parts.Contains(TEXT("")) || Clean.Contains(TEXT(":")))
            { Error=TEXT("Optional content contains an unsafe index path: ")+Relative; return false; }
            const FString Full=Normalize(FPaths::Combine(Mount,Clean));
            if (Full.IsEmpty() || !FPaths::IsUnderDirectory(Full,ContentRoot))
            { Error=TEXT("Content-only pak attempts to address a non-project-content file: ")+Relative; return false; }
            FString ContentRelative=Full;
            if (!FPaths::MakePathRelativeTo(ContentRelative,*ContentRoot) || ContentRelative.IsEmpty() ||
                !FPaths::IsRelative(ContentRelative))
            { Error=TEXT("Cannot resolve optional file inside project Content: ")+Full; return false; }
            // Do not admit native-code/engine or nested-container modifications
            // through the content path. Ordinary non-package authored data is allowed.
            const FString Ext=FPaths::GetExtension(ContentRelative).ToLower();
            if (Ext==TEXT("pak") || Ext==TEXT("utoc") || Ext==TEXT("ucas") ||
                Ext==TEXT("dll") || Ext==TEXT("so") || Ext==TEXT("exe") || Ext==TEXT("apk"))
            { Error=TEXT("Optional content cannot embed application or container binaries: ")+ContentRelative; return false; }
            const FString FileKey=Full.ToLower();
            if (FileKeys.Contains(FileKey))
            { Error=TEXT("Duplicate or case-aliased file in optional pak: ")+Full; return false; }
            FileKeys.Add(FileKey); Files.Add(Full);
            if (!Container.CookedRegistryFile.IsEmpty() &&
                ContentRelative.EndsWith(TEXT(".assetregistry.bin"),ESearchCase::IgnoreCase))
            {
                if (!Full.Equals(Container.CookedRegistryFile,ESearchCase::CaseSensitive))
                { Error=TEXT("Optional pak indexes an unclaimed or case-aliased cooked registry."); return false; }
                ++CookedRegistryClaims;
            }
            const bool bHeader=Ext==TEXT("uasset") || Ext==TEXT("umap");
            const bool bSidecar=Ext==TEXT("uexp") || Ext==TEXT("ubulk") || Ext==TEXT("uptnl");
            if (!bHeader && !bSidecar) continue;
            FString Stem=ContentRelative.LeftChop(Ext.Len()+1);
            if (Ext==TEXT("ubulk") && Stem.EndsWith(TEXT(".m"))) Stem.LeftChopInline(2);
            const FString LongName=TEXT("/Game/")+Stem;
            if (!FPackageName::IsValidLongPackageName(LongName))
            { Error=TEXT("Optional file has no valid native package identity: ")+ContentRelative; return false; }
            const FName Key(*LongName);
            if (bHeader)
            {
                if (PackageHeaders.Contains(Key))
                { Error=TEXT("Two package headers claim one native object package: ")+LongName; return false; }
                PackageHeaders.Add(Key);
            }
            else SidecarPackages.Add(Key);
        }
    }
    if (Files.Num()!=Pak.GetNumFiles())
    { Error=TEXT("Incomplete native pak filename enumeration."); return false; }
    for (const auto& Key:SidecarPackages)
        if (!PackageHeaders.Contains(Key))
        { Error=TEXT("Optional pak contains a native sidecar without its own package header: ")+Key.ToString(); return false; }
    for (const auto& Key:Container.ClaimedObjectPackages)
        if (!PackageHeaders.Contains(Key))
        { Error=TEXT("Manifest native package is absent from the complete pak index: ")+Key.ToString(); return false; }
    Container.ClaimedObjectPackages=PackageHeaders.Array();
    Container.ClaimedObjectPackages.Sort(FNameLexicalLess());
    Files.Sort();
    Container.ClaimedFiles=MoveTemp(Files);
    if (!Container.CookedRegistryFile.IsEmpty() && !Container.ClaimedFiles.ContainsByPredicate([&](const FString& Path)
        { return Path.Equals(Container.CookedRegistryFile,ESearchCase::CaseSensitive); }))
    { Error=TEXT("The exact manifest cooked registry is absent from its own verified Pak index."); return false; }
    if (!Container.CookedRegistryFile.IsEmpty() && CookedRegistryClaims!=1)
    { Error=TEXT("The exact declared cooked registry must be the sole registry indexed by the optional pak."); return false; }
    return true;
}
bool MatchesVerifiedMountedIndex(FPakFile& Pak,const FOGOptionalPackageContainer& Verified,FString& Error)
{
    // The engine reopens the container to mount it. Do not retain ownership
    // claims from the separately verified disk Pak unless the exact engine
    // object exposes the same complete, unpruned project Content index.
    FOGOptionalPackageContainer Mounted;
    Mounted.CookedRegistryFile=Verified.CookedRegistryFile;
    if (!InspectCompletePakIndex(Pak,Mounted,Error)) return false;
    if (Mounted.ClaimedObjectPackages!=Verified.ClaimedObjectPackages ||
        Mounted.ClaimedFiles.Num()!=Verified.ClaimedFiles.Num())
    { Error=TEXT("Mounted optional pak does not have the verified complete index."); return false; }
    for (int32 Index=0;Index<Mounted.ClaimedFiles.Num();++Index)
        if (!Mounted.ClaimedFiles[Index].Equals(Verified.ClaimedFiles[Index],ESearchCase::CaseSensitive))
        { Error=TEXT("Mounted optional pak file index differs from its verified bytes."); return false; }
    return true;
}
bool HasIoStoreCompanion(const FString& Pak)
{
    const FString Stem = FPaths::ChangeExtension(Pak, TEXT(""));
    return IFileManager::Get().FileExists(*(Stem + TEXT(".utoc"))) ||
        IFileManager::Get().FileExists(*(Stem + TEXT(".ucas")));
}
}

struct FOGLocallyInstalledPackageProvider::FResidency
{
    FString Filename;
    TRefCountPtr<FPakFile> Pak;
    // Snapshot the complete verified native package index at physical mount.
    // Ownership is a package identity, not a reconstructed filesystem path.
    TSet<FName> ClaimedObjectPackages;
    TSet<FString> ClaimedFiles;
    // Set only after this exact resident snapshot's real registry has passed.
    bool bCookedReferencesVerified=false;
    bool bBaseClosureVerified=false;
};

FString FOGLocallyInstalledPackageProvider::DefaultRoot()
{
    return Normalize(FPaths::Combine(FPaths::ProjectPersistentDownloadDir(), TEXT("OfflineGameOptionalPackages")));
}
FOGLocallyInstalledPackageProvider::FOGLocallyInstalledPackageProvider(const FString& InRoot)
    : Root(InRoot.IsEmpty() ? DefaultRoot() : Normalize(InRoot)) {}

namespace
{
bool HashArchiveSha256(FArchive& Reader,FString& Hash,FString& Error,TFunctionRef<bool()> ShouldCancel)
{
    Hash.Reset();
    auto Context = IPlatformCrypto::Get().CreateContext();
    if (!Context) { Error = TEXT("Platform SHA256 verification is unavailable."); return false; }
    auto Hasher = Context->CreateSHA256Hasher();
    if (Hasher.Init() != EPlatformCryptoResult::Success)
    { Error = TEXT("Cannot initialize optional artifact SHA256."); return false; }
    TArray<uint8> Buffer;
    Buffer.SetNumUninitialized(64 * 1024);
    int64 Remaining = Reader.TotalSize();
    while (Remaining > 0)
    {
        if (ShouldCancel()) { Error=TEXT("File verification was interrupted."); return false; }
        const int32 Count = static_cast<int32>(FMath::Min<int64>(Remaining, Buffer.Num()));
        Reader.Serialize(Buffer.GetData(), Count);
        if (Reader.IsError() || Hasher.Update(MakeArrayView<const uint8>(Buffer.GetData(), Count)) != EPlatformCryptoResult::Success)
        { Error = TEXT("Cannot hash all optional artifact bytes."); return false; }
        Remaining -= Count;
    }
    uint8 Digest[32];
    if (Reader.IsError() || Hasher.Finalize(MakeArrayView(Digest)) != EPlatformCryptoResult::Success)
    { Error = TEXT("Cannot finalize optional artifact SHA256."); return false; }
    Hash = BytesToHex(Digest, UE_ARRAY_COUNT(Digest)).ToLower();
    return true;
}


bool LoadVerifiedCookedRegistry(const FString& Filename,const FString& ExpectedSha256,
    const FAssetRegistryLoadOptions& Options,FAssetRegistryState& State,FString& Error)
{
    if (!IsSha256(ExpectedSha256))
    { Error=TEXT("Cooked registry requires a trusted SHA256."); return false; }
    // Read once. File-path hash/parse/hash sequences do not prove which
    // mutable registry bytes actually determined dependency ownership.
    TArray64<uint8> RegistryBytes;
    {
        TUniquePtr<FArchive> RegistryFile(IFileManager::Get().CreateFileReader(*Filename));
        if (!RegistryFile || RegistryFile->TotalSize()<=0)
        { Error=TEXT("Cannot read the supplied cooked registry."); return false; }
        RegistryBytes.SetNumUninitialized(RegistryFile->TotalSize());
        RegistryFile->Serialize(RegistryBytes.GetData(),RegistryBytes.Num());
        if (RegistryFile->IsError())
        { Error=TEXT("Cannot read all cooked registry bytes."); return false; }
    }
    FMemoryReaderView Snapshot(MakeArrayView(RegistryBytes),true);
    FString Hash;
    if (!HashArchiveSha256(Snapshot,Hash,Error,[]{ return false; }) || !Hash.Equals(ExpectedSha256,ESearchCase::IgnoreCase))
    { if (Error.IsEmpty()) Error=TEXT("Cooked registry bytes do not match the trusted digest."); return false; }
    Snapshot.Seek(0);
    if (!State.Load(Snapshot,Options,nullptr) || Snapshot.IsError())
    { Error=TEXT("Matching Unreal runtime could not read the supplied cooked registry."); return false; }
    return true;
}
}

bool FOGLocallyInstalledPackageProvider::HashFileSha256(const FString& Filename, FString& Hash, FString& Error)
{
    return HashFileSha256Cancellable(Filename,Hash,Error,[]{ return false; });
}

bool FOGLocallyInstalledPackageProvider::HashFileSha256Cancellable(const FString& Filename,FString& Hash,
    FString& Error,TFunctionRef<bool()> ShouldCancel)
{
    Hash.Reset();
    if (ShouldCancel()) { Error=TEXT("File verification was interrupted."); return false; }
    TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Filename));
    if (!Reader || Reader->TotalSize() < 0)
    { Error = TEXT("Cannot read optional artifact bytes."); return false; }
    return HashArchiveSha256(*Reader,Hash,Error,ShouldCancel);
}

namespace
{
FString BaseCookedRegistryPath()
{
    return Normalize(FPaths::ProjectDir()/TEXT("AssetRegistry.bin"));
}

bool VerifyDeclaredCookedCompatibility(const FOGOptionalPackageContainer& Evidence,FString& Error)
{
    if (Evidence.CookedRegistryFile.IsEmpty()) return true; // No new requirement for legacy receipts.
    const FString BasePath=BaseCookedRegistryPath();
    FString Actual;
    if (BasePath.IsEmpty() || !FOGLocallyInstalledPackageProvider::HashFileSha256(BasePath,Actual,Error) ||
        !Actual.Equals(Evidence.BaseRegistrySha256,ESearchCase::CaseSensitive))
    {
        if (Error.IsEmpty()) Error=TEXT("This native package revision does not target the installed application's cooked registry.");
        return false;
    }
    return true;
}

bool IsKnownCompiledPackage(const FString& Path,FString& Error)
{
    // A package must not cause module loading to satisfy a content reference.
    // Only the installed application's already registered native ABI is legal.
    if (FindPackage(nullptr,*Path)) return true;
    Error=TEXT("The required native package is not registered by this application: ")+Path;
    return false;
}

bool AppendVerifiedGameEdges(FAssetRegistryState& Registry,FName Source,
    TArray<FOGCookedNativeReference>& Out,FString& Error)
{
    if (Source.IsNone() || !Registry.GetAssetPackageData(Source))
    { Error=TEXT("Cooked registry lacks exact indexed package data: ")+Source.ToString(); return false; }
    TArray<FAssetDependency> Dependencies;
    if (!Registry.GetDependencies(FAssetIdentifier(Source),Dependencies,
        UE::AssetRegistry::EDependencyCategory::Package,UE::AssetRegistry::FDependencyQuery()))
    { Error=TEXT("Cooked registry lacks a dependency node for indexed package: ")+Source.ToString(); return false; }
    for (const auto& Edge:Dependencies)
    {
        const auto Properties=static_cast<uint8>(Edge.Properties);
        if (!(Properties & static_cast<uint8>(UE::AssetRegistry::EDependencyProperty::Game))) continue;
        if (!Edge.AssetId.IsPackage() || Edge.AssetId.PackageName.IsNone() ||
            !FPackageName::IsValidLongPackageName(Edge.AssetId.PackageName.ToString(),true))
        { Error=TEXT("Cooked registry contains an invalid game package edge."); return false; }
        FOGCookedNativeReference Ref;
        Ref.Source=Source; Ref.Target=Edge.AssetId.PackageName;
        Ref.bHard=(Properties & static_cast<uint8>(UE::AssetRegistry::EDependencyProperty::Hard))!=0;
        Out.Add(Ref);
    }
    return true;
}

bool VerifyBaseGameClosure(FAssetRegistryState& Registry,const TSet<FName>& Seeds,
    const TSet<FName>& Optional,FString& Error)
{
    // A shipped package can never depend back on a later optional mount,
    // even if that mount happens to be present in today's gameplay session.
    // Follow every runtime hard and soft edge, once per node, including
    // shared engine/plugin packages. A missing node is not an empty node.
    TSet<FName> Seen=Seeds;
    TArray<FName> Open=Seeds.Array();
    TArray<FOGCookedNativeReference> Edges;
    while (!Open.IsEmpty())
    {
        const FName Source=Open.Pop(EAllowShrinking::No);
        const FString Path=Source.ToString();
        if (Path.StartsWith(TEXT("/Script/"),ESearchCase::IgnoreCase))
        {
            if (!IsKnownCompiledPackage(Path,Error)) return false;
            continue;
        }
        if (Optional.Contains(Source) || UOGDefinitionLibrary::IsOptionalBundlePath(Path) ||
            !FPackageName::DoesPackageExist(Path))
        { Error=TEXT("The installed base cannot supply its exact transitive dependency: ")+Path; return false; }
        Edges.Reset();
        if (!AppendVerifiedGameEdges(Registry,Source,Edges,Error)) return false;
        for (const auto& Edge:Edges)
        {
            if (Seen.Contains(Edge.Target)) continue;
            Seen.Add(Edge.Target);
            Open.Add(Edge.Target);
        }
    }
    return true;
}
}

bool FOGLocallyInstalledPackageProvider::ReadCookedNativeReferences(const FString& Filename,
    const FString& ExpectedSha256,const TArray<FName>& Owned,TArray<FOGCookedNativeReference>& Out,FString& Error)
{
    Out.Reset(); Error.Reset();
    FAssetRegistryState State;
    FAssetRegistryLoadOptions Options;
    Options.bLoadDependencies=true; Options.bLoadPackageData=true;
    if (!LoadVerifiedCookedRegistry(Filename,ExpectedSha256,Options,State,Error)) return false;
    TArray<FOGCookedNativeReference> Candidate;
    TSet<FName> Visited;
    for (const FName Source:Owned)
    {
        if (Visited.Contains(Source))
        { Error=TEXT("Cooked registry repeats an indexed package: ")+Source.ToString(); return false; }
        Visited.Add(Source);
        if (!AppendVerifiedGameEdges(State,Source,Candidate,Error)) return false;
    }
    Candidate.Sort([](const auto& A,const auto& B)
    {
        if (A.Source!=B.Source) return FNameLexicalLess()(A.Source,B.Source);
        if (A.Target!=B.Target) return FNameLexicalLess()(A.Target,B.Target);
        return A.bHard && !B.bHard;
    });
    Out=MoveTemp(Candidate); return true;
}

bool FOGLocallyInstalledPackageProvider::Resolve(const FOGContentPackageRecord& Package,
    FOGOptionalPackageContainer& Container, FString& Error)
{
    if (FPaths::GetExtension(Package.InstallUri).ToLower() != TEXT("pak"))
    { Error = TEXT("External optional content supports .pak only; IoStore .utoc/.ucas is unsupported."); return false; }
    TSharedPtr<FJsonObject> Receipt;
    FString Json;
    if (!ReadReceipt(Root, Package, Receipt, Json, Error) ||
        !UOGDefinitionLibrary::ValidateUnambiguousJson(Package.ManifestJson,Error)) return false;
    TArray<FSoftObjectPath> Bundles;
    TArray<FOGPackagedWorldRegion> Regions;
    if (!ParseBundlePaths(Package.ManifestJson,Bundles,Error) ||
        !FOGWorldRegionManifest::Parse(Package.ManifestJson,Regions,Error,&Container.DirectorFirstReleaseContentId) ||
        !ParseCookedRegistry(Package.ManifestJson,Container,Error)) return false;
    Container.ClaimedObjectPackages.Reset();
    Container.ClaimedFiles.Reset();
    const auto Claim=[&](const FSoftObjectPath& Path)
    {
        const FName Key(*Path.GetLongPackageName());
        if (Container.ClaimedObjectPackages.Contains(Key)) return false;
        Container.ClaimedObjectPackages.Add(Key); return true;
    };
    for (const auto& Path:Bundles) if (!Claim(Path))
    { Error=TEXT("Duplicate native object package claim in trusted definition manifest."); return false; }
    for (const auto& Region:Regions)
        Container.ClaimedObjectPackages.AddUnique(FName(*Region.Level.GetLongPackageName()));
    Container.ClaimedObjectPackages.Sort(FNameLexicalLess());
    Container.Filename = Receipt->GetStringField(TEXT("path"));
    Container.Format = FName(TEXT("pak"));
    Container.MountOrder = Receipt->GetIntegerField(TEXT("mount_order"));
    Container.VerificationIdentity = Package.PackageId.ToString() + TEXT("|") +
        FString::FromInt(Package.Version) + TEXT("|") + Package.ContentHash + TEXT("|") + Json;
    return true;
}
bool FOGLocallyInstalledPackageProvider::HashSelectedStorage(const FOGContentPackageRecord& Record,
    const FString& Filename,FString& Hash,FString& Error)
{
#if PLATFORM_ANDROID
    // This scope exists only during the foreground storage publication
    // or its independent, post-commit retirement. Never fall back on a
    // stale operation and never expose its result to a general hash call.
    if (const auto* Move=FOGAndroidStorageMove::Current())
        return Move->ReadDigest(Record,Filename,Hash,Error);
    if (auto* Foreground=FOGAndroidPackageAccess::Current())
        return Foreground->ReadDigest(Record,Filename,Hash,Error);
#endif
    return HashFileSha256(Filename,Hash,Error);
}

bool FOGLocallyInstalledPackageProvider::Verify(const FOGContentPackageRecord& Package,
    FOGOptionalPackageContainer& Container, FString& Error)
{
    FOGOptionalPackageContainer Resolved;
    if (!Resolve(Package, Resolved, Error) || !Resolved.VerificationIdentity.Equals(Container.VerificationIdentity,ESearchCase::CaseSensitive) ||
        !FPaths::IsSamePath(Resolved.Filename, Container.Filename) ||
        Resolved.Format!=Container.Format || Resolved.MountOrder!=Container.MountOrder)
    { if (Error.IsEmpty()) Error = TEXT("Installation provenance changed during optional acquisition."); return false; }
    if (HasIoStoreCompanion(Container.Filename))
    { Error = TEXT("IoStore companions are unsupported by the optional pak host."); return false; }
    FString Hash;
    if (!HashSelectedStorage(Package,Container.Filename,Hash,Error)) return false;
    if (Package.ContentHash != TEXT("sha256:") + Hash)
    { Error = TEXT("Optional artifact bytes no longer match the trusted installation SHA256."); return false; }
    TRefCountPtr<FPakFile> Pak = new FPakFile(&FPlatformFileManager::Get().GetPlatformFile(), *Container.Filename, false);
    if (!Pak->IsValid())
    { Error = TEXT("Verified optional artifact is not a valid indexed pak."); return false; }
    TArray<FSoftObjectPath> Paths;
    if (!ParseBundlePaths(Package.ManifestJson,Paths,Error)) return false;
    for (const auto& Path:Paths)
        if (!PakOwnsAsset(*Pak,Path))
        { Error=TEXT("Declared definition bundle is not in the verified pak: ")+Path.ToString(); return false; }
    TArray<FOGPackagedWorldRegion> Regions;
    if (!FOGWorldRegionManifest::Parse(Package.ManifestJson,Regions,Error)) return false;
    for (const auto& Region:Regions)
        if (!PakOwnsAsset(*Pak,Region.Level,TEXT(".umap")))
        { Error=TEXT("Declared World map is not in the verified pak: ")+Region.Level.ToString(); return false; }
    // Claims are derived anew from the trusted manifest and actual bytes, not
    // from a caller's cached or imported enumeration.
    Container.ClaimedObjectPackages=Resolved.ClaimedObjectPackages;
    Container.CookedRegistryFile=Resolved.CookedRegistryFile;
    Container.CookedRegistrySha256=Resolved.CookedRegistrySha256;
    Container.BaseRegistrySha256=Resolved.BaseRegistrySha256;
    Container.bRequireBaseClosure=Resolved.bRequireBaseClosure;
    Container.ClaimedFiles.Reset();
    if (!InspectCompletePakIndex(*Pak,Container,Error)) return false;
    VerifiedPaths.FindOrAdd(Package.PackageId).Add(Container.Filename);
    return true;
}
bool FOGLocallyInstalledPackageProvider::CanTakeOwnership(const FOGOptionalPackageContainer& Container, FString& Error) const
{
    FPakPlatformFile* Backend = PakBackend();
    if (!Backend) { Error = TEXT("Engine pak platform file is unavailable."); return false; }
    for (const FName Key:Container.ClaimedObjectPackages)
        if (FPackageName::DoesPackageExist(Key.ToString()) || FindPackage(nullptr,*Key.ToString()))
        { Error=TEXT("Optional content cannot shadow a resident or base native package: ")+Key.ToString(); return false; }
    // This includes loose data and sidecars, not just package headers. The
    // platform file covers already mounted base/foreign paks and loose storage.
    for (const FString& Path:Container.ClaimedFiles)
        if (Backend->FileExists(*Path) || IFileManager::Get().FileExists(*Path))
        { Error=TEXT("Optional content cannot shadow an existing native file: ")+Path; return false; }
    TArray<FString> Mounted;
    Backend->GetMountedPakFilenames(Mounted);
    for (const FString& Filename : Mounted)
        if (FPaths::IsSamePath(Normalize(Filename), Container.Filename))
        { Error = TEXT("Optional host cannot take ownership of an engine-startup or separately mounted pak."); return false; }
    return true;
}
bool FOGLocallyInstalledPackageProvider::CanUnload(const FOGContentId& Id, FString& Error) const
{
    const TSharedPtr<FResidency>* Entry = Residency.Find(Id);
    if (!Entry) return true; // Embedded/base packages have no physical container.
    if (IsAsyncLoading() || IsGarbageCollecting() || IStreamingManager::Get().GetNumWantingResources() > 0)
    { Error = TEXT("Wait for asynchronous loading, streaming and garbage collection before optional unmount."); return false; }
    const FPakFile* Pak = (*Entry)->Pak.GetReference();
    if (!Pak) { Error = TEXT("Cannot prove optional unload safety without its actual engine pak."); return false; }
    // Consumer ownership is enforced by the host's explicit leases. At this point there are no
    // host leases, async loads, streaming work or GC in flight; loaded package objects are checked
    // below, and the engine unmount operation remains the final physical-residency authority.
    for (TObjectIterator<UObject> It; It; ++It)
    {
        const UPackage* Package = It->GetOutermost();
        if (!Package || !FPackageName::IsValidLongPackageName(Package->GetName())) continue;
        if ((*Entry)->ClaimedObjectPackages.Contains(FName(*Package->GetName())))
        { Error = TEXT("Loaded UObject/package still refers to optional pak content: ") + Package->GetName(); return false; }
        // Retain the native backend check for additional filename aliases.
        const FString Base = FPackageName::LongPackageNameToFilename(Package->GetName());
        for (const TCHAR* Extension : { TEXT(".uasset"), TEXT(".umap"), TEXT(".uexp"), TEXT(".ubulk") })
        {
            const FString Candidate = Base + Extension;
            FString Relative = Normalize(Candidate);
            FString FullMount = Normalize(Pak->GetMountPoint());
            FPaths::NormalizeDirectoryName(FullMount);
            FullMount += TEXT("/");
            const bool UnderMount = FPaths::IsUnderDirectory(Relative, FullMount) &&
                FPaths::MakePathRelativeTo(Relative, *FullMount);
            if (Pak->Find(Candidate, nullptr) == FPakFile::EFindResult::Found ||
                (UnderMount && Pak->Find(FPaths::Combine(Pak->GetMountPoint(), Relative), nullptr) == FPakFile::EFindResult::Found))
            { Error = TEXT("Loaded UObject/package still refers to optional pak content: ") + Package->GetName(); return false; }
        }
    }
    return true;
}
bool FOGLocallyInstalledPackageProvider::ResolveVerifiedInstalledFile(IOGWorldStore& Store,
    const FOGContentPackageRecord& Package,FString& OutPath,FString& Error)
{
    OutPath.Reset(); Error.Reset();
    if (!IsInGameThread() || !Store.IsOpen() || !Package.bInstalled || !Package.bValidated ||
        Package.DownloadState!=FName(TEXT("installed")))
    { Error=TEXT("A ready, installed and validated native package is required."); return false; }
    bool bFound=false;
    FOGContentPackageRecord Current;
    if (!Store.TryReadContentPackageRecord(Package.PackageId,bFound,Current,Error)) return false;
    if (!bFound || !Current.bInstalled || !Current.bValidated ||
        Current.DownloadState!=FName(TEXT("installed")) || Current.Version!=Package.Version ||
        !Current.ContentHash.Equals(Package.ContentHash,ESearchCase::CaseSensitive) || !Current.ManifestJson.Equals(Package.ManifestJson,ESearchCase::CaseSensitive) ||
        !Current.InstallUri.Equals(Package.InstallUri,ESearchCase::CaseSensitive))
    { Error=TEXT("Verified package file management requires the current canonical installation."); return false; }
    FOGOptionalPackageContainer Container;
    if (!VerifyTrustedDependencies(Store,Package,Error) ||
        !Resolve(Package,Container,Error) || !Verify(Package,Container,Error)) return false;
    OutPath=Container.Filename;
    return true;
}

FOGOptionalPackageHostCallbacks FOGLocallyInstalledPackageProvider::MakeCallbacks(IOGWorldStore& Store)
{
    FOGOptionalPackageHostCallbacks Result;
    // This classification grants no mount authority: only already engine/cooked embedded assets resolve.
    Result.UsesContainer = [](const FOGContentPackageRecord& Package)
    { return !Package.InstallUri.IsEmpty() && !Package.InstallUri.StartsWith(TEXT("embedded:"), ESearchCase::CaseSensitive); };
    Result.ResolveContainer = [this](const auto& P, auto& C, auto& E) { return Resolve(P, C, E); };
    Result.HasReceiptAuthoredFirstReleaseBinding=[this](const FOGContentPackageRecord& Record)
    {
        if (Record.Version<=0 || !Record.ContentHash.StartsWith(TEXT("sha256:"),ESearchCase::CaseSensitive) ||
            !IsSha256(Record.ContentHash.RightChop(7))) return false;
        FString Raw,Error;
        const FString Filename=ReceiptFile(Root,Record);
        TSharedPtr<FJsonObject> Candidate;
        if (!SafePath(Filename,Root,Error) || !FFileHelper::LoadFileToString(Raw,*Filename) ||
            !UOGDefinitionLibrary::ValidateUnambiguousJson(Raw,Error) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Raw),Candidate) || !Candidate) return false;
        // Never return the private manifest. Only the exact managed receipt,
        // checked again against package ID/version/hash and its own path, can
        // veto disclosure. This is not authorization to discover or mount.
        FOGContentPackageRecord Native=Record;
        TSharedPtr<FJsonObject> Authenticated,Manifest;
        if (!Candidate->TryGetStringField(TEXT("manifest"),Native.ManifestJson) ||
            !Candidate->TryGetStringField(TEXT("path"),Native.InstallUri) ||
            !ReadReceipt(Root,Native,Authenticated,Raw,Error) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Native.ManifestJson),Manifest) || !Manifest)
            return false;
        return Manifest->HasField(TEXT("director_first_release_content_id"));
    };
    Result.VerifyArtifact = [this,&Store](const auto& P, auto& C, auto& E)
    { return VerifyTrustedDependencies(Store,P,E,true) && Verify(P,C,E); };
    Result.CanTakeOwnership = [this](const auto& C, auto& E) { return CanTakeOwnership(C, E); };
    Result.CanUnload = [this](const auto& Id, auto& E) { return CanUnload(Id, E); };
    Result.DidMount = [this](const FOGContentId& Id, const FOGOptionalPackageContainer& Container, IPakFile* Pak)
    {
        auto Entry = MakeShared<FResidency>();
        Entry->Filename = Container.Filename;
        Entry->Pak = static_cast<FPakFile*>(Pak);
        for (const FName Key:Container.ClaimedObjectPackages) Entry->ClaimedObjectPackages.Add(Key);
        for (const auto& File:Container.ClaimedFiles) Entry->ClaimedFiles.Add(File.ToLower());
        Residency.Add(Id, MoveTemp(Entry));
    };
    Result.DidUnmount = [this](const FOGContentId& Id) { Residency.Remove(Id); };
    Result.StillPhysicallyMounted=[this](const FOGContentId& Id,const FString& Filename)
    {
        const auto* Existing=Residency.Find(Id);
        return Existing && (*Existing)->Pak && FPaths::IsSamePath((*Existing)->Filename,Filename) &&
            IsMountedNativePakPath(Filename);
    };
    Result.ConfirmsPhysicalMountAbsent=[this](const FOGContentId& Id,const FString& Filename)
    {
        const auto* Existing=Residency.Find(Id);
        auto* Backend=PakBackend();
        if (!Existing || !(*Existing)->Pak || !Backend || !FPaths::IsSamePath((*Existing)->Filename,Filename))
            return false;
        TArray<FString> Mounted;
        Backend->GetMountedPakFilenames(Mounted);
        return !Mounted.ContainsByPredicate([&](const FString& Path)
            { return FPaths::IsSamePath(Normalize(Path),Filename); });
    };
    Result.ValidateAssetAccess=[this](const TArray<FOGContentId>& Allowed,const FSoftObjectPath& Path,FString& Error)
    {
        if (!Path.IsValid() || !FPackageName::IsValidLongPackageName(Path.GetLongPackageName()))
        { Error=TEXT("Invalid native asset path."); return false; }
        const FName Key(*Path.GetLongPackageName());
        FOGContentId Owner;
        for (const auto& Pair:Residency)
        {
            if (!Pair.Value->Pak)
            { Error=TEXT("Cannot establish native asset ownership without mounted pak identity."); return false; }
            // InspectCompletePakIndex already derived every owned object
            // package from the exact verified container. Do not permit a
            // failed filename reconstruction to fall through as a base asset.
            if (!Pair.Value->ClaimedObjectPackages.Contains(Key)) continue;
            if (Owner.IsValid())
            { Error=TEXT("Ambiguous native asset ownership between mounted packages: ")+Path.ToString(); return false; }
            Owner=Pair.Key;
        }
        if (Owner.IsValid())
        {
            if (Allowed.Contains(Owner)) return true;
            Error=TEXT("Native asset owner is outside the verified dependency closure: ")+Path.ToString(); return false;
        }
        // Non-package paths may resolve ordinary shared/base assets. An optional
        // namespace cannot fall back to loose or unrelated native content.
        if (UOGDefinitionLibrary::IsOptionalBundlePath(Path.GetLongPackageName()))
        { Error=TEXT("No verified mounted package owns the optional native asset: ")+Path.ToString(); return false; }
        return true;
    };
    Result.ValidateContentFileAccess=[this](const TArray<FOGContentId>& Allowed,const FString& Path,
        bool bRequireOwned,FString& Error)
    {
        const FString Full=Normalize(Path),RootPath=Normalize(FPaths::ProjectContentDir());
        if (Full.IsEmpty() || RootPath.IsEmpty() || !FPaths::IsUnderDirectory(Full,RootPath))
        { Error=TEXT("Authored content file must remain inside project Content."); return false; }
        const FString Key=Full.ToLower();
        FOGContentId Owner;
        for (const auto& Pair:Residency)
        {
            if (!Pair.Value->Pak)
            { Error=TEXT("Cannot establish file ownership without mounted pak identity."); return false; }
            if (!Pair.Value->ClaimedFiles.Contains(Key)) continue;
            if (Owner.IsValid()) { Error=TEXT("Ambiguous native file ownership: ")+Full; return false; }
            Owner=Pair.Key;
        }
        if (Owner.IsValid())
        {
            if (Allowed.Contains(Owner)) return true;
            Error=TEXT("Content file owner is outside the verified dependency closure: ")+Full; return false;
        }
        if (bRequireOwned)
        { Error=TEXT("External source declaration has no verified mounted file: ")+Full; return false; }
        return true;
    };
    Result.AdmitContent=[this,&Store,Validate=Result.ValidateAssetAccess,ValidateFile=Result.ValidateContentFileAccess](const FOGContentPackageRecord& Record,const FOGOptionalPackageContainer& Container,
        const TArray<FOGContentId>& Allowed,FString& Error)
    {
        TArray<FSoftObjectPath> Paths;
        if (!ParseBundlePaths(Record.ManifestJson,Paths,Error)) return false;
        const auto* Entry=Residency.Find(Record.PackageId);
        if (!Entry || !(*Entry)->Pak || !FPaths::IsSamePath((*Entry)->Filename,Container.Filename))
        { Error=TEXT("Verified mounted package is required for native admission."); return false; }
        (*Entry)->bCookedReferencesVerified=false;
        (*Entry)->bBaseClosureVerified=false;
        FOGOptionalPackageContainer Declared;
        if (!ParseCookedRegistry(Record.ManifestJson,Declared,Error) ||
            Declared.bRequireBaseClosure!=Container.bRequireBaseClosure ||
            !Declared.CookedRegistryFile.Equals(Container.CookedRegistryFile,ESearchCase::CaseSensitive) ||
            !Declared.CookedRegistrySha256.Equals(Container.CookedRegistrySha256,ESearchCase::CaseSensitive) ||
            !Declared.BaseRegistrySha256.Equals(Container.BaseRegistrySha256,ESearchCase::CaseSensitive))
        { Error=TEXT("Mounted registry evidence differs from the authenticated package declaration."); return false; }
        if (!MatchesVerifiedMountedIndex(*(*Entry)->Pak,Container,Error)) return false;
        bool bReferencesVerified=Container.ClaimedObjectPackages.IsEmpty();
        if (!Container.CookedRegistryFile.IsEmpty())
        {
            if (!(*Entry)->ClaimedFiles.Contains(Container.CookedRegistryFile.ToLower()))
            { Error=TEXT("The cooked registry is not owned by its exact mounted package."); return false; }
            TArray<FOGCookedNativeReference> References;
            if (!ReadCookedNativeReferences(Container.CookedRegistryFile,Container.CookedRegistrySha256,
                Container.ClaimedObjectPackages,References,Error)) return false;
            // The installed application's root registry is outside the allowed
            // optional Content mount tree. A foreign mount or an on-disk
            // package alone cannot satisfy base ownership.
            const FString BaseFile=BaseCookedRegistryPath();
            FAssetRegistryState BaseRegistry;
            FAssetRegistryLoadOptions BaseOptions;
            BaseOptions.bLoadDependencies=Container.bRequireBaseClosure; BaseOptions.bLoadPackageData=true;
            if (BaseFile.IsEmpty() ||
                !LoadVerifiedCookedRegistry(BaseFile,Container.BaseRegistrySha256,BaseOptions,BaseRegistry,Error))
            { if (Error.IsEmpty()) Error=TEXT("Installed base registry differs from the trusted cooked content baseline."); return false; }
            TSet<FName> BaseSeeds,OptionalNames;
            TMap<FName,FOGContentId> Owners;
            for (const auto& Pair:Residency)
            {
                if (Container.bRequireBaseClosure && Allowed.Contains(Pair.Key) &&
                    (!Pair.Value->bCookedReferencesVerified || !Pair.Value->bBaseClosureVerified))
                { Error=TEXT("A required package has no verified transitive base graph."); return false; }
                for (const FName Key:Pair.Value->ClaimedObjectPackages)
                {
                    if (Owners.Contains(Key))
                    { Error=TEXT("Ambiguous native reference owner: ")+Key.ToString(); return false; }
                    Owners.Add(Key,Pair.Key);
                    if (Container.bRequireBaseClosure)
                    {
                        if (BaseRegistry.GetAssetPackageData(Key) || BaseRegistry.NumAssetsByPackageName(Key)>0)
                        { Error=TEXT("Optional mount overlaps the shipped native package graph: ")+Key.ToString(); return false; }
                        OptionalNames.Add(Key);
                    }
                }
            }
            for (const auto& Ref:References)
            {
                const FString Target=Ref.Target.ToString();
                // Native Script packages belong to the compiled application ABI;
                // content-only containers cannot supply or replace them.
                if (Target.StartsWith(TEXT("/Script/"),ESearchCase::IgnoreCase))
                {
                    if (Container.bRequireBaseClosure && !IsKnownCompiledPackage(Target,Error)) return false;
                    continue;
                }
                if (const FOGContentId* Owner=Owners.Find(Ref.Target))
                {
                    if (*Owner==Record.PackageId) continue;
                    const auto* TargetResidency=Residency.Find(*Owner);
                    if (!Allowed.Contains(*Owner) || !TargetResidency || !(*TargetResidency)->bCookedReferencesVerified ||
                        (Container.bRequireBaseClosure && !(*TargetResidency)->bBaseClosureVerified))
                    { Error=TEXT("Cooked reference requires an admitted dependency with its own verified graph: ")+Target; return false; }
                }
                else if (Container.bRequireBaseClosure) BaseSeeds.Add(Ref.Target);
                else if (UOGDefinitionLibrary::IsOptionalBundlePath(Target) ||
                    (!BaseRegistry.GetAssetPackageData(Ref.Target) && BaseRegistry.NumAssetsByPackageName(Ref.Target)==0) ||
                    !FPackageName::DoesPackageExist(Target))
                {
                    Error=FString::Printf(TEXT("Unresolved %s cooked package reference: %s -> %s"),
                        Ref.bHard?TEXT("hard"):TEXT("soft"),*Ref.Source.ToString(),*Target); return false;
                }
            }
            if (Container.bRequireBaseClosure && !VerifyBaseGameClosure(BaseRegistry,BaseSeeds,OptionalNames,Error))
                return false;
            bReferencesVerified=true;
        }
        // Map-only and raw data packages pass the same prepublication check.
        // Old receipts without a registry keep their previous compatibility
        // path, but do not grant transitive registry verification.
        if (Paths.IsEmpty())
        {
            (*Entry)->bCookedReferencesVerified=bReferencesVerified;
            (*Entry)->bBaseClosureVerified=bReferencesVerified && Container.bRequireBaseClosure;
            return true;
        }
        auto* Library=UOGDefinitionLibrary::Get();
        if (!Library) { Error=TEXT("Definition library unavailable."); return false; }
        TArray<UOGDefinitionBundle*> Bundles;
        for (const auto& Path:Paths)
        {
            if (!PakOwnsAsset(*(*Entry)->Pak,Path))
            { Error=TEXT("Mounted pak does not own its declared definition bundle."); return false; }
            auto* Bundle=Cast<UOGDefinitionBundle>(Path.TryLoad());
            if (!Bundle || Bundle->GetPathName()!=Path.ToString())
            { Error=TEXT("Declared package definition bundle could not be loaded exactly: ")+Path.ToString(); return false; }
            TArray<FOGContentId> Closure=Allowed;
            Closure.AddUnique(Record.PackageId);
            // Validate direct definition asset ownership before the library loads them.
            for (const auto& Definition:Bundle->Assets)
            {
                const FSoftObjectPath DefinitionPath=Definition.Asset.ToSoftObjectPath();
                if (!Validate(Closure,DefinitionPath,Error)) return false;
                if (Definition.System!=TEXT("appearance") && Definition.System!=TEXT("character_visual")) continue;
                UDataAsset* Native=Definition.Asset.LoadSynchronous();
                if (!Native || FSoftObjectPath(Native)!=DefinitionPath)
                { Error=TEXT("Owned Version validation requires the exact native definition asset."); return false; }
                FOGContentId Identity;
                if (Definition.System==TEXT("appearance"))
                {
                    if (const auto* Appearance=Cast<UOGCharacterAppearanceDefinition>(Native))
                        Identity=Appearance->IdentityId;
                }
                else if (const auto* Visual=Cast<UOGGate12CharacterVisualCatalog>(Native);
                         Visual && Visual->Entries.Num()==1)
                    Identity=Visual->Entries[0].IdentityId;
                if (!Store.ValidateOwnedVersionIdentity(Definition.Id,Identity,Error)) return false;
            }
            // Raw original-motion packets are not UObjects. Validate every newly
            // declared packet against the exact authenticated file index as well.
            for (const auto& Fragment:Bundle->Catalogs)
            {
                if (Fragment.System!=TEXT("source_motion")) continue;
                TSharedPtr<FJsonObject> Source;
                const TArray<TSharedPtr<FJsonValue>>* Clips=nullptr;
                if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Fragment.Json),Source) ||
                    !Source || !Source->TryGetArrayField(TEXT("clips"),Clips))
                { Error=TEXT("Original motion fragment lacks its authored clip declarations."); return false; }
                for (const auto& Clip:*Clips)
                {
                    const auto Row=Clip.IsValid()?Clip->AsObject():nullptr; FString Relative;
                    if (!Row || !Row->TryGetStringField(TEXT("path"),Relative) ||
                        !Relative.StartsWith(TEXT("Clips/")) || Relative.Contains(TEXT("..")) ||
                        Relative.Contains(TEXT(":")) || Relative.Contains(TEXT("\\")) ||
                        !Relative.EndsWith(TEXT(".nwmotion")))
                    { Error=TEXT("Invalid original motion packet path."); return false; }
                    if (!ValidateFile(Closure,FPaths::ProjectContentDir()/TEXT("NoWorld/Animation/SharedSource")/Relative,true,Error)) return false;
                }
            }
            Bundles.Add(Bundle);
        }
        if (!Library->InstallPackageBundles(Record.PackageId,Allowed,Bundles,Error)) return false;
        (*Entry)->bCookedReferencesVerified=bReferencesVerified;
        (*Entry)->bBaseClosureVerified=bReferencesVerified && Container.bRequireBaseClosure;
        return true;
    };
    Result.WithdrawContent=[](const FOGContentId& Id,FString& Error)
    {
        auto* Library=UOGDefinitionLibrary::Get();
        return Library ? Library->RemovePackageBundles(Id,Error) : true;
    };
    return Result;
}

bool FOGLocallyInstalledPackageProvider::CheckForwardReleaseBinding(const FOGContentPackageRecord& Previous,
    int32 CandidateVersion,const FOGContentId& FirstRelease,const TArray<FOGPackagedWorldRegion>& CandidateRegions,
    const FOGOptionalPackageContainer& Evidence,FString& Error)
{
    if (CandidateVersion<=Previous.Version) return true;
    // A selected newer revision is a forward update even when its bytes are
    // retained locally. A genuine rollback is not a forward update.
    // Historical authority is the native receipt, not whether today's
    // stricter cooked-reference or platform checks would admit the old Pak.
    if (!HasNativeReceipt(Root,Previous)) return true;
    FOGOptionalPackageContainer PriorEvidence;
    if (!ParseCookedRegistry(Previous.ManifestJson,PriorEvidence,Error)) return false;
    if (PriorEvidence.bRequireBaseClosure && !Evidence.bRequireBaseClosure)
    { Error=TEXT("A forward revision must retain the verified transitive dependency contract."); return false; }
    TArray<FOGPackagedWorldRegion> PriorRegions;
    FOGContentId PriorFirstRelease;
    if (!FOGWorldRegionManifest::Parse(Previous.ManifestJson,PriorRegions,Error,&PriorFirstRelease))
        return false;
    if (PriorFirstRelease.IsValid() && PriorFirstRelease!=FirstRelease)
    { Error=TEXT("Existing Director first-release binding changed; explicit release-authority migration required."); return false; }
    // Map paths may change, but a compatible forward revision cannot silently
    // strand canonical locations and their saved bodies, routes or holdings.
    TSet<FOGEntityId> CandidateLocations;
    for (const auto& Region:CandidateRegions) CandidateLocations.Add(Region.LocationId);
    for (const auto& Prior:PriorRegions)
        if (!CandidateLocations.Contains(Prior.LocationId))
        { Error=TEXT("Existing canonical World location removed; explicit state migration required."); return false; }
    return true;
}

bool FOGLocallyInstalledPackageProvider::RestoreVerifiedRevision(IOGWorldStore& Store,
    const FOGTrustedOptionalPackageInstall& Expected,FString& Uri,FString& Error)
{
    Uri.Reset(); Error.Reset();
    if (!IsInGameThread() || !Store.IsOpen() || Store.IsWriteTransactionActive() ||
        !Expected.PackageId.IsValid() || Expected.Version<1 || !IsSha256(Expected.Sha256) ||
        Expected.MountOrder<0 || Expected.MountOrder>100 || Residency.Contains(Expected.PackageId))
    { Error=TEXT("Retained revision selection requires an inactive package and an exact trusted identity."); return false; }
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Expected.ManifestJson,Error)) return false;
    bool Found=false;
    FOGContentPackageRecord Previous;
    if (!Store.TryReadContentPackageRecord(Expected.PackageId,Found,Previous,Error)) return false;
    if (Found && Previous.bActivated)
    { Error=TEXT("Deactivate the current package revision before restoring a retained revision."); return false; }
    if (Found && !Previous.InstallUri.IsEmpty() && !FPaths::IsRelative(Previous.InstallUri) &&
        IsMountedNativePakPath(Normalize(Previous.InstallUri)))
    { Error=TEXT("Unmount the current native revision before changing its installation."); return false; }
    if (const auto* Existing=VerifiedPaths.Find(Expected.PackageId))
        if (auto* Backend=PakBackend())
        {
            TArray<FString> Mounted; Backend->GetMountedPakFilenames(Mounted);
            for (const auto& Filename:Mounted)
                if (Existing->Contains(Normalize(Filename)))
                { Error=TEXT("Unmount the current native revision before rollback."); return false; }
        }
    if (HasMountedRetainedRevision(Root,Expected.PackageId))
    { Error=TEXT("Unmount every authenticated retained native revision of this package before replacement."); return false; }
    FOGContentPackageRecord Package=Found?Previous:FOGContentPackageRecord();
    Package.PackageId=Expected.PackageId; Package.Version=Expected.Version;
    Package.ContentHash=TEXT("sha256:")+Expected.Sha256.ToLower();
    Package.ManifestJson=Expected.ManifestJson;
    Package.bInstalled=true; Package.bValidated=true; Package.bActivated=false;
    Package.DownloadState=FName(TEXT("installed"));
    if (!Found) Package.Category=FName(TEXT("optional"));
    FOGOptionalPackageContainer RegistryEvidence;
    if (!ParseCookedRegistry(Package.ManifestJson,RegistryEvidence,Error) ||
        !VerifyDeclaredCookedCompatibility(RegistryEvidence,Error)) return false;
    TArray<FOGPackageDependencyRecord> Dependencies;
    if (!ParseTrustedDependencies(Package.ManifestJson,Package.PackageId,Dependencies,Error)) return false;
    TArray<FOGPackagedWorldRegion> Regions;
    FOGContentId FirstRelease;
    if (!FOGWorldRegionManifest::Parse(Package.ManifestJson,Regions,Error,&FirstRelease) ||
        !RequireUniqueWorldLocationClaims(Store,Root,Package.PackageId,Regions,Error) ||
        !CheckSignedDeliveryTransition(Root,Found,Previous,Expected,Error) ||
        !ReviewDependencyTransition(Store,Root,Found,Previous,Expected,true,Error) ||
        (Found && !CheckForwardReleaseBinding(Previous,Package.Version,FirstRelease,Regions,RegistryEvidence,Error))) return false;
    TSharedPtr<FJsonObject> Stored;
    FString Raw;
    TArray<FString> Candidates;
    if (!ReadRetainedRevisionCandidates(Root,Package,Found?&Previous:nullptr,Stored,Raw,Candidates,Error)) return false;
    // A reopened provider may have no in-memory VerifiedPaths history.
    // Check every receipt-authorized candidate against actual engine mounts.
    for (const FString& Path:Candidates)
    {
        Package.InstallUri=Path;
        FOGOptionalPackageContainer Candidate;
        FString Failure;
        if (Resolve(Package,Candidate,Failure) && IsMountedNativePakPath(Candidate.Filename))
        { Error=TEXT("Unmount the retained native revision before rollback or repair."); return false; }
    }
    for (const FString& Path:Candidates)
    {
        Package.InstallUri=Path;
        FOGOptionalPackageContainer Container;
        FString Failure;
        if (!Resolve(Package,Container,Failure) || Container.MountOrder!=Expected.MountOrder ||
            !Verify(Package,Container,Failure))
        { Error=Failure.IsEmpty()?TEXT("Retained revision mount order differs from trusted selection."):Failure; continue; }
        Package.InstallUri=Container.Filename;
        const FString FullSaved=Normalize(FPaths::ProjectSavedDir());
        Package.StorageClass=FName((FPaths::IsUnderDirectory(Package.InstallUri,Root) ||
            FPaths::IsUnderDirectory(Package.InstallUri,FullSaved))?TEXT("local_hot"):TEXT("managed_external"));
        const auto RecheckWorldClaims=[&](FString& Failure)
        {
            FOGOptionalPackageContainer CurrentReceipt;
            if (!Resolve(Package,CurrentReceipt,Failure)) return false;
            if (!CurrentReceipt.VerificationIdentity.Equals(Container.VerificationIdentity,ESearchCase::CaseSensitive) ||
                !FPaths::IsSamePath(CurrentReceipt.Filename,Container.Filename) ||
                CurrentReceipt.MountOrder!=Container.MountOrder)
            { Failure=TEXT("Verified retained receipt changed before canonical selection."); return false; }
            return RequireUniqueWorldLocationClaims(Store,Root,Package.PackageId,Regions,Failure) &&
                CheckSignedDeliveryTransition(Root,Found,Previous,Expected,Failure) &&
                ReviewDependencyTransition(Store,Root,Found,Previous,Expected,true,Failure);
        };
        if (!FOGPackageManagerService(Store).RegisterPackageWithDependencies(
                Package,Dependencies,Found?&Previous:nullptr,Error,RecheckWorldClaims)) return false;
        // An interrupted repair or relocation remains recoverable through the
        // transitional receipt until the selected canonical URI is durable.
        // Narrow it only after successful registration; never delete the old
        // candidate here. Failure to narrow leaves both authorized paths.
        if (Stored->HasField(TEXT("move_previous_path")))
        {
            TSharedPtr<FJsonObject> StableReceipt;
            FString StableJson,Failure;
            if (!ReadReceipt(Root,Package,StableReceipt,StableJson,Failure) ||
                !WriteReceiptIfUnchanged(ReceiptFile(Root,Package),Raw,StableJson,Failure))
                UE_LOG(LogTemp,Warning,TEXT("Retained native revision selected; receipt finalization pending: %s"),*Failure);
        }
        Uri=Package.InstallUri; Error.Reset();
        return true;
    }
    if (Error.IsEmpty()) Error=TEXT("No byte-verified copy of the exact retained revision is available.");
    return false;
}

namespace
{
bool CheckSignedDeliveryTransition(const FString& Root,bool bFound,const FOGContentPackageRecord& Previous,
    const FOGTrustedOptionalPackageInstall& Expected,FString& Error)
{
    if (!Expected.bAuthenticatedDelivery) return true;
    if (bFound && Previous.Version==Expected.Version &&
        Previous.ContentHash.Equals(TEXT("sha256:")+Expected.Sha256,ESearchCase::CaseSensitive) &&
        Previous.ManifestJson.Equals(Expected.ManifestJson,ESearchCase::CaseSensitive))
        return true; // Exact repair/re-download of selected bytes, including missing-file recovery.
    if (!bFound && Expected.PreviousVersion==0) return true;
    if (!bFound || Expected.PreviousVersion<1 || Expected.Version<=Expected.PreviousVersion ||
        Previous.Version!=Expected.PreviousVersion ||
        !Previous.ContentHash.Equals(TEXT("sha256:")+Expected.PreviousSha256,ESearchCase::CaseSensitive) ||
        !HasNativeReceipt(Root,Previous))
    {
        Error=TEXT("Signed delivery requires the exact authenticated prior revision; use retained revision selection or explicit recovery.");
        return false;
    }
    if (!MatchesDeliveryManifest(Previous.ManifestJson,Expected.PreviousManifestSha256))
    { Error=TEXT("Signed delivery prior manifest differs from the reviewed baseline."); return false; }
    return true;
}
}

bool FOGLocallyInstalledPackageProvider::VerifyDistributionOrder(const FOGTrustedOptionalPackageInstall& Expected,
    const TSharedPtr<FJsonObject>& Locator,const TMap<FOGContentId,TPair<int32,FString>>& Earlier,
    bool bSingleUpdate,FString& Error)
{
    TArray<FOGPackageDependencyRecord> Signed,Declared;
    TArray<FTrustedDependencyPin> SignedPins,DeclaredPins;
    if (!Expected.bAuthenticatedDelivery || !Locator || !Locator->HasTypedField<EJson::Array>(TEXT("dependencies")) ||
        !ParseTrustedDependencies(Expected.ManifestJson,Expected.PackageId,Signed,Error,&SignedPins) ||
        !ParseTrustedDependencies(SerializeReceipt(Locator),Expected.PackageId,Declared,Error,&DeclaredPins) ||
        Signed.Num()!=Declared.Num() || SignedPins.Num()!=DeclaredPins.Num() || Earlier.Contains(Expected.PackageId))
    { Error=TEXT("The collection does not match the authenticated dependency declarations."); return false; }
    TMap<FOGContentId,int32> Minimum;
    for (const auto& Edge:Declared) Minimum.Add(Edge.DependencyPackageId,Edge.MinimumVersion);
    for (const auto& Edge:Signed)
    {
        const auto* Revision=Earlier.Find(Edge.DependencyPackageId);
        if (Minimum.FindRef(Edge.DependencyPackageId)!=Edge.MinimumVersion ||
            (!bSingleUpdate && (!Revision || Revision->Key<Edge.MinimumVersion)))
        { Error=TEXT("The collection is missing an earlier required package revision."); return false; }
    }
    TMap<FOGContentId,FTrustedDependencyPin> Exact;
    for (const auto& Pin:DeclaredPins) Exact.Add(Pin.Id,Pin);
    for (const auto& Pin:SignedPins)
    {
        const auto* DeclaredPin=Exact.Find(Pin.Id);
        const auto* Revision=Earlier.Find(Pin.Id);
        if (!DeclaredPin || Pin.ExactVersion!=DeclaredPin->ExactVersion ||
            !Pin.ExactContentHash.Equals(DeclaredPin->ExactContentHash,ESearchCase::CaseSensitive) ||
            (!bSingleUpdate && (!Revision || (Pin.ExactVersion>0 && Revision->Key!=Pin.ExactVersion) ||
                (!Pin.ExactContentHash.IsEmpty() && !Pin.ExactContentHash.Equals(Revision->Value,ESearchCase::CaseSensitive)))))
        { Error=TEXT("The collection does not contain its exact signed dependency revisions."); return false; }
    }
    return true;
}

bool FOGLocallyInstalledPackageProvider::ReconcileAuthenticatedDelivery(IOGWorldStore& Store,
    const FOGTrustedOptionalPackageInstall& Expected,const FString& SourcePak,FString& Uri,FString& Error)
{
    Uri.Reset(); Error.Reset();
    if (!IsInGameThread() || !Store.IsOpen() || Store.IsWriteTransactionActive() ||
        !Expected.bAuthenticatedDelivery || !Expected.PackageId.IsValid() || Expected.Version<1 ||
        !IsSha256(Expected.Sha256) || Expected.MountOrder<0 || Expected.MountOrder>100)
    { Error=TEXT("Cannot reconcile this content delivery against the current installation."); return false; }

    bool Found=false;
    FOGContentPackageRecord Selected;
    if (!Store.TryReadContentPackageRecord(Expected.PackageId,Found,Selected,Error)) return false;
    if (!Found || !Selected.bInstalled || !Selected.bValidated || Selected.Version!=Expected.Version ||
        !Selected.ContentHash.Equals(TEXT("sha256:")+Expected.Sha256,ESearchCase::CaseSensitive) ||
        !Selected.ManifestJson.Equals(Expected.ManifestJson,ESearchCase::CaseSensitive))
        return true;

    // A previous launch may have committed the package and then died before
    // removing its picker staging files. Neither a DB row nor a staging flag
    // establishes that. Reconcile only the exact signed bytes, current native
    // receipt (including its mount order), dependency set and inspected Pak.
    FOGOptionalPackageContainer Container;
    FString Path,Unavailable;
    if (!Resolve(Selected,Container,Unavailable)) return true;
    if (Container.MountOrder!=Expected.MountOrder)
    { Error=TEXT("The selected revision uses a different signed mount order."); return false; }
    if (!VerifyDeclaredCookedCompatibility(Container,Error) ||
        (Selected.bActivated && !VerifyTrustedDependencies(Store,Selected,Error,true))) return false;
    if (!ResolveVerifiedInstalledFile(Store,Selected,Path,Unavailable)) return true;
    if (!Path.Equals(Container.Filename,ESearchCase::CaseSensitive))
    { Error=TEXT("The verified installation moved during delivery recovery."); return false; }
    FString SourceHash;
#if PLATFORM_ANDROID
    if (const auto* Copy=FOGAndroidDeliveryCopy::Current())
    {
        if (!Copy->VerifiedSource(Expected,Root,SourcePak,SourceHash,Error)) return false;
    }
    else
#endif
    if (!HashFileSha256(SourcePak,SourceHash,Error)) return false;
    if (!SourceHash.Equals(Expected.Sha256,ESearchCase::CaseSensitive))
    { Error=TEXT("The staged content differs from the signed delivery."); return false; }
    Uri=MoveTemp(Path);
    return true;
}

bool FOGLocallyInstalledPackageProvider::InstallVerifiedPak(IOGWorldStore& Store,
    const FOGTrustedOptionalPackageInstall& Expected, const FString& SourcePak, FString& Uri, FString& Error)
{
    Uri.Reset(); Error.Reset();
    if (!IsInGameThread() || !Expected.PackageId.IsValid() || Expected.Version < 1 ||
        !IsSha256(Expected.Sha256) || Expected.MountOrder < 0 || Expected.MountOrder > 100 ||
        SourcePak.IsEmpty() || FPaths::IsRelative(SourcePak) || FPaths::GetExtension(SourcePak).ToLower() != TEXT("pak"))
    { Error = TEXT("Native optional installation requires ID/version/SHA256, an absolute .pak source and mount order 0..100."); return false; }
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Expected.ManifestJson,Error)) return false;
    TSharedPtr<FJsonObject> Manifest;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Expected.ManifestJson), Manifest) || !Manifest)
    { Error = TEXT("Trusted optional installation manifest is invalid."); return false; }
    FOGOptionalPackageContainer RegistryEvidence;
    if (!ParseCookedRegistry(Expected.ManifestJson,RegistryEvidence,Error) ||
        !VerifyDeclaredCookedCompatibility(RegistryEvidence,Error)) return false;
    TArray<FOGPackageDependencyRecord> Dependencies;
    if (!ParseTrustedDependencies(Expected.ManifestJson,Expected.PackageId,Dependencies,Error)) return false;
    TArray<FSoftObjectPath> BundlePaths;
    if (!ParseBundlePaths(Expected.ManifestJson,BundlePaths,Error)) return false;
    TArray<FOGPackagedWorldRegion> Regions;
    FOGContentId FirstRelease;
    if (!FOGWorldRegionManifest::Parse(Expected.ManifestJson,Regions,Error,&FirstRelease) ||
        !RequireUniqueWorldLocationClaims(Store,Root,Expected.PackageId,Regions,Error)) return false;
    if (HasIoStoreCompanion(SourcePak))
    { Error = TEXT("IoStore installation is unsupported; supply a standalone pak."); return false; }
    bool Found = false;
    FOGContentPackageRecord Previous;
    if (!Store.TryReadContentPackageRecord(Expected.PackageId, Found, Previous, Error)) return false;
    if ((Found && Previous.bActivated) || Residency.Contains(Expected.PackageId) || Store.IsWriteTransactionActive())
    { Error = TEXT("Deactivate, retire optional consumers and complete the current transaction before replacing their installation."); return false; }
    if (Found && !Previous.InstallUri.IsEmpty() && !FPaths::IsRelative(Previous.InstallUri) &&
        IsMountedNativePakPath(Normalize(Previous.InstallUri)))
    { Error=TEXT("Unmount the current native revision before changing its installation."); return false; }
    if (const TSet<FString>* Existing = VerifiedPaths.Find(Expected.PackageId))
    {
        FPakPlatformFile* Backend = PakBackend();
        if (Backend)
        {
            TArray<FString> Mounted; Backend->GetMountedPakFilenames(Mounted);
            for (const FString& Filename : Mounted)
                if (Existing->Contains(Normalize(Filename)))
                { Error = TEXT("Unmount optional content before replacing its installation."); return false; }
        }
    }
    if (HasMountedRetainedRevision(Root,Expected.PackageId))
    { Error=TEXT("Unmount every authenticated retained native revision of this package before replacement."); return false; }
    if (!CheckSignedDeliveryTransition(Root,Found,Previous,Expected,Error) ||
        !ReviewDependencyTransition(Store,Root,Found,Previous,Expected,false,Error)) return false;
    if (Found && !CheckForwardReleaseBinding(Previous,Expected.Version,FirstRelease,Regions,RegistryEvidence,Error)) return false;
    FString Hash;
#if PLATFORM_ANDROID
    auto* const Copy=FOGAndroidDeliveryCopy::Current();
    if (Copy)
    {
        if (!Copy->VerifiedSource(Expected,Root,SourcePak,Hash,Error)) return false;
    }
    else
#endif
    if (!HashFileSha256(SourcePak, Hash, Error)) return false;
    if (!Hash.Equals(Expected.Sha256, ESearchCase::IgnoreCase))
    { Error = TEXT("Source pak SHA256 does not match the native installer decision."); return false; }
    // A trusted currently selected release cannot be silently republished
    // under the same revision number with unrelated bytes. A prior imported
    // record with no matching native receipt grants no veto over installation.
    if (Found && Previous.Version==Expected.Version &&
        !Previous.ContentHash.Equals(TEXT("sha256:")+Hash,ESearchCase::CaseSensitive) &&
        HasNativeReceipt(Root,Previous))
    { Error=TEXT("A different artifact requires a new native package revision."); return false; }
    // Receipt identity and authored manifest are immutable. Prefer reusing a
    // verified retained copy. If every authenticated copy is missing or damaged,
    // the same trusted installer decision may supply the exact bytes again.
    // A new directory and transitional receipt preserve both durable outcomes.
    FOGContentPackageRecord ReceiptIdentity;
    ReceiptIdentity.PackageId=Expected.PackageId; ReceiptIdentity.Version=Expected.Version;
    ReceiptIdentity.ContentHash=TEXT("sha256:")+Hash;
    ReceiptIdentity.ManifestJson=Expected.ManifestJson;
    if (HasConflictingRetainedVersion(Root,ReceiptIdentity))
    { Error=TEXT("A different artifact requires a new native package revision, including after rollback."); return false; }
    const bool bRepairExistingReceipt=IFileManager::Get().FileExists(*ReceiptFile(Root,ReceiptIdentity));
#if PLATFORM_ANDROID
    if (Copy && Copy->IsRetainedRepair() && !bRepairExistingReceipt)
    { Error=TEXT("The exact local receipt changed during repair. No installation was made."); return false; }
#endif
    FString OriginalReceiptJson,RepairPreviousPath,RepairPreviousRoot;
    if (bRepairExistingReceipt)
    {
        if (RestoreVerifiedRevision(Store,Expected,Uri,Error)) return true;
        const FString RestoreFailure=Error;
        TSharedPtr<FJsonObject> Stored;
        TArray<FString> Candidates;
        Error.Reset();
        if (!ReadRetainedRevisionCandidates(Root,ReceiptIdentity,Found?&Previous:nullptr,
            Stored,OriginalReceiptJson,Candidates,Error)) return false;
        for (const FString& Path:Candidates)
        {
            ReceiptIdentity.InstallUri=Path;
            FOGOptionalPackageContainer Candidate;
            FString Failure;
            if (!Resolve(ReceiptIdentity,Candidate,Failure)) continue;
            if (Candidate.MountOrder!=Expected.MountOrder)
            { Error=TEXT("Repair cannot change a trusted revision's authored mount order."); return false; }
            if (IsMountedNativePakPath(Candidate.Filename))
            { Error=TEXT("Unmount every retained native copy before repair."); return false; }
            if (Verify(ReceiptIdentity,Candidate,Failure))
            {
                // A valid copy already exists. The failed restoration may have
                // been a canonical DB failure; do not rewrite its provenance.
                Error=RestoreFailure; return false;
            }
            if (RepairPreviousPath.IsEmpty())
            {
                TSharedPtr<FJsonObject> Selected;
                FString StableJson;
                if (!ReadReceipt(Root,ReceiptIdentity,Selected,StableJson,Failure)) continue;
                RepairPreviousPath=Selected->GetStringField(TEXT("path"));
                RepairPreviousRoot=Selected->GetStringField(TEXT("managed_root"));
            }
        }
        if (RepairPreviousPath.IsEmpty())
        { Error=TEXT("Cannot repair a revision without its exact authenticated native receipt and managed path."); return false; }
        Error.Reset();
    }
    FString PayloadDirectory,Destination;
    IFileManager& Files = IFileManager::Get();
    bool bOwnsDirectCopy=false;
    const auto CleanupDirectCopy=[&]()
    {
        // A worker or interrupted installation may own a different file.
        // Never recursively remove a directory on the strength of a name.
        if (!bOwnsDirectCopy) return;
        FString Failure,Observed;
        if (!SafePath(Destination,Root,Failure) || IsMountedNativePakPath(Destination) ||
            (Files.FileExists(*Destination) && (!HashFileSha256(Destination,Observed,Failure) ||
                !Observed.Equals(Expected.Sha256,ESearchCase::IgnoreCase) || !Files.Delete(*Destination,false,false,true))) ||
            !Files.DeleteDirectory(*PayloadDirectory,false,false))
            Error+=TEXT(" Unregistered partial artifact requires review.");
    };
#if PLATFORM_ANDROID
    if (Copy)
    {
        if (!Copy->VerifiedDestination(Destination,Error) || !SafePath(Destination,Root,Error) ||
            HasIoStoreCompanion(Destination) || IsMountedNativePakPath(Destination))
        { if (Error.IsEmpty()) Error=TEXT("The prepared archive is unavailable for native installation."); return false; }
        PayloadDirectory=FPaths::GetPath(Destination);
    }
    else
#endif
    {
        PayloadDirectory=FPaths::Combine(Root,TEXT("Artifacts"),FGuid::NewGuid().ToString(EGuidFormats::Digits));
        Destination=FPaths::Combine(PayloadDirectory,TEXT("content.pak"));
        if (!SafePath(Destination,Root,Error)) return false;
        if (Files.DirectoryExists(*PayloadDirectory) || Files.FileExists(*PayloadDirectory) ||
            !Files.MakeDirectory(*PayloadDirectory,true))
        { Error=TEXT("Cannot create a fresh optional package artifact directory."); return false; }
        bOwnsDirectCopy=true;
        if (Files.Copy(*Destination,*SourcePak,false,false)!=COPY_OK)
        {
            Error=TEXT("Optional installation copy failed; no installation was registered.");
            CleanupDirectCopy(); return false;
        }
        if (!HashFileSha256(Destination,Hash,Error) || !Hash.Equals(Expected.Sha256,ESearchCase::IgnoreCase))
        {
            if (Error.IsEmpty()) Error=TEXT("Copied optional bytes failed SHA256 verification.");
            CleanupDirectCopy(); return false;
        }
    }
    TRefCountPtr<FPakFile> Pak = new FPakFile(&FPlatformFileManager::Get().GetPlatformFile(), *Destination, false);
    if (!Pak->IsValid())
    { Pak.SafeRelease(); Error = TEXT("Native optional installation requires a valid indexed pak."); CleanupDirectCopy(); return false; }
    for (const auto& Path:BundlePaths)
        if (!PakOwnsAsset(*Pak,Path))
        { Pak.SafeRelease(); Error=TEXT("Declared bundle is not in the verified installation: ")+Path.ToString();
          CleanupDirectCopy(); return false; }
    for (const auto& Region:Regions)
        if (!PakOwnsAsset(*Pak,Region.Level,TEXT(".umap")))
        { Pak.SafeRelease(); Error=TEXT("Declared World map is not in the verified installation: ")+Region.Level.ToString();
          CleanupDirectCopy(); return false; }
    FOGOptionalPackageContainer Inspected=MoveTemp(RegistryEvidence);
    for (const auto& Path:BundlePaths) Inspected.ClaimedObjectPackages.AddUnique(FName(*Path.GetLongPackageName()));
    for (const auto& Region:Regions) Inspected.ClaimedObjectPackages.AddUnique(FName(*Region.Level.GetLongPackageName()));
    if (!InspectCompletePakIndex(*Pak,Inspected,Error))
    { Pak.SafeRelease(); CleanupDirectCopy(); return false; }
    Pak.SafeRelease();
    // Installation updates byte provenance, not the user's independent management metadata.
    FOGContentPackageRecord Package = Found ? Previous : FOGContentPackageRecord();
    Package.PackageId = Expected.PackageId; Package.Version = Expected.Version;
    Package.ContentHash = TEXT("sha256:") + Hash; Package.ManifestJson = Expected.ManifestJson;
    Package.InstallUri = Destination; Package.bInstalled = true; Package.bValidated = true;
    Package.DownloadState = FName(TEXT("installed"));
    if (!Found) Package.Category=FName(TEXT("optional"));
    Package.StorageClass=FName(TEXT("local_hot"));
    auto Receipt = MakeShared<FJsonObject>();
    Receipt->SetNumberField(TEXT("receipt_version"), 1);
    Receipt->SetStringField(TEXT("package_id"), Expected.PackageId.ToString());
    Receipt->SetNumberField(TEXT("version"), Expected.Version);
    Receipt->SetStringField(TEXT("sha256"), Hash);
    Receipt->SetStringField(TEXT("manifest"), Expected.ManifestJson);
    Receipt->SetStringField(TEXT("path"), Destination);
    Receipt->SetStringField(TEXT("managed_root"), Root);
    Receipt->SetNumberField(TEXT("mount_order"), Expected.MountOrder);
    const FString ReceiptFilename = ReceiptFile(Root, Package);
    if (!SafePath(ReceiptFilename,Root,Error))
    { CleanupDirectCopy(); return false; }
    const FString StableReceiptJson=SerializeReceipt(Receipt);
    if (bRepairExistingReceipt)
    {
        Receipt->SetStringField(TEXT("move_previous_path"),RepairPreviousPath);
        Receipt->SetStringField(TEXT("move_previous_root"),RepairPreviousRoot);
    }
    const FString TransitionReceiptJson=SerializeReceipt(Receipt);
    bool bReceiptPublished=false;
    const auto RecheckWorldClaims=[&](FString& Failure)
    {
        if (!RequireUniqueWorldLocationClaims(Store,Root,Package.PackageId,Regions,Failure) ||
            !CheckSignedDeliveryTransition(Root,Found,Previous,Expected,Failure) ||
            !ReviewDependencyTransition(Store,Root,Found,Previous,Expected,false,Failure)) return false;
        // The canonical writer already holds the exact prior row and its
        // write lock. Recheck receipt custody here, not before entering it.
        FString CurrentReceiptJson;
        if (Files.FileExists(*ReceiptFilename)!=bRepairExistingReceipt ||
            (bRepairExistingReceipt && (!FFileHelper::LoadFileToString(CurrentReceiptJson,*ReceiptFilename) ||
                !CurrentReceiptJson.Equals(OriginalReceiptJson,ESearchCase::CaseSensitive))))
        { Failure=TEXT("Native receipt changed during installation; retain the existing revision."); return false; }
#if PLATFORM_ANDROID
        if (Copy && (!SafePath(Destination,Root,Failure) || HasIoStoreCompanion(Destination) ||
            IsMountedNativePakPath(Destination) || !Copy->PrepareReceipt(Expected,Root,SourcePak,Destination,Failure)))
        { if (Failure.IsEmpty()) Failure=TEXT("The prepared archive changed before native registration."); return false; }
#endif
        // A failed receipt write may still have reached durable storage.
        // Neither copy path may delete an ambiguous publication target.
        bOwnsDirectCopy=false;
        bReceiptPublished=WriteReceipt(ReceiptFilename,TransitionReceiptJson,Failure,bRepairExistingReceipt);
        return bReceiptPublished;
    };
    if (!FOGPackageManagerService(Store).RegisterPackageWithDependencies(
            Package,Dependencies,Found?&Previous:nullptr,Error,RecheckWorldClaims))
    {
        if (!bReceiptPublished)
        {
            // Only a private copy that never reached receipt publication.
            CleanupDirectCopy();
            return false;
        }
        // Retain the verified candidate. A repair's transitional receipt
        // still authenticates the previous canonical URI; another revision's
        // receipt is untouched. No owned gameplay state is replaced.
        Error+=TEXT(" Verified candidate retained; previous canonical revision unchanged.");
        return false;
    }
    if (bRepairExistingReceipt)
    {
        FString Failure;
        if (!WriteReceiptIfUnchanged(ReceiptFilename,TransitionReceiptJson,StableReceiptJson,Failure))
            UE_LOG(LogTemp,Warning,TEXT("Native repair committed; receipt finalization pending: %s"),*Failure);
    }
    Uri = Destination;
    return true;
}

#if PLATFORM_ANDROID
bool FOGAndroidPackageAccess::ReadAuthority(IOGWorldStore& Store,const FOGContentPackageRecord& Record,
    bool bActivate,FString& Raw,FString& Error)
{
    TSharedPtr<FJsonObject> Source;
    FString Stable;
    // Keep the entire receipt's identity, including any interrupted move.
    // Archive export does not require the other installations to be present;
    // activation must satisfy every declared exact pin.
    return IsInGameThread() &&
        ReadReceipt(FOGLocallyInstalledPackageProvider::DefaultRoot(),Record,Source,Stable,Error,&Raw) &&
        Source->GetStringField(TEXT("path")).Equals(Record.InstallUri,ESearchCase::CaseSensitive) &&
        VerifyTrustedDependencies(Store,Record,Error,bActivate);
}

bool FOGAndroidStorageMove::ReadAuthority(IOGWorldStore& Store,const FOGContentPackageRecord& Record,
    FString& Raw,FString& Other,FString& OtherRoot,FString& Error)
{
    TSharedPtr<FJsonObject> Source;
    FString Stable;
    Other.Reset();
    OtherRoot.Reset();
    if (!IsInGameThread() || Store.IsWriteTransactionActive() ||
        !ReadReceipt(FOGLocallyInstalledPackageProvider::DefaultRoot(),Record,Source,Stable,Error,&Raw) ||
        !Source->GetStringField(TEXT("path")).Equals(Record.InstallUri,ESearchCase::CaseSensitive) ||
        !VerifyTrustedDependencies(Store,Record,Error)) return false;
    TSharedPtr<FJsonObject> Snapshot;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Raw),Snapshot) || !Snapshot) return false;
    if (Snapshot->HasField(TEXT("move_previous_path")))
    {
        const bool bPublished=Snapshot->GetStringField(TEXT("path")).Equals(Record.InstallUri,ESearchCase::CaseSensitive);
        Other=Snapshot->GetStringField(bPublished?TEXT("move_previous_path"):TEXT("path"));
        OtherRoot=Snapshot->GetStringField(bPublished?TEXT("move_previous_root"):TEXT("managed_root"));
    }
    return true;
}
#endif

bool FOGLocallyInstalledPackageProvider::CheckStorageMovePaths(const FOGContentPackageRecord& Package,
    const FString& Destination,const FString& DestinationRoot,FString& Error)
{
    TSharedPtr<FJsonObject> Source;
    FString Raw;
    if (!ReadReceipt(DefaultRoot(),Package,Source,Raw,Error) ||
        !Source->GetStringField(TEXT("path")).Equals(Normalize(Package.InstallUri),ESearchCase::CaseSensitive) ||
        !SafePath(Destination,DestinationRoot,Error) || IsMountedNativePakPath(Normalize(Package.InstallUri)) ||
        IsMountedNativePakPath(Normalize(Destination)))
    { if (Error.IsEmpty()) Error=TEXT("Cannot authorize both managed paths for relocation."); return false; }
    return true;
}

bool FOGLocallyInstalledPackageProvider::IsInterruptedMoveTarget(const FOGContentPackageRecord& Package,
    const FString& Destination,const FString& DestinationRoot)
{
    const FString Root=DefaultRoot();
    FOGContentPackageRecord Alternate=Package;
    Alternate.InstallUri=Normalize(Destination);
    if (Alternate.InstallUri.IsEmpty() || FPaths::IsSamePath(Alternate.InstallUri,Normalize(Package.InstallUri)) ||
        IsMountedNativePakPath(Alternate.InstallUri)) return false;
    TSharedPtr<FJsonObject> Selected,Other;
    FString First,Second,RawFirst,RawSecond,Failure;
    // Both locations must independently resolve under the exact same native
    // receipt. Equal bytes alone never establish an occupied target as ours.
    return ReadReceipt(Root,Package,Selected,First,Failure,&RawFirst) &&
        ReadReceipt(Root,Alternate,Other,Second,Failure,&RawSecond) &&
        RawFirst.Equals(RawSecond,ESearchCase::CaseSensitive) &&
        Selected->GetStringField(TEXT("path")).Equals(Normalize(Package.InstallUri),ESearchCase::CaseSensitive) &&
        Other->GetStringField(TEXT("path")).Equals(Alternate.InstallUri,ESearchCase::CaseSensitive) &&
        Other->GetStringField(TEXT("managed_root")).Equals(Normalize(DestinationRoot),ESearchCase::CaseSensitive);
}

bool FOGLocallyInstalledPackageProvider::VerifyStorageRetirement(IOGWorldStore& Store,
    const FOGContentPackageRecord& Selected,const FString& Retiring,const FString& RetiringRoot,
    const FOGOptionalPackageStorageReceiptMove* CommittedMove,FString& Error)
{
    Error.Reset();
    const FString Root=DefaultRoot(),Old=Normalize(Retiring),Current=Normalize(Selected.InstallUri);
    if (!IsInGameThread() || Store.IsWriteTransactionActive() || Selected.bActivated || Old.IsEmpty() ||
        Current.IsEmpty() || FPaths::IsSamePath(Current,Old) || IsMountedNativePakPath(Old))
    { Error=TEXT("Cannot establish independent storage candidates for cleanup."); return false; }

    FString ManagedRoot=Normalize(RetiringRoot);
    if (CommittedMove)
    {
        TSharedPtr<FJsonObject> Transition;
        FString Recorded;
        if (!CommittedMove->ReceiptFilename.Equals(ReceiptFile(Root,Selected),ESearchCase::CaseSensitive) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(CommittedMove->TransitionJson),Transition) || !Transition ||
            !Transition->TryGetStringField(TEXT("move_previous_path"),Recorded) || !Recorded.Equals(Old,ESearchCase::CaseSensitive) ||
            !Transition->TryGetStringField(TEXT("move_previous_root"),ManagedRoot))
        { Error=TEXT("Cannot prove the prior managed storage identity."); return false; }
    }
    if (!SafePath(Old,ManagedRoot,Error)) return false;

    // Re-open the selected installation through the exact native receipt,
    // current DB, dependency records, indexed Pak and signed artifact digest.
    // Also require that the publication we intend to keep has not changed.
    FOGLocallyInstalledPackageProvider Provider;
    FString Verified,Stable,Raw;
    TSharedPtr<FJsonObject> Receipt;
    if (!Provider.ResolveVerifiedInstalledFile(Store,Selected,Verified,Error) ||
        !Verified.Equals(Current,ESearchCase::CaseSensitive) ||
        !ReadReceipt(Root,Selected,Receipt,Stable,Error,&Raw) ||
        (CommittedMove && !Raw.Equals(CommittedMove->DestinationJson,ESearchCase::CaseSensitive)))
    { if (Error.IsEmpty()) Error=TEXT("The retained installation changed before cleanup."); return false; }
    if (!CommittedMove)
    {
        // A failed operation may have refilled a previously missing fallback
        // location. A still-authorized candidate is not abandoned scratch.
        FOGContentPackageRecord Candidate=Selected; Candidate.InstallUri=Old;
        if (HasNativeReceipt(Root,Candidate))
        { Error=TEXT("The alternate path is retained by an existing installation receipt."); return false; }
    }
    FString Hash;
    if (!HashSelectedStorage(Selected,Old,Hash,Error) || !Selected.ContentHash.Equals(TEXT("sha256:")+Hash,ESearchCase::CaseSensitive) ||
        !SafePath(Old,ManagedRoot,Error) || IsMountedNativePakPath(Old))
    { if (Error.IsEmpty()) Error=TEXT("The old storage copy changed; it was not removed."); return false; }
    return true;
}

bool FOGLocallyInstalledPackageProvider::PrepareStorageMove(const FOGContentPackageRecord& Package,
    const FString& Destination, const FString& DestinationRoot, FOGOptionalPackageStorageReceiptMove& Move, FString& Error)
{
    Move = FOGOptionalPackageStorageReceiptMove();
    const FString Root = DefaultRoot();
    const FString ReceiptFilename = ReceiptFile(Root, Package);
    if (!IFileManager::Get().FileExists(*ReceiptFilename)) return true; // Preserve legacy storage behavior without minting trust.
    TSharedPtr<FJsonObject> Receipt; FString Json,RawReceipt;
    if (!ReadReceipt(Root, Package, Receipt, Json, Error,&RawReceipt) || !SafePath(Destination, DestinationRoot, Error)) return false;
    if (IsMountedNativePakPath(Normalize(Destination)))
    { Error=TEXT("The proposed destination belongs to a mounted revision."); return false; }
    FOGOptionalPackageContainer Container;
    Container.Filename = Normalize(Package.InstallUri);
    if (FPakPlatformFile* Backend = PakBackend())
    {
        TArray<FString> Mounted; Backend->GetMountedPakFilenames(Mounted);
        for (const FString& Filename : Mounted)
            if (FPaths::IsSamePath(Normalize(Filename), Container.Filename))
            { Error = TEXT("Unmount optional pak content before moving its trusted storage."); return false; }
    }
    FString Hash;
    if (!HashSelectedStorage(Package,Package.InstallUri,Hash,Error) || Package.ContentHash != TEXT("sha256:") + Hash ||
        !HashSelectedStorage(Package,Destination,Hash,Error) || Package.ContentHash != TEXT("sha256:") + Hash)
    { if (Error.IsEmpty()) Error = TEXT("Package move bytes do not match native installation provenance."); return false; }
    const FString OriginalRoot=Receipt->GetStringField(TEXT("managed_root"));
    Receipt->SetStringField(TEXT("path"), Normalize(Destination));
    Receipt->SetStringField(TEXT("managed_root"), Normalize(DestinationRoot));
    Move.ReceiptFilename=ReceiptFilename;
    Move.OriginalJson=MoveTemp(RawReceipt);
    Move.DestinationJson=SerializeReceipt(Receipt);
    Receipt->SetStringField(TEXT("move_previous_path"),Normalize(Package.InstallUri));
    Receipt->SetStringField(TEXT("move_previous_root"),OriginalRoot);
    Move.TransitionJson=SerializeReceipt(Receipt);
    return true;
}
bool FOGLocallyInstalledPackageProvider::PublishStorageMove(const FOGOptionalPackageStorageReceiptMove& Move, FString& Error)
{
    return Move.ReceiptFilename.IsEmpty() || WriteReceiptIfUnchanged(Move.ReceiptFilename,Move.OriginalJson,Move.TransitionJson,Error);
}
bool FOGLocallyInstalledPackageProvider::FinalizeStorageMove(const FOGOptionalPackageStorageReceiptMove& Move,FString& Error)
{
    return Move.ReceiptFilename.IsEmpty() || WriteReceiptIfUnchanged(Move.ReceiptFilename,Move.TransitionJson,Move.DestinationJson,Error);
}
bool FOGLocallyInstalledPackageProvider::RollbackStorageMove(const FOGOptionalPackageStorageReceiptMove& Move, FString& Error)
{
    return Move.ReceiptFilename.IsEmpty() || WriteReceiptIfUnchanged(Move.ReceiptFilename,Move.TransitionJson,Move.OriginalJson,Error);
}

bool FOGLocallyInstalledPackageProvider::ListRetainedRevisions(const FOGContentPackageRecord& Current,
    TArray<FOGRetainedOptionalPackageRevision>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    if (!IsInGameThread() || !Current.PackageId.IsValid() || Current.bActivated)
    { Error=TEXT("Retained revision browsing requires an inactive known package."); return false; }
    const FString Receipts=FPaths::Combine(Root,TEXT("Receipts"));
    TArray<FString> Names;
    IFileManager::Get().FindFiles(Names,*FPaths::Combine(Receipts,TEXT("*.json")),true,false);
    for (const auto& Name:Names)
    {
        const FString Filename=FPaths::Combine(Receipts,Name);
        FString Raw,Failure,Id,Hash,Path,PreviousPath,Manifest;
        TSharedPtr<FJsonObject> Candidate;
        double Version=0.,Order=-1.;
        if (!SafePath(Filename,Root,Failure) || !FFileHelper::LoadFileToString(Raw,*Filename) ||
            !UOGDefinitionLibrary::ValidateUnambiguousJson(Raw,Failure) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Raw),Candidate) || !Candidate ||
            !Candidate->TryGetStringField(TEXT("package_id"),Id) ||
            !Id.Equals(Current.PackageId.ToString(),ESearchCase::CaseSensitive) ||
            !Candidate->TryGetNumberField(TEXT("version"),Version) ||
            !FMath::IsFinite(Version) || Version<1. || Version>double(MAX_int32) || Version!=static_cast<int32>(Version) ||
            !Candidate->TryGetNumberField(TEXT("mount_order"),Order) ||
            !FMath::IsFinite(Order) || Order<0. || Order>100. || Order!=static_cast<int32>(Order) ||
            !Candidate->TryGetStringField(TEXT("sha256"),Hash) || !IsSha256(Hash) ||
            !Candidate->TryGetStringField(TEXT("manifest"),Manifest) ||
            !Candidate->TryGetStringField(TEXT("path"),Path)) continue;
        Candidate->TryGetStringField(TEXT("move_previous_path"),PreviousPath);
        FOGRetainedOptionalPackageRevision Revision;
        Revision.Record=Current;
        Revision.Record.Version=static_cast<int32>(Version);
        Revision.Record.ContentHash=TEXT("sha256:")+Hash;
        Revision.Record.ManifestJson=Manifest;
        if (!FPaths::IsSamePath(Filename,ReceiptFile(Root,Revision.Record))) continue;
        bool bAuthenticated=false;
        for (const auto& CandidatePath:{Path,PreviousPath})
        {
            if (CandidatePath.IsEmpty()) continue;
            auto Probe=Revision.Record;
            Probe.InstallUri=CandidatePath;
            TSharedPtr<FJsonObject> Authenticated; FString Stable;
            if (!ReadReceipt(Root,Probe,Authenticated,Stable,Failure)) continue;
            const bool bPresent=IFileManager::Get().FileSize(*Probe.InstallUri)>=0;
            if (!bAuthenticated || bPresent)
            {
                Revision.Record=MoveTemp(Probe); Revision.bFilePresent=bPresent;
                bAuthenticated=true;
            }
            if (bPresent) break;
        }
        if (!bAuthenticated) continue;
        Revision.Expected.PackageId=Current.PackageId;
        Revision.Expected.Version=Revision.Record.Version;
        Revision.Expected.Sha256=Hash;
        Revision.Expected.ManifestJson=Manifest;
        Revision.Expected.MountOrder=static_cast<int32>(Order);
        Out.Add(MoveTemp(Revision));
    }
    Out.Sort([](const auto& A,const auto& B)
    { return A.Record.Version==B.Record.Version?A.Record.ContentHash<B.Record.ContentHash:A.Record.Version>B.Record.Version; });
    return true;
}
