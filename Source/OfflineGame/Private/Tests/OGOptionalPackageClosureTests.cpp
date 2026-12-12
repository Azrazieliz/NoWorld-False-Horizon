#include "Persistence/OGSQLiteWorldStore.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"
#include "World/OGWorldRegionManifest.h"
#include "Runtime/OGOptionalAssetRuntime.h"
#include "Runtime/OGOptionalPackageHost.h"
#include "Runtime/OGPackageManagerService.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/AutomationTest.h"
#include "World/OGWorldRegionManifest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Misc/ScopeExit.h"
#include "IPlatformFilePak.h"
#include "Serialization/BufferArchive.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "Sound/SoundClass.h"
#include "Engine/DataAsset.h"
#include "AssetRegistry/AssetRegistryState.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Content/OGDefinitionLibrary.h"
#include "Runtime/OGAdaptiveScoreComponent.h"
#include "Content/OGSystemBindingComponent.h"
#include "sqlite/sqlite3.h"

namespace
{
struct FOptionalFixture
{
    FString Root = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(),
        TEXT("Automation/OptionalPackages"), FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    FString DatabasePath = FPaths::Combine(Root, TEXT("world.db"));
    FOGSQLiteWorldStore Store;
    FString Error;
    TMap<FOGContentId, FOGContentPackageRecord> Authored;
    TArray<FString> Mounted, MountCalls, UnmountCalls;
    FString RejectMount, RejectUnmount;
    bool bSafeUnload = true;
    ~FOptionalFixture() { Store.Close(); IFileManager::Get().DeleteDirectory(*Root, false, true); }
    bool Open() { IFileManager::Get().MakeDirectory(*Root, true); return Store.Open(DatabasePath, Error); }
    bool Add(const TCHAR* Id, FOGContentPackageRecord& Record, bool bExternal = true, int32 Version = 1)
    {
        Record.PackageId = FOGContentId(Id); Record.Version = Version;
        Record.bInstalled = true; Record.bValidated = true;
        Record.ManifestJson = TEXT("{\"fixture\":\"native-authored\"}");
        Record.ContentHash = TEXT("embedded-fixture");
        if (bExternal)
        {
            Record.InstallUri = FPaths::Combine(Root, FPaths::MakeValidFileName(Id) + TEXT(".pak"));
            if (!FFileHelper::SaveStringToFile(TEXT("isolated host fixture bytes"), *Record.InstallUri,
                FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)) return false;
            FString Hash;
            if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Record.InstallUri, Hash, Error)) return false;
            Record.ContentHash = TEXT("sha256:") + Hash;
        }
        else Record.InstallUri = TEXT("embedded:fixture");
        Authored.Add(Record.PackageId, Record);
        return FOGPackageManagerService(Store).RegisterPackage(Record, Error);
    }
    FOGOptionalPackageHostCallbacks Callbacks()
    {
        FOGOptionalPackageHostCallbacks C;
        C.UsesContainer = [](const auto& P) { return !P.InstallUri.IsEmpty() && !P.InstallUri.StartsWith(TEXT("embedded:")); };
        C.ResolveContainer = [this](const auto& P, auto& Out, auto& E)
        {
            const auto* Native = Authored.Find(P.PackageId);
            if (!Native || Native->InstallUri != P.InstallUri)
            { E = TEXT("Fixture native authority refuses imported path."); return false; }
            Out.Filename = Native->InstallUri; Out.VerificationIdentity = Native->ContentHash; return true;
        };
        // Physical-engine behavior alone is faked. Artifact verification still reads actual bytes
        // against the independent fixture's authored ID/version/manifest/path/hash decision.
        C.VerifyArtifact = [this](const auto& P, const auto& Container, auto& E)
        {
            const auto* Native = Authored.Find(P.PackageId);
            FString Hash;
            if (!Native || Native->Version != P.Version || Native->ManifestJson != P.ManifestJson ||
                Native->ContentHash != P.ContentHash || Native->InstallUri != Container.Filename ||
                !FOGLocallyInstalledPackageProvider::HashFileSha256(Container.Filename, Hash, E) ||
                Native->ContentHash != TEXT("sha256:") + Hash)
            { E = TEXT("Fixture native artifact verification failed."); return false; }
            return true;
        };
        C.CanTakeOwnership = [this](const auto& Container, auto& E)
        {
            if (Mounted.Contains(Container.Filename)) { E = TEXT("Already engine-owned fixture container."); return false; }
            return true;
        };
        C.CanUnload = [this](const auto&, auto& E)
        { if (!bSafeUnload) E = TEXT("Fixture external object/stream still references the package."); return bSafeUnload; };
        C.ValidateAssetAccess=[](const TArray<FOGContentId>&,const FSoftObjectPath&,FString&) { return true; };
        return C;
    }
    FOGOptionalPackageEngineAdapter Engine()
    {
        FOGOptionalPackageEngineAdapter E;
        E.IsAvailable = [] { return true; };
        E.Mount = [this](const FString& Filename, int32)
        {
            MountCalls.Add(Filename);
            if (Filename == RejectMount) return false;
            Mounted.Add(Filename); return true;
        };
        E.Unmount = [this](const FString& Filename)
        {
            UnmountCalls.Add(Filename);
            if (Filename == RejectUnmount) return false;
            Mounted.Remove(Filename); return true;
        };
        return E;
    }
    bool Read(const FOGContentId& Id, FOGContentPackageRecord& Out)
    { bool Found = false; return Store.TryReadContentPackageRecord(Id, Found, Out, Error) && Found; }
    bool Trigger(const char* Sql)
    {
        // Schema DDL from a second connection can contend with the live canonical store.
        // Release that handle, install/remove the test-only trigger, then reopen the same
        // canonical database. Hosts keep a reference to the Store object, not its handle.
        Store.Close();
        sqlite3* Database = nullptr;
        FTCHARToUTF8 Utf8(*DatabasePath);
        const bool Opened = sqlite3_open_v2(Utf8.Get(), &Database,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX, nullptr) == SQLITE_OK;
        if (Opened) sqlite3_busy_timeout(Database, 5000);
        char* SqlError = nullptr;
        const bool Success = Opened && sqlite3_exec(Database, Sql, nullptr, nullptr, &SqlError) == SQLITE_OK;
        if (!Success)
        {
            Error = SqlError ? UTF8_TO_TCHAR(SqlError)
                : (Database ? UTF8_TO_TCHAR(sqlite3_errmsg(Database)) : TEXT("Unable to open trigger fixture database."));
        }
        if (SqlError) sqlite3_free(SqlError);
        if (Database) sqlite3_close_v2(Database);
        FString ReopenError;
        const bool Reopened = Store.Open(DatabasePath, ReopenError);
        if (!Reopened) Error = Error.IsEmpty() ? ReopenError : Error + TEXT("; reopen: ") + ReopenError;
        return Success && Reopened;
    }
};

bool WriteEmptyIndexedPak(const FString& Filename,const FString& MountOverride=FString())
{
    // Real unencrypted version-8 pak index/footer, with zero files. No UnrealPak process required.
    FBufferArchive Index;
    FString MountPoint = MountOverride.IsEmpty()?FPaths::ProjectContentDir():MountOverride;
    int32 EntryCount = 0;
    Index << MountPoint; Index << EntryCount;
    FPakInfo Info;
    Info.Version = FPakInfo::PakFile_Version_FNameBasedCompressionMethod;
    Info.IndexOffset = 0; Info.IndexSize = Index.Num();
    FSHA1::HashBuffer(Index.GetData(), Index.Num(), Info.IndexHash.Hash);
    FBufferArchive Bytes;
    Bytes.Serialize(Index.GetData(), Index.Num());
    Info.Serialize(Bytes, Info.Version);
    return FFileHelper::SaveArrayToFile(Bytes, *Filename);
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOptionalPackageHostReadinessTest,
    "OfflineGame.Runtime.OptionalPackages.EmbeddedExternalTrustAndLeases",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGOptionalPackageHostReadinessTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!TestTrue(TEXT("Open isolated canonical store"), F.Open())) return false;
    FOGContentPackageRecord Embedded, External, Imported;
    if (!TestTrue(TEXT("Register embedded package"), F.Add(TEXT("diagnostic:optional.embedded"), Embedded, false)) ||
        !TestTrue(TEXT("Register independently approved external package"), F.Add(TEXT("diagnostic:optional.external"), External))) return false;
    FOGOptionalPackageHost Host(F.Store, F.Callbacks(), F.Engine());
    FGuid A, B;
    TestTrue(TEXT("Embedded package acquires without engine mount"), Host.Acquire(Embedded.PackageId, A, F.Error));
    TestEqual(TEXT("Embedded package made zero external mount calls"), F.MountCalls.Num(), 0);
    TestTrue(TEXT("Release embedded lease"), Host.Release(A, F.Error));
    TestTrue(TEXT("Remove embedded residency bookkeeping"), Host.Unmount(Embedded.PackageId, F.Error));
    TestTrue(TEXT("External package mounts after byte verification"), Host.Acquire(External.PackageId, A, F.Error));
    TestTrue(TEXT("Second consumer shares physical mount"), Host.Acquire(External.PackageId, B, F.Error));
    TestEqual(TEXT("One physical mount serves both consumers"), F.MountCalls.Num(), 1);
    TestFalse(TEXT("Leased container cannot unload"), Host.Unmount(External.PackageId, F.Error));
    TestTrue(TEXT("Release first consumer"), Host.Release(A, F.Error));
    TestFalse(TEXT("Second lease still prevents unload"), Host.Unmount(External.PackageId, F.Error));
    TestTrue(TEXT("Release last consumer"), Host.Release(B, F.Error));
    F.bSafeUnload = false;
    TestFalse(TEXT("External UObject/stream guard blocks unload after loader releases"), Host.Unmount(External.PackageId, F.Error));
    TestTrue(TEXT("Residency remains tracked while engine safety guard refuses"), Host.IsMounted(External.PackageId));
    F.bSafeUnload = true;
    TestTrue(TEXT("Safe engine unload succeeds"), Host.Unmount(External.PackageId, F.Error));
    F.Mounted.Add(External.InstallUri); // Simulate a startup/foreign owner in the isolated engine.
    TestFalse(TEXT("Host refuses to steal an engine-startup mount"), Host.Acquire(External.PackageId, A, F.Error));
    TestEqual(TEXT("Ownership refusal issues no mount call"), F.MountCalls.Num(), 1);
    F.Mounted.Remove(External.InstallUri);
    TestFalse(TEXT("Duplicate released lease cannot decrement residency"), Host.Release(B, F.Error));
    Imported = External; Imported.PackageId = FOGContentId(TEXT("diagnostic:optional.imported"));
    TestTrue(TEXT("Imported metadata can enter world store"), FOGPackageManagerService(F.Store).RegisterPackage(Imported, F.Error));
    TestFalse(TEXT("Installed/validated metadata cannot authorize local bytes"), Host.Acquire(Imported.PackageId, A, F.Error));
    TestFalse(TEXT("Failed untrusted acquire returns no lease"), A.IsValid());
    TestEqual(TEXT("Untrusted metadata performed no mount"), F.MountCalls.Num(), 1);
    FOGOptionalAssetRuntime NoHost(F.Store);
    FOGOptionalAssetReference Ref{External.PackageId, FSoftObjectPath(TEXT("/Game/Absent.Absent"))};
    UObject* Asset = nullptr;
    TestFalse(TEXT("Absent host cannot treat external metadata as embedded"), NoHost.ActivateAndLoad(Ref, Asset, F.Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOptionalPackageClosureOrderTest,
    "OfflineGame.Runtime.OptionalPackages.DependencyVersionsPhysicalIdentityAndOrder",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGOptionalPackageClosureOrderTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!TestTrue(TEXT("Open dependency fixture"), F.Open())) return false;
    FOGContentPackageRecord Dep, Parent;
    if (!F.Add(TEXT("diagnostic:optional.dependency"), Dep) || !F.Add(TEXT("diagnostic:optional.parent"), Parent)) return false;
    FOGPackageDependencyRecord Edge;
    Edge.PackageId = Parent.PackageId; Edge.DependencyPackageId = Dep.PackageId; Edge.MinimumVersion = 2;
    TestTrue(TEXT("Persist minimum-version dependency"), F.Store.UpsertPackageDependency(Edge, F.Error));
    FOGOptionalPackageHost Host(F.Store, F.Callbacks(), F.Engine());
    FGuid Lease;
    TestFalse(TEXT("Too-old dependency rejects whole closure before mounts"), Host.Acquire(Parent.PackageId, Lease, F.Error));
    TestEqual(TEXT("Old dependency caused no physical operation"), F.MountCalls.Num(), 0);
    Dep.Version = 2; Dep.bInstalled = false;
    TestTrue(TEXT("Persist unavailable local dependency"), F.Store.UpsertContentPackageRecord(Dep, F.Error));
    TestFalse(TEXT("Unavailable dependency refuses the entire closure"), Host.Acquire(Parent.PackageId, Lease, F.Error));
    TestEqual(TEXT("Unavailable dependency performs no physical mount"), F.MountCalls.Num(), 0);
    Dep.bInstalled = true;
    Dep.Version = 2; F.Authored.Add(Dep.PackageId, Dep);
    TestTrue(TEXT("Upgrade dependency through canonical manager"), FOGPackageManagerService(F.Store).RegisterPackage(Dep, F.Error));
    if (!TestTrue(TEXT("Acquire ready dependency closure"), Host.Acquire(Parent.PackageId, Lease, F.Error)) ||
        !TestEqual(TEXT("Ready closure mounted exactly two containers"), F.MountCalls.Num(), 2)) return false;
    TestEqual(TEXT("Dependency is mounted first"), F.MountCalls[0], Dep.InstallUri);
    TestEqual(TEXT("Dependent is mounted second"), F.MountCalls[1], Parent.InstallUri);
    TestTrue(TEXT("Release closure lease"), Host.Release(Lease, F.Error));
    Edge.MinimumVersion=1;
    TestTrue(TEXT("Change minimum version without changing dependency identity"),F.Store.UpsertPackageDependency(Edge,F.Error));
    TestFalse(TEXT("Mounted closure cannot silently adopt changed dependency requirements"),Host.Acquire(Parent.PackageId,Lease,F.Error));
    TestFalse(TEXT("Changed requirements grant no lease"),Lease.IsValid());
    TestEqual(TEXT("Changed requirements do not mount another container"),F.MountCalls.Num(),2);
    Edge.MinimumVersion=2;
    TestTrue(TEXT("Restore the original dependency requirement"),F.Store.UpsertPackageDependency(Edge,F.Error));
    TestFalse(TEXT("Dependency cannot unmount ahead of mounted dependent"), Host.Unmount(Dep.PackageId, F.Error));
    if (!TestTrue(TEXT("Reverse dependency shutdown succeeds"), Host.UnmountAll(F.Error)) ||
        !TestEqual(TEXT("Reverse shutdown unmounted exactly two containers"), F.UnmountCalls.Num(), 2)) return false;
    TestEqual(TEXT("Dependent is unmounted first"), F.UnmountCalls[0], Parent.InstallUri);
    TestEqual(TEXT("Dependency is unmounted last"), F.UnmountCalls[1], Dep.InstallUri);
    Parent.InstallUri = Dep.InstallUri; Parent.ContentHash = Dep.ContentHash; F.Authored.Add(Parent.PackageId, Parent);
    TestFalse(TEXT("Logical manager cannot replace an active external installation"),
        FOGPackageManagerService(F.Store).RegisterPackage(Parent,F.Error));
    TestFalse(TEXT("Logical manager cannot withdraw an active external installation"),
        FOGPackageManagerService(F.Store).DeactivatePackage(Parent.PackageId,F.Error));
    TestTrue(TEXT("Host can explicitly deactivate the unmounted active revision"),Host.Deactivate(Parent.PackageId,F.Error));
    TestFalse(TEXT("Logical manager cannot replace a ready external revision even after host deactivation"),
        FOGPackageManagerService(F.Store).RegisterPackage(Parent,F.Error));
    TestTrue(TEXT("Inject duplicate physical identity in disposable store"),
        F.Store.UpsertContentPackageRecord(Parent,F.Error));
    const int32 Before = F.MountCalls.Num();
    TestFalse(TEXT("Two logical IDs cannot own one physical container"), Host.Acquire(Parent.PackageId, Lease, F.Error));
    TestEqual(TEXT("Duplicate closure mounts nothing"), F.MountCalls.Num(), Before);
    Edge.PackageId = Dep.PackageId; Edge.DependencyPackageId = Parent.PackageId; Edge.MinimumVersion = 1;
    TestTrue(TEXT("Inject cycle through store seam"), F.Store.UpsertPackageDependency(Edge, F.Error));
    TestFalse(TEXT("Dependency cycle refuses acquisition"), Host.Acquire(Parent.PackageId, Lease, F.Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOptionalPackageRollbackTest,
    "OfflineGame.Runtime.OptionalPackages.FailedMountActivationAndUnmountRetainResidency",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGOptionalPackageRollbackTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!F.Open()) return false;
    FOGContentPackageRecord Dep, Parent;
    if (!F.Add(TEXT("diagnostic:optional.rollback_dep"), Dep) || !F.Add(TEXT("diagnostic:optional.rollback_parent"), Parent)) return false;
    FOGPackageDependencyRecord Edge;
    Edge.PackageId = Parent.PackageId; Edge.DependencyPackageId = Dep.PackageId;
    TestFalse(TEXT("Logical edge editor cannot change an external manifest-owned graph"),
        FOGPackageManagerService(F.Store).SetDependency(Edge,F.Error));
    // Inject the known host graph in this disposable callback fixture.
    if (!F.Store.UpsertPackageDependency(Edge,F.Error)) return false;
    auto Callbacks=F.Callbacks();
    TSet<FOGContentId> Published;
    bool bRejectParentWithdrawal=false;
    Callbacks.AdmitContent=[&](const FOGContentPackageRecord& Record,const FOGOptionalPackageContainer&,
        const TArray<FOGContentId>&,FString&)
    { Published.Add(Record.PackageId); return true; };
    Callbacks.WithdrawContent=[&](const FOGContentId& Id,FString& Error)
    {
        if (Id==Parent.PackageId && bRejectParentWithdrawal)
        { Error=TEXT("fixture parent withdrawal rejection"); return false; }
        return Published.Remove(Id)==1;
    };
    FOGOptionalPackageHost Host(F.Store,MoveTemp(Callbacks),F.Engine());
    FGuid Lease;
    F.RejectMount = Parent.InstallUri;
    TestFalse(TEXT("Second physical mount failure rolls back first mount"), Host.Acquire(Parent.PackageId, Lease, F.Error));
    TestFalse(TEXT("Successful physical rollback leaves no container"), Host.HasMountedContainers());
    TestFalse(TEXT("Failure never grants a lease"), Host.HasOutstandingLeases());
    F.RejectUnmount = Dep.InstallUri;
    TestFalse(TEXT("Mount failure with unmount failure is reported"), Host.Acquire(Parent.PackageId, Lease, F.Error));
    TestTrue(TEXT("Failed physical rollback retains dependency residency"), Host.IsMounted(Dep.PackageId));
    TestTrue(TEXT("Failure explains retained residency"), F.Error.Contains(TEXT("rollback retained")));
    F.RejectMount.Reset(); F.RejectUnmount.Reset();
    TestTrue(TEXT("Retained dependency can be safely retried"), Host.UnmountAll(F.Error));
    TestTrue(TEXT("Install real canonical activation failure trigger"), F.Trigger(
        "CREATE TRIGGER reject_optional_activation BEFORE UPDATE OF activated ON content_packages "
        "WHEN NEW.package_id = 'diagnostic:optional.rollback_parent' AND NEW.activated = 1 "
        "BEGIN SELECT RAISE(ABORT, 'fixture activation rejection'); END;"));
    F.RejectUnmount = Parent.InstallUri;
    bRejectParentWithdrawal=true;
    TestFalse(TEXT("Canonical activation failure rolls back logical activation"), Host.Acquire(Parent.PackageId, Lease, F.Error));
    FOGContentPackageRecord Read;
    TestTrue(TEXT("Read original dependency after rollback"), F.Read(Dep.PackageId, Read));
    TestFalse(TEXT("Dependency activation was rolled back"), Read.bActivated);
    TestTrue(TEXT("Read original parent after rollback"), F.Read(Parent.PackageId, Read));
    TestFalse(TEXT("Parent activation remains false"), Read.bActivated);
    TestTrue(TEXT("Failed parent unmount remains tracked"), Host.IsMounted(Parent.PackageId));
    TestTrue(TEXT("Still-mounted dependent protects dependency"), Host.IsMounted(Dep.PackageId));
    TestFalse(TEXT("Canonical failure grants no consumer lease"), Host.HasOutstandingLeases());
    TestTrue(TEXT("Failed dependent withdrawal preserves its published dependency"),
        Published.Contains(Parent.PackageId) && Published.Contains(Dep.PackageId));
    bRejectParentWithdrawal=false;
    F.RejectUnmount.Reset();
    TestTrue(TEXT("Remove canonical failure trigger"), F.Trigger("DROP TRIGGER reject_optional_activation;"));
    TestTrue(TEXT("Retry reverse dependency cleanup"), Host.UnmountAll(F.Error));
    TestTrue(TEXT("Successful retry withdraws both definitions"),Published.IsEmpty());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOptionalAssetLeaseTest,
    "OfflineGame.Runtime.OptionalPackages.MissingAssetsAndHostReplacementPreserveLogicalState",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGOptionalAssetLeaseTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!F.Open()) return false;
    FOGContentPackageRecord Package;
    if (!F.Add(TEXT("diagnostic:optional.asset_lease"), Package)) return false;
    FOGContentPackageRecord Unrelated;
    if (!F.Add(TEXT("diagnostic:optional.unrelated_asset"),Unrelated)) return false;
    FOGOptionalAssetRuntime* ReentrantLoader=nullptr;
    FOGOptionalPackageHost* ReentrantReplacement=nullptr;
    bool bReplacementRejected=false;
    auto Callbacks=F.Callbacks();
    Callbacks.ConfirmsPhysicalMountAbsent=[&](const FOGContentId& Id,const FString& Filename)
    { return Id==Package.PackageId && !F.Mounted.Contains(Filename); };
    Callbacks.StillPhysicallyMounted=[&](const FOGContentId&,const FString& Filename)
    { return F.Mounted.Contains(Filename); };
    Callbacks.ValidateAssetAccess=[&](const TArray<FOGContentId>& Allowed,const FSoftObjectPath&,FString& Error)
    {
        if (Allowed.Contains(Package.PackageId))
        {
            FString ReplacementError;
            bReplacementRejected=!ReentrantLoader->SetContainerHost(ReentrantReplacement,ReplacementError);
            return true;
        }
        Error=TEXT("Fixture direct native asset belongs to another package.");
        return false;
    };
    FOGOptionalPackageHost Host(F.Store, MoveTemp(Callbacks), F.Engine());
    FOGOptionalPackageHost Replacement(F.Store, F.Callbacks(), F.Engine());
    FOGOptionalAssetRuntime Loader(F.Store, &Host);
    ReentrantLoader=&Loader; ReentrantReplacement=&Replacement;
    FOGOptionalAssetReference Missing{Package.PackageId, FSoftObjectPath(TEXT("/Game/__ClosureMissing__/NoAsset.NoAsset"))};
    UObject* Asset = nullptr;
    TestFalse(TEXT("Missing optional asset falls back"), Loader.ActivateAndLoad(Missing, Asset, F.Error));
    TestNull(TEXT("Missing asset returns null"), Asset);
    TestTrue(TEXT("Ownership callback cannot swap the host of an in-flight lease"),bReplacementRejected);
    TestFalse(TEXT("Missing asset releases its physical lease"), Host.HasOutstandingLeases());
    FOGContentPackageRecord Read;
    TestTrue(TEXT("Logical package remains present"), F.Read(Package.PackageId, Read));
    TestEqual(TEXT("Missing asset preserves content identity"), Read.ContentHash, Package.ContentHash);
    TestEqual(TEXT("Missing asset preserves manifest"), Read.ManifestJson, Package.ManifestJson);
    TestTrue(TEXT("Missing asset leaves local installation intact"), Read.bInstalled && Read.bValidated);
    TStrongObjectPtr<UObject> Existing(NewObject<USoundClass>(GetTransientPackage()));
    FOGOptionalAssetReference Ref{Package.PackageId, FSoftObjectPath(Existing.Get())};
    TestTrue(TEXT("Load already-resolvable fixture asset"), Loader.ActivateAndLoad(Ref, Asset, F.Error));
    TestTrue(TEXT("Asset residency owns physical lease"), Host.HasOutstandingLeases());
    TestTrue(TEXT("Cached presentation still owns its exact live asset"),Loader.ValidateResident(Ref,Asset,F.Error));
    F.Mounted.Remove(Package.InstallUri);
    TestFalse(TEXT("Cached presentation cannot reuse a vanished physical mount"),Loader.ValidateResident(Ref,Asset,F.Error));
    F.Mounted.Add(Package.InstallUri);
    FOGOptionalAssetReference WrongOwner{Unrelated.PackageId,Ref.AssetPath};
    TestFalse(TEXT("A resident UObject is not proof of another package's lease"),Loader.ValidateResident(WrongOwner,Asset,F.Error));
    TestFalse(TEXT("Cached native asset cannot bypass another package closure"),Loader.ActivateAndLoad(WrongOwner,Asset,F.Error));
    TestNull(TEXT("Denied native access has no asset"),Asset);
    TestTrue(TEXT("Denied consumer's lease was released"),Host.Unmount(Unrelated.PackageId,F.Error));
    TestFalse(TEXT("Replacing a leased host is refused"), Loader.SetContainerHost(&Replacement, F.Error));
    TestFalse(TEXT("Destroying/unmounting leased host is refused"), Host.UnmountAll(F.Error));
    Loader.Release(Ref);
    TestFalse(TEXT("Release drops final physical lease"), Host.HasOutstandingLeases());
    TestTrue(TEXT("Host replacement succeeds after asset references release"), Loader.SetContainerHost(&Replacement, F.Error));
    F.RejectUnmount=Package.InstallUri;
    TestFalse(TEXT("Rejected engine unmount keeps still-mounted residency"),Host.UnmountAll(F.Error));
    F.Mounted.Remove(Package.InstallUri);
    F.bSafeUnload=false;
    TestFalse(TEXT("A disappeared mount is not permission to discard live objects"),Host.UnmountAll(F.Error));
    F.bSafeUnload=true;
    TestTrue(TEXT("Old host can now finish physical shutdown"), Host.UnmountAll(F.Error));
    TestFalse(TEXT("Confirmed physical absence retires the stale host record"),Host.IsMounted(Package.PackageId));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOptionalNativeReceiptTest,
    "OfflineGame.Runtime.OptionalPackages.NativeReceiptsVerifyBytesAndRejectImportedProvenance",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGOptionalNativeReceiptTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!F.Open()) return false;
    const FString Source = FPaths::Combine(F.Root, TEXT("native.pak"));
    TestTrue(TEXT("Write a real indexed pak fixture"), WriteEmptyIndexedPak(Source));
    const FString Vector = FPaths::Combine(F.Root, TEXT("sha256-vector.pak"));
    const uint8 VectorBytes[] = { 'a', 'b', 'c' };
    TestTrue(TEXT("Write standard SHA256 vector bytes"), FFileHelper::SaveArrayToFile(MakeArrayView(VectorBytes), *Vector));
    FString Hash;
    TestTrue(TEXT("Stream standard SHA256 vector"), FOGLocallyInstalledPackageProvider::HashFileSha256(Vector, Hash, F.Error));
    TestEqual(TEXT("SHA256 abc known vector"), Hash,
        FString(TEXT("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")));
    FOGLocallyInstalledPackageProvider Provider(FPaths::Combine(F.Root, TEXT("native-authority")));
    FOGTrustedOptionalPackageInstall Expected;
    Expected.PackageId = FOGContentId(TEXT("diagnostic:optional.native_receipt")); Expected.Version = 3;
    Expected.ManifestJson = TEXT("{\"purpose\":\"native-receipt-fixture\"}");
    if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Source, Expected.Sha256, F.Error)) return false;
    auto Ambiguous=Expected;
    Ambiguous.ManifestJson=TEXT("{\"dependencies\":[],\"dependencies\":[{}]}");
    FString AmbiguousUri;
    TestFalse(TEXT("Duplicate authored manifest fields are rejected before installation"),
        Provider.InstallVerifiedPak(F.Store,Ambiguous,Source,AmbiguousUri,F.Error));
    TestTrue(TEXT("Ambiguous trusted input exposes no selected URI"),AmbiguousUri.IsEmpty());
    TestTrue(TEXT("Duplicate field diagnostic, not another qualification failure"),
        F.Error.Contains(TEXT("Duplicate definition JSON key")));
    FString Uri;
    TestTrue(TEXT("Native installer verifies and registers real pak"), Provider.InstallVerifiedPak(F.Store, Expected, Source, Uri, F.Error));
    FOGContentPackageRecord Record;
    TestTrue(TEXT("Read native-installed canonical record"), F.Read(Expected.PackageId, Record));
    auto Callbacks = Provider.MakeCallbacks(F.Store);
    FOGOptionalPackageContainer Container;
    TestTrue(TEXT("External native record needs physical container"), Callbacks.UsesContainer(Record));
    TestTrue(TEXT("Native receipt resolves exact managed path"), Callbacks.ResolveContainer(Record, Container, F.Error));
    TestTrue(TEXT("Real byte verifier approves native-installed artifact"), Callbacks.VerifyArtifact(Record, Container, F.Error));
    const FString ReceiptKey=Record.PackageId.ToString()+TEXT("|")+FString::FromInt(Record.Version)+TEXT("|")+Record.ContentHash;
    const FString ReceiptPath=FPaths::Combine(F.Root,TEXT("native-authority"),TEXT("Receipts"),
        FMD5::HashAnsiString(*ReceiptKey)+TEXT(".json"));
    FString OriginalReceipt;
    TSharedPtr<FJsonObject> Receipt;
    if (!FFileHelper::LoadFileToString(OriginalReceipt,*ReceiptPath) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(OriginalReceipt),Receipt) || !Receipt)
        return false;
    for (const TCHAR* Field:{TEXT("receipt_version"),TEXT("version"),TEXT("mount_order")})
    {
        const double Exact=Receipt->GetNumberField(Field);
        Receipt->SetNumberField(Field,Exact+0.125);
        FString Fractional;
        if (!FJsonSerializer::Serialize(Receipt.ToSharedRef(),TJsonWriterFactory<>::Create(&Fractional)) ||
            !FFileHelper::SaveStringToFile(Fractional,*ReceiptPath)) return false;
        TestFalse(TEXT("Fractional numeric receipt metadata never authorizes installed content"),
            Callbacks.ResolveContainer(Record,Container,F.Error));
        Receipt->SetNumberField(Field,Exact);
    }
    if (!FFileHelper::SaveStringToFile(OriginalReceipt,*ReceiptPath)) return false;

    FOGOptionalPackageHost DeclarationHost(F.Store,Provider.MakeCallbacks(F.Store));
    TestTrue(TEXT("World declaration may resolve exact native receipt without a mount"),
        DeclarationHost.AuthenticateExternalDeclaration(Record,F.Error));
    TestFalse(TEXT("Declaration lookup grants no residency"),DeclarationHost.IsMounted(Record.PackageId));
    TestTrue(TEXT("An authentic older unbound installation remains discoverable"),
        FOGWorldRegionManifest::IsPlayerVisible(Record,F.Store,&DeclarationHost,0));
    // Simulate older receipted bound metadata and an imported row omitting
    // the binding. This is a privacy veto fixture, not an actual map admission.
    Receipt->SetStringField(TEXT("manifest"),TEXT("{\"director_first_release_content_id\":\"test:event.opaque\"}"));
    FString BoundReceipt;
    if (!FJsonSerializer::Serialize(Receipt.ToSharedRef(),TJsonWriterFactory<>::Create(&BoundReceipt)) ||
        !FFileHelper::SaveStringToFile(BoundReceipt,*ReceiptPath)) return false;
    TestFalse(TEXT("Import cannot reveal a bound package by dropping its native manifest field"),
        FOGWorldRegionManifest::IsPlayerVisible(Record,F.Store,&DeclarationHost,0));
    FOGContentPackageRecord RelabeledAsEmbedded=Record;
    RelabeledAsEmbedded.InstallUri=TEXT("embedded:imported-label");
    TestFalse(TEXT("Untrusted URI classification cannot defeat the same native receipt opacity veto"),
        FOGWorldRegionManifest::IsPlayerVisible(RelabeledAsEmbedded,F.Store,&DeclarationHost,0));
    if (!FFileHelper::SaveStringToFile(OriginalReceipt,*ReceiptPath)) return false;
    FOGContentPackageRecord FalseWorld=Record;
    FalseWorld.ManifestJson=TEXT("{\"purpose\":\"false-world-mapping\"}");
    TestFalse(TEXT("An imported manifest cannot authorize a competing World declaration"),
        DeclarationHost.AuthenticateExternalDeclaration(FalseWorld,F.Error));
    FString ManagedPath;
    TestTrue(TEXT("Verified file management resolves the native receipt"),Provider.ResolveVerifiedInstalledFile(F.Store,Record,ManagedPath,F.Error));
    TestTrue(TEXT("File management returns the approved installed file"),FPaths::IsSamePath(ManagedPath,Uri));
    FOGContentPackageRecord Forged = Record;
    Forged.PackageId = FOGContentId(TEXT("diagnostic:optional.forged"));
    TestFalse(TEXT("Imported ID cannot borrow another native receipt"), Callbacks.ResolveContainer(Forged, Container, F.Error));
    Forged = Record; Forged.Version++;
    TestFalse(TEXT("Imported version cannot alter provenance"), Callbacks.ResolveContainer(Forged, Container, F.Error));
    Forged = Record; Forged.ManifestJson = TEXT("{\"purpose\":\"imported\"}");
    TestFalse(TEXT("Imported manifest must match native content expectation"), Callbacks.ResolveContainer(Forged, Container, F.Error));
    Forged=Record; Forged.ManifestJson=TEXT("{\"purpose\":\"NATIVE-receipt-fixture\"}");
    TestFalse(TEXT("A case-only change to authored metadata never borrows exact receipt authority"),
        Callbacks.ResolveContainer(Forged,Container,F.Error));
    Forged = Record; Forged.InstallUri = Source;
    TestFalse(TEXT("Imported local path cannot redirect approved bytes"), Callbacks.ResolveContainer(Forged, Container, F.Error));
    TestFalse(TEXT("Imported local path cannot authorize export or relocation"),Provider.ResolveVerifiedInstalledFile(F.Store,Forged,ManagedPath,F.Error));
    TestTrue(TEXT("Rejected file management never exposes a path"),ManagedPath.IsEmpty());
    Forged = Record; Forged.InstallUri = FPaths::ChangeExtension(Uri, TEXT("utoc"));
    TestFalse(TEXT("IoStore external URI is explicitly unsupported"), Callbacks.ResolveContainer(Forged, Container, F.Error));
    FOGContentPackageRecord Embedded = Record; Embedded.InstallUri = TEXT("embedded:foundation_character_visuals");
    TestFalse(TEXT("Explicit embedded convention grants no external mount authority"), Callbacks.UsesContainer(Embedded));
    TestTrue(TEXT("Resolve original after provenance refusal checks"), Callbacks.ResolveContainer(Record, Container, F.Error));
    FOGTrustedOptionalPackageInstall SameVersion=Expected;
    SameVersion.Sha256=Hash;
    TestFalse(TEXT("New trusted bytes cannot reuse the currently authenticated revision number"),
        Provider.InstallVerifiedPak(F.Store,SameVersion,Vector,ManagedPath,F.Error));
    TestTrue(TEXT("Same-revision conflict cannot publish a replacement path"),
        ManagedPath.IsEmpty() && F.Error.Contains(TEXT("new native package revision")));
    TestTrue(TEXT("Original authenticated revision remains selected"),F.Read(Expected.PackageId,Record));
    TestTrue(TEXT("Original bytes and path remain canonical"),
        Record.ContentHash==TEXT("sha256:")+Expected.Sha256 && FPaths::IsSamePath(Record.InstallUri,Uri));

    TestTrue(TEXT("Mutate installed bytes after registration"), FFileHelper::SaveStringToFile(TEXT("tampered bytes"), *Uri));
    TestFalse(TEXT("Receipt metadata alone cannot authorize changed bytes"), Callbacks.VerifyArtifact(Record, Container, F.Error));
    TestTrue(TEXT("Declaration provenance remains distinct from damaged-byte qualification"),
        DeclarationHost.AuthenticateExternalDeclaration(Record,F.Error));
    const FString DamagedUri=Uri;
    TestFalse(TEXT("Imported fake SHA256 cannot mint native install authority"), Provider.InstallVerifiedPak(
        F.Store, FOGTrustedOptionalPackageInstall{Expected.PackageId, 4, FString::ChrN(64, TEXT('0')), TEXT("{}"), 0},
        Source, Uri, F.Error));
    FOGTrustedOptionalPackageInstall WrongManifest=Expected;
    WrongManifest.ManifestJson=TEXT("{\"purpose\":\"forged-repair\"}");
    TestFalse(TEXT("Repair cannot replace a revision's authored manifest"),
        Provider.InstallVerifiedPak(F.Store,WrongManifest,Source,Uri,F.Error));
    FOGTrustedOptionalPackageInstall WrongOrder=Expected;
    WrongOrder.MountOrder=Expected.MountOrder+1;
    TestFalse(TEXT("Repair cannot alter the authored mount order"),
        Provider.InstallVerifiedPak(F.Store,WrongOrder,Source,Uri,F.Error));
    if (!TestTrue(TEXT("Force canonical repair registration failure"),F.Trigger(
        "CREATE TRIGGER reject_native_repair BEFORE UPDATE OF install_uri ON content_packages "
        "WHEN NEW.install_uri <> OLD.install_uri BEGIN SELECT RAISE(ABORT, 'fixture repair rejection'); END;"))) return false;
    TestFalse(TEXT("Repair reports rejected canonical registration"),
        Provider.InstallVerifiedPak(F.Store,Expected,Source,Uri,F.Error));
    FOGContentPackageRecord Unchanged;
    if (!F.Read(Expected.PackageId,Unchanged)) return false;
    TestEqual(TEXT("Rejected repair leaves the exact canonical URI unchanged"),Unchanged.InstallUri,DamagedUri);
    TestTrue(TEXT("Damaged original is not destroyed by repair"),IFileManager::Get().FileExists(*DamagedUri));
    if (!TestTrue(TEXT("Remove repair registration failure"),F.Trigger("DROP TRIGGER reject_native_repair;"))) return false;
    FOGLocallyInstalledPackageProvider Reopened(FPaths::Combine(F.Root,TEXT("native-authority")));
    if (!TestTrue(TEXT("Reopened authority recovers the retained verified repair candidate"),
        Reopened.RestoreVerifiedRevision(F.Store,Expected,Uri,F.Error))) return false;
    TestFalse(TEXT("Repair uses a distinct managed native path"),FPaths::IsSamePath(Uri,DamagedUri));
    FOGContentPackageRecord Repaired;
    if (!F.Read(Expected.PackageId,Repaired)) return false;
    TestEqual(TEXT("Repair retains exact revision"),Repaired.Version,Record.Version);
    TestEqual(TEXT("Repair retains trusted manifest"),Repaired.ManifestJson,Record.ManifestJson);
    TestEqual(TEXT("Repair retains trusted bytes identity"),Repaired.ContentHash,Record.ContentHash);
    TestTrue(TEXT("Recovered repair resolves and verifies after reopen"),
        Reopened.ResolveVerifiedInstalledFile(F.Store,Repaired,ManagedPath,F.Error));
    const FString MissingUri=Uri;
    if (!TestTrue(TEXT("Simulate missing retained payload"),IFileManager::Get().Delete(*MissingUri))) return false;
    if (!TestTrue(TEXT("Authentic source reacquires missing exact revision"),
        Reopened.InstallVerifiedPak(F.Store,Expected,Source,Uri,F.Error))) return false;
    TestFalse(TEXT("Reacquisition selects newly verified bytes"),FPaths::IsSamePath(Uri,MissingUri));
    if (!F.Read(Expected.PackageId,Repaired)) return false;
    TestTrue(TEXT("Reacquired revision verifies"),Reopened.ResolveVerifiedInstalledFile(F.Store,Repaired,ManagedPath,F.Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOptionalVerifiedIndexOwnershipTest,
    "OfflineGame.Runtime.OptionalPackages.VerifiedIndexControlsDirectAssetAccess",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGOptionalVerifiedIndexOwnershipTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!F.Open()) return false;
    const FString Filename=FPaths::Combine(F.Root,TEXT("ownership-seam.pak"));
    if (!WriteEmptyIndexedPak(Filename)) return false;
    TRefCountPtr<FPakFile> Pak=new FPakFile(&FPlatformFileManager::Get().GetPlatformFile(),*Filename,false);
    if (!TestTrue(TEXT("Callback seam has a real pak identity"),Pak->IsValid())) return false;
    FOGLocallyInstalledPackageProvider Provider(FPaths::Combine(F.Root,TEXT("native-authority")));
    auto C=Provider.MakeCallbacks(F.Store);
    const FOGContentId Owner(TEXT("diagnostic:optional.index_owner"));
    FOGOptionalPackageContainer Container;
    Container.Filename=Filename;
    // This isolates the post-verification callback. These are synthetic
    // verified-index claims, not evidence that the empty fixture contains a
    // cooked object or that a native asset was loaded from it.
    const FString PackageName=TEXT("/Game/NoWorld/OwnershipFixture_")+
        FGuid::NewGuid().ToString(EGuidFormats::Digits);
    Container.ClaimedObjectPackages.Add(FName(*PackageName));
    const FString Packet=FPaths::ConvertRelativePathToFull(FPaths::ProjectContentDir()/TEXT("NoWorld/Animation/SharedSource/Clips/OwnershipFixture.nwmotion"));
    Container.ClaimedFiles.Add(Packet);
    C.DidMount(Owner,Container,Pak.GetReference());
    const FSoftObjectPath Path(PackageName+TEXT(".Object"));
    const FSoftObjectPath Alias(PackageName.ToLower()+TEXT(".Object"));
    TArray<FOGContentId> Allowed;
    TestFalse(TEXT("A claimed non-optional-namespace asset cannot fall back to base access"),
        C.ValidateAssetAccess(Allowed,Path,F.Error));
    TestFalse(TEXT("Case aliases do not escape the same native package ownership"),
        C.ValidateAssetAccess(Allowed,Alias,F.Error));
    TestFalse(TEXT("Original source packets also require their actual package closure"),
        C.ValidateContentFileAccess(Allowed,Packet,false,F.Error));
    TestFalse(TEXT("Unclaimed external packet cannot be presented as installed base bytes"),
        C.ValidateContentFileAccess(Allowed,Packet+TEXT(".unclaimed"),true,F.Error));
    Allowed.Add(Owner);
    TestTrue(TEXT("Claimed original packet is authorized by the exact closure"),
        C.ValidateContentFileAccess(Allowed,Packet,true,F.Error));
    TestTrue(TEXT("A verified owner in the closure grants direct asset access"),
        C.ValidateAssetAccess(Allowed,Path,F.Error));
    TestTrue(TEXT("Case alias remains owned by the same admitted closure"),
        C.ValidateAssetAccess(Allowed,Alias,F.Error));
    C.DidUnmount(Owner);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOptionalNativeStorageMoveTest,
    "OfflineGame.Runtime.OptionalPackages.NativeStorageMovePreservesReceiptAndFailedPersistence",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGOptionalNativeStorageMoveTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!F.Open()) return false;
    const FString Source = FPaths::Combine(F.Root, TEXT("native-move.pak"));
    if (!WriteEmptyIndexedPak(Source)) return false;
    FOGLocallyInstalledPackageProvider Provider;
    FOGTrustedOptionalPackageInstall Expected;
    Expected.PackageId = FOGContentId(TEXT("diagnostic:optional.native_move_") +
        FGuid::NewGuid().ToString(EGuidFormats::Digits).ToLower());
    if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Source, Expected.Sha256, F.Error)) return false;
    FString OriginalUri;
    if (!TestTrue(TEXT("Install native storage-move fixture"), Provider.InstallVerifiedPak(
            F.Store, Expected, Source, OriginalUri, F.Error))) return false;
    FOGContentPackageRecord Original;
    if (!F.Read(Expected.PackageId, Original)) return false;
    const FString ReceiptKey = Original.PackageId.ToString() + TEXT("|") + FString::FromInt(Original.Version) + TEXT("|") + Original.ContentHash;
    const FString ReceiptFilename = FPaths::Combine(FOGLocallyInstalledPackageProvider::DefaultRoot(),
        TEXT("Receipts"), FMD5::HashAnsiString(*ReceiptKey) + TEXT(".json"));
    ON_SCOPE_EXIT
    {
        IFileManager::Get().Delete(*ReceiptFilename);
        IFileManager::Get().DeleteDirectory(*FPaths::GetPath(OriginalUri), false, true);
    };
    auto Callbacks = Provider.MakeCallbacks(F.Store);
    FOGOptionalPackageContainer Container;
    const FString InterruptedRoot=FPaths::Combine(F.Root,TEXT("interrupted-storage"));
    const FString InterruptedCopy=FPaths::Combine(InterruptedRoot,FPaths::GetCleanFilename(OriginalUri));
    if (!IFileManager::Get().MakeDirectory(*InterruptedRoot,true) ||
        IFileManager::Get().Copy(*InterruptedCopy,*OriginalUri,false,false)!=COPY_OK) return false;
    FOGOptionalPackageStorageReceiptMove Interrupted;
    TestTrue(TEXT("Prepare both verified relocation locations"),Provider.PrepareStorageMove(
        Original,InterruptedCopy,InterruptedRoot,Interrupted,F.Error));
    TestTrue(TEXT("Publish crash-recoverable transition"),Provider.PublishStorageMove(Interrupted,F.Error));
    const FString SecondRoot=FPaths::Combine(F.Root,TEXT("second-interrupted-storage"));
    const FString SecondCopy=FPaths::Combine(SecondRoot,FPaths::GetCleanFilename(OriginalUri));
    if (!IFileManager::Get().MakeDirectory(*SecondRoot,true) ||
        IFileManager::Get().Copy(*SecondCopy,*OriginalUri,false,false)!=COPY_OK) return false;
    FOGOptionalPackageStorageReceiptMove SecondMove;
    if (!TestTrue(TEXT("Prepare a second relocation from the current valid path"),
        Provider.PrepareStorageMove(Original,SecondCopy,SecondRoot,SecondMove,F.Error))) return false;
    TestTrue(TEXT("Publish a second exact transition"),Provider.PublishStorageMove(SecondMove,F.Error));
    TestFalse(TEXT("Stale finalization cannot replace a different transition"),
        Provider.FinalizeStorageMove(Interrupted,F.Error));
    TestFalse(TEXT("Stale rollback cannot replace a different transition"),
        Provider.RollbackStorageMove(Interrupted,F.Error));
    TestTrue(TEXT("Rolling back the second move restores the exact earlier interrupted receipt"),
        Provider.RollbackStorageMove(SecondMove,F.Error));
    FOGLocallyInstalledPackageProvider ReopenedProvider;
    FString RecoveredPath;
    TestTrue(TEXT("Interrupted move before DB commit resolves old canonical location"),
        ReopenedProvider.ResolveVerifiedInstalledFile(F.Store,Original,RecoveredPath,F.Error));
    TestTrue(TEXT("Old canonical bytes remain available"),FPaths::IsSamePath(RecoveredPath,OriginalUri));
    FOGContentPackageRecord InterruptedCommitted=Original;
    InterruptedCommitted.InstallUri=InterruptedCopy;
    InterruptedCommitted.StorageClass=FName(TEXT("managed_external"));
    TestTrue(TEXT("Simulate durable DB switch before receipt finalization"),
        F.Store.UpsertContentPackageRecord(InterruptedCommitted,F.Error));
    TestTrue(TEXT("Interrupted move after DB commit resolves new canonical location"),
        ReopenedProvider.ResolveVerifiedInstalledFile(F.Store,InterruptedCommitted,RecoveredPath,F.Error));
    TestTrue(TEXT("New canonical bytes remain available"),FPaths::IsSamePath(RecoveredPath,InterruptedCopy));
    TestFalse(TEXT("Interrupted receipt authenticates old bytes but does not restore current management authority"),
        ReopenedProvider.ResolveVerifiedInstalledFile(F.Store,Original,RecoveredPath,F.Error));
    TestTrue(TEXT("Stale location grants no management path"),RecoveredPath.IsEmpty());
    FOGContentPackageRecord Untrusted=Original;
    Untrusted.InstallUri=Source;
    TestFalse(TEXT("Transition does not authorize an arbitrary third path"),
        ReopenedProvider.ResolveVerifiedInstalledFile(F.Store,Untrusted,RecoveredPath,F.Error));
    TestTrue(TEXT("Restore fixture's original DB outcome"),F.Store.UpsertContentPackageRecord(Original,F.Error));
    TestTrue(TEXT("Restore fixture receipt"),Provider.RollbackStorageMove(Interrupted,F.Error));
    TestFalse(TEXT("Finalized rollback rejects abandoned alternate location"),
        ReopenedProvider.ResolveVerifiedInstalledFile(F.Store,InterruptedCommitted,RecoveredPath,F.Error));
    const FString DestinationRoot = FPaths::Combine(F.Root, TEXT("moved-storage"));
    FString NewUri;
    FOGContentPackageRecord Stale=Original;
    Stale.Version=Original.Version+1;
    TestFalse(TEXT("Same path does not authorize stale reviewed native version"),FOGPackageManagerService(F.Store).MovePackageStorage(
        Original.PackageId,DestinationRoot,FName(TEXT("managed_external")),NewUri,F.Error,&Stale));
    TestFalse(TEXT("Stale reviewed source does not create or copy to destination"),
        IFileManager::Get().DirectoryExists(*DestinationRoot));
    TestTrue(TEXT("Install canonical storage persistence failure trigger"), F.Trigger(
        "CREATE TRIGGER reject_native_move BEFORE UPDATE OF install_uri ON content_packages "
        "WHEN NEW.install_uri <> OLD.install_uri BEGIN SELECT RAISE(ABORT, 'native move rejection'); END;"));
    TestFalse(TEXT("Native storage move reports canonical rejection"), FOGPackageManagerService(F.Store).MovePackageStorage(
        Original.PackageId, DestinationRoot, FName(TEXT("managed_external")), NewUri, F.Error,&Original));
    TestTrue(TEXT("Failed canonical move preserves original bytes"), IFileManager::Get().FileExists(*OriginalUri));
    TestTrue(TEXT("Failed move restores independent original receipt"), Callbacks.ResolveContainer(Original, Container, F.Error));
    TestTrue(TEXT("Restored receipt verifies original bytes"), Callbacks.VerifyArtifact(Original, Container, F.Error));
    TestFalse(TEXT("Rejected copied payload is removed"), IFileManager::Get().FileExists(
        *FPaths::Combine(DestinationRoot, FPaths::GetCleanFilename(OriginalUri))));
    TestTrue(TEXT("Remove canonical storage failure trigger"), F.Trigger("DROP TRIGGER reject_native_move;"));
    TestTrue(TEXT("Existing native storage operation migrates receipt"), FOGPackageManagerService(F.Store).MovePackageStorage(
        Original.PackageId, DestinationRoot, FName(TEXT("managed_external")), NewUri, F.Error,&Original));
    FOGContentPackageRecord Moved;
    TestTrue(TEXT("Read moved canonical installation"), F.Read(Original.PackageId, Moved));
    TestEqual(TEXT("Canonical URI is the copied destination"), Moved.InstallUri, NewUri);
    TestFalse(TEXT("Old bytes removed only after receipt and canonical update"), IFileManager::Get().FileExists(*OriginalUri));
    TestTrue(TEXT("Independent authority resolves migrated receipt"), Callbacks.ResolveContainer(Moved, Container, F.Error));
    TestTrue(TEXT("Migrated bytes preserve native hash verification"), Callbacks.VerifyArtifact(Moved, Container, F.Error));
    TestFalse(TEXT("Imported old URI cannot redirect the migrated receipt"), Callbacks.ResolveContainer(Original, Container, F.Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCookedRegistryReferenceTest,
    "OfflineGame.Runtime.OptionalPackages.CookedRegistryReferenceCoverage",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGCookedRegistryReferenceTest::RunTest(const FString&)
{
    FOptionalFixture F; if (!F.Open()) return false;
    // Actual Unreal registry serialization, synthetic dependency data only.
    // This is not a real Android cook or native Pak fixture.
    const FString Unique=FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FName Source(*(TEXT("/Game/NoWorld/Packages/RegistryFixture_")+Unique));
    const FName Hard(TEXT("/Game/Shared/Hard")),Soft(TEXT("/Game/Shared/Soft")),
        Editor(TEXT("/Game/EditorOnly/Excluded")),Missing(TEXT("/Game/Absent/Package"));
    UPackage* Package=CreatePackage(*Source.ToString());
    TStrongObjectPtr<UDataAsset> Asset(NewObject<UDataAsset>(Package,TEXT("RegistryFixture"),RF_Public));
    FAssetRegistryState Registry;
    Registry.AddAssetData(new FAssetData(Asset.Get()));
    Registry.CreateOrGetAssetPackageData(Source);
    using namespace UE::AssetRegistry;
    TArray<FAssetDependency> Edges;
    Edges.Add(FAssetDependency::PackageDependency(Hard,EDependencyProperty::Hard | EDependencyProperty::Game));
    Edges.Add(FAssetDependency::PackageDependency(Soft,EDependencyProperty::Game));
    Edges.Add(FAssetDependency::PackageDependency(Editor,EDependencyProperty::Hard));
    Registry.AddDependencies(FAssetIdentifier(Source),Edges);
    FAssetRegistrySerializationOptions Save;
    Save.bSerializeAssetRegistry=true; Save.bSerializeDependencies=true; Save.bSerializePackageData=true;
    Save.bFilterAssetDataWithNoTags=false; Save.bFilterDependenciesWithNoTags=false;
    FBufferArchive Archive;
    if (!TestTrue(TEXT("Serialize actual native registry format"),Registry.Save(Archive,Save))) return false;
    const FString Filename=FPaths::Combine(F.Root,TEXT("Fixture.assetregistry.bin"));
    if (!FFileHelper::SaveArrayToFile(Archive,*Filename)) return false;
    FString Hash;
    if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Filename,Hash,F.Error)) return false;
    TArray<FOGCookedNativeReference> References;
    if (!TestTrue(TEXT("Read both hard and soft game dependencies from real serialized registry"),
        FOGLocallyInstalledPackageProvider::ReadCookedNativeReferences(Filename,Hash,{Source},References,F.Error))) return false;
    TestTrue(TEXT("Hard runtime dependency present"),References.ContainsByPredicate([&](const auto& R){return R.Target==Hard && R.bHard;}));
    TestTrue(TEXT("Soft runtime dependency present"),References.ContainsByPredicate([&](const auto& R){return R.Target==Soft && !R.bHard;}));
    TestFalse(TEXT("Editor-only reference is not runtime ownership"),References.ContainsByPredicate([&](const auto& R){return R.Target==Editor;}));
    TestFalse(TEXT("Every indexed native package needs registry coverage"),
        FOGLocallyInstalledPackageProvider::ReadCookedNativeReferences(Filename,Hash,{Source,Missing},References,F.Error));
    TestTrue(TEXT("Rejected partial graph cannot escape"),References.IsEmpty());
    TestFalse(TEXT("Changed registry digest rejected"),
        FOGLocallyInstalledPackageProvider::ReadCookedNativeReferences(Filename,FString::ChrN(64,TEXT('0')),{Source},References,F.Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOptionalDefinitionAdmissionTest,
    "OfflineGame.Runtime.OptionalPackages.DefinitionPublicationAndRollback",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGOptionalDefinitionAdmissionTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!F.Open()) return false;
    FOGContentPackageRecord Dep,Root;
    if (!F.Add(TEXT("diagnostic:admission.dep"),Dep) || !F.Add(TEXT("diagnostic:admission.root"),Root)) return false;
    FOGPackageDependencyRecord Edge;
    Edge.PackageId=Root.PackageId; Edge.DependencyPackageId=Dep.PackageId; Edge.MinimumVersion=1;
    if (!F.Store.UpsertPackageDependency(Edge,F.Error)) return false;
    auto C=F.Callbacks();
    TArray<FOGContentId> Published,Withdrawn;
    bool RejectRoot=true;
    C.AdmitContent=[&](const FOGContentPackageRecord& P,const FOGOptionalPackageContainer&,
        const TArray<FOGContentId>& Allowed,FString& Error)
    {
        if (P.PackageId==Root.PackageId)
        {
            if (!Allowed.Contains(Dep.PackageId) || !Published.Contains(Dep.PackageId))
            { Error=TEXT("Missing admitted dependency"); return false; }
            if (RejectRoot) { Error=TEXT("Fixture rejects root definitions"); return false; }
        }
        Published.Add(P.PackageId); return true;
    };
    C.WithdrawContent=[&](const FOGContentId& Id,FString&)
    { Withdrawn.Add(Id); return Published.Remove(Id)==1; };
    FOGOptionalPackageHost Host(F.Store,MoveTemp(C),F.Engine());
    FGuid Lease;
    TestFalse(TEXT("Rejected definition prevents lease"),Host.Acquire(Root.PackageId,Lease,F.Error));
    TestFalse(TEXT("No lease published on failure"),Lease.IsValid());
    TestTrue(TEXT("Previously admitted dependency withdrawn"),Published.IsEmpty());
    TestTrue(TEXT("Mount rollback leaves no residency"),F.Mounted.IsEmpty());
    RejectRoot=false;
    if (!TestTrue(TEXT("Retry admits dependency then root"),Host.Acquire(Root.PackageId,Lease,F.Error))) return false;
    TestTrue(TEXT("Both definitions resident"),Published.Num()==2 && Published[0]==Dep.PackageId && Published[1]==Root.PackageId);
    TestFalse(TEXT("Leased root cannot withdraw"),Host.Unmount(Root.PackageId,F.Error));
    TestTrue(TEXT("Release package closure"),Host.Release(Lease,F.Error));
    TestTrue(TEXT("Withdraw before unmount"),Host.UnmountAll(F.Error));
    TestTrue(TEXT("Reverse withdrawal order"),Withdrawn.Num()==3 && Withdrawn[1]==Root.PackageId && Withdrawn[2]==Dep.PackageId);
    TestTrue(TEXT("All definitions withdrawn"),Published.IsEmpty());
    return true;
}



IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGDefinitionConsumerLeaseTest,
    "OfflineGame.Runtime.OptionalPackages.RegisteredDefinitionConsumerClosure",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGDefinitionConsumerLeaseTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!F.Open()) return false;
    FOGContentPackageRecord Dep,Root;
    if (!F.Add(TEXT("diagnostic:definition.lease.dep"),Dep) ||
        !F.Add(TEXT("diagnostic:definition.lease.root"),Root)) return false;
    FOGPackageDependencyRecord Edge;
    Edge.PackageId=Root.PackageId; Edge.DependencyPackageId=Dep.PackageId; Edge.MinimumVersion=1;
    if (!F.Store.UpsertPackageDependency(Edge,F.Error)) return false;
    if (!GEngine) return false;
    TStrongObjectPtr<UOGDefinitionLibrary> Library(NewObject<UOGDefinitionLibrary>(GEngine));
    const FString Name=TEXT("/Game/NoWorld/Packages/LeaseFixture_")+FGuid::NewGuid().ToString(EGuidFormats::Digits);
    UPackage* Package=CreatePackage(*Name);
    TStrongObjectPtr<UOGDefinitionBundle> Bundle(NewObject<UOGDefinitionBundle>(Package,TEXT("Bundle"),RF_Public));
    TStrongObjectPtr<UOGStaticMeshSystemDefinition> Definition(
        NewObject<UOGStaticMeshSystemDefinition>(Package,TEXT("Definition"),RF_Public));
    Definition->DefinitionId=FOGContentId(TEXT("diagnostic:definition.lease.mesh"));
    Definition->Mesh=TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/Fixture/Mesh.Mesh")));
    Bundle->BundleId=FOGContentId(TEXT("diagnostic:definition.lease.bundle"));
    FOGDefinitionAssetEntry Entry;
    Entry.System=Definition->System; Entry.Id=Definition->DefinitionId; Entry.Asset=Definition.Get();
    Bundle->Assets.Add(Entry);
    TStrongObjectPtr<UOGAdaptiveScoreDefinition> Score(
        NewObject<UOGAdaptiveScoreDefinition>(Package,TEXT("Score"),RF_Public));
    FOGDefinitionAssetEntry ScoreA;
    ScoreA.System=TEXT("score"); ScoreA.Id=FOGContentId(TEXT("diagnostic:definition.score.a"));
    ScoreA.Asset=Score.Get();
    Bundle->Assets.Add(ScoreA);
    FOGDefinitionAssetEntry ScoreB=ScoreA;
    ScoreB.Id=FOGContentId(TEXT("diagnostic:definition.score.b"));
    FOGDefinitionReference MeshRef;
    MeshRef.System=Entry.System; MeshRef.Id=Entry.Id; MeshRef.MinimumVersion=1;
    ScoreB.Dependencies.Add(MeshRef);
    Bundle->Assets.Add(ScoreB);

    auto C=F.Callbacks();
    C.StillPhysicallyMounted=[&](const FOGContentId&,const FString& Filename)
    { return F.Mounted.Contains(Filename); };
    C.AdmitContent=[&](const FOGContentPackageRecord& P,const FOGOptionalPackageContainer&,
        const TArray<FOGContentId>& Allowed,FString& Error)
    {
        return P.PackageId!=Root.PackageId ||
            Library->InstallPackageBundles(P.PackageId,Allowed,{Bundle.Get()},Error);
    };
    C.WithdrawContent=[&](const FOGContentId& Id,FString& Error)
    { return Library->RemovePackageBundles(Id,Error); };
    C.ValidateAssetAccess=[&](const TArray<FOGContentId>& Allowed,const FSoftObjectPath& Path,FString& Error)
    {
        if (Path.GetLongPackageName()==Name && !Allowed.Contains(Root.PackageId))
        { Error=TEXT("Fixture requires its exact root lease."); return false; }
        return true;
    };
    FOGOptionalPackageHost Host(F.Store,MoveTemp(C),F.Engine());
    FGuid Initial;
    if (!TestTrue(TEXT("Publish fixture through host"),Host.Acquire(Root.PackageId,Initial,F.Error))) return false;
    ON_SCOPE_EXIT { FString Error; Host.UnmountAll(Error); };
    TestTrue(TEXT("Release initial publication lease"),Host.Release(Initial,F.Error));
    F.Mounted.Remove(Dep.InstallUri);
    TestFalse(TEXT("Registered definition cannot borrow a vanished dependency mount"),
        Library->AcquireConsumer(TEXT("mesh"),Entry.Id,Definition.Get(),&Host,F.Error).IsValid());
    FGuid LostMountLease;
    TestFalse(TEXT("Regular acquisition cannot silently reuse a vanished mount"),
        Host.Acquire(Root.PackageId,LostMountLease,F.Error));
    TestFalse(TEXT("Missing mount grants no native lease"),LostMountLease.IsValid());
    F.Mounted.Add(Dep.InstallUri);

    TestFalse(TEXT("Registered optional definition cannot become a hostless base consumer"),
        Library->AcquireConsumer(TEXT("mesh"),Entry.Id,Definition.Get(),nullptr,F.Error,true).IsValid());
    TestFalse(TEXT("Unregistered optional namespace is not a base fallback (including case aliases)"),
        FOGDefinitionConsumerLease::ForBase(nullptr,FSoftObjectPath(TEXT("/game/noworld/packages/Unknown.Unknown")),F.Error).IsValid());
    Edge.MinimumVersion=2;
    TestTrue(TEXT("Inject dependency drift"),F.Store.UpsertPackageDependency(Edge,F.Error));
    TestFalse(TEXT("Published consumer refuses a changed closure without mounting"),
        Library->AcquireConsumer(TEXT("mesh"),Entry.Id,Definition.Get(),&Host,F.Error).IsValid());
    Edge.MinimumVersion=1;
    if (!F.Store.UpsertPackageDependency(Edge,F.Error)) return false;
    const int32 MountedBefore=F.MountCalls.Num();
    auto Aliased=Library->AcquireAssetConsumer(Score.Get(),&Host,F.Error);
    if (!TestTrue(TEXT("Acquire a shared object declared under two keys"),Aliased.IsValid())) return false;
    TestEqual(TEXT("Reverse lookup retains every alias and its distinct dependency"),
        Aliased->GetDefinitionSources().Num(),3);
    Aliased.Reset();

    auto Lease=Library->AcquireAssetConsumer(Definition.Get(),&Host,F.Error);
    if (!TestTrue(TEXT("Resolve definition owner and acquire actual dependency closure"),Lease.IsValid())) return false;
    TestTrue(TEXT("Consumer may use its declared native asset"),Lease->ValidateAsset(FSoftObjectPath(Definition.Get()),F.Error));
    TestEqual(TEXT("Exact definition source is included alongside package revisions"),Lease->GetDefinitionSources().Num(),1);
    TestFalse(TEXT("Registry withdrawal itself cannot bypass an active definition consumer"),
        Library->RemovePackageBundles(Root.PackageId,F.Error));
    TArray<FOGContentPackageRecord> Pinned;
    F.Mounted.Remove(Dep.InstallUri);
    TestFalse(TEXT("Existing lease cannot access a native asset after loss of a required dependency mount"),
        Lease->ValidateAsset(FSoftObjectPath(Definition.Get()),F.Error));
    TestFalse(TEXT("Existing lease cannot attest the broken physical closure"),
        Lease->DescribeClosure(Pinned,F.Error));
    TestEqual(TEXT("No partial source evidence escapes a broken lease"),Pinned.Num(),0);
    F.Mounted.Add(Dep.InstallUri);
    TestTrue(TEXT("Live consumer exposes its exact verified dependency snapshots"),Lease->DescribeClosure(Pinned,F.Error));
    TestEqual(TEXT("Both exact source revisions remain retained"),Pinned.Num(),2);
    TestTrue(TEXT("Root snapshot retains authenticated content identity"),Pinned.ContainsByPredicate([&](const auto& P)
        {return P.PackageId==Root.PackageId && P.Version==Root.Version && P.ContentHash==Root.ContentHash;}));
    TestTrue(TEXT("Dependency snapshot retains authenticated content identity"),Pinned.ContainsByPredicate([&](const auto& P)
        {return P.PackageId==Dep.PackageId && P.Version==Dep.Version && P.ContentHash==Dep.ContentHash;}));
    TestEqual(TEXT("Published borrowing performs no new physical mount"),F.MountCalls.Num(),MountedBefore);
    TestFalse(TEXT("Live definition consumer blocks root deactivation"),Host.Deactivate(Root.PackageId,F.Error));
    TestFalse(TEXT("Live definition consumer also blocks dependency deactivation"),Host.Deactivate(Dep.PackageId,F.Error));
    auto MotionLease=Lease->Duplicate(F.Error);
    if (!TestTrue(TEXT("A nested consumer retains its own exact closure"),MotionLease.IsValid())) return false;
    TestEqual(TEXT("Nested consumer retains identical definition provenance"),MotionLease->GetDefinitionSources().Num(),Lease->GetDefinitionSources().Num());
    TestTrue(TEXT("Duplicated definition source identity is exact"),MotionLease->GetDefinitionSources()==Lease->GetDefinitionSources());
    Lease.Reset();
    TestFalse(TEXT("Nested consumer prevents withdrawal after the originating receiver releases"),Host.Deactivate(Dep.PackageId,F.Error));
    MotionLease.Reset();
    TestTrue(TEXT("Released consumer permits deactivation"),Host.Deactivate(Dep.PackageId,F.Error));
    TestNull(TEXT("Definition withdrawn from registry"),Library->Resolve(TEXT("mesh"),Entry.Id));
    TestFalse(TEXT("Withdrawn definition cannot be recovered as unregistered optional base"),
        Library->AcquireConsumer(TEXT("mesh"),Entry.Id,Definition.Get(),&Host,F.Error,true).IsValid());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOptionalPackageLifecycleReentryTest,
    "OfflineGame.Runtime.OptionalPackages.NonreentrantLifecycleAndFailedWithdrawalRecovery",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGOptionalPackageLifecycleReentryTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!F.Open()) return false;
    FOGContentPackageRecord A,B;
    if (!F.Add(TEXT("diagnostic:reentry.a"),A) || !F.Add(TEXT("diagnostic:reentry.b"),B)) return false;
    auto C=F.Callbacks();
    FOGOptionalPackageHost* ActiveHost=nullptr;
    TSet<FOGContentId> Published;
    bool bReentryRejected=true;
    bool bInstallRevisionChanged=false;
    C.AdmitContent=[&](const FOGContentPackageRecord& P,const FOGOptionalPackageContainer&,
        const TArray<FOGContentId>&,FString& Error)
    {
        if (P.PackageId==A.PackageId)
        {
            FGuid Nested; FString Error;
            const bool Acquired=ActiveHost->Acquire(B.PackageId,Nested,Error);
            bReentryRejected &= !Acquired && !Nested.IsValid() && Error.Contains(TEXT("reenter"));
            if (Acquired) ActiveHost->Release(Nested,Error);
            bReentryRejected &= !ActiveHost->UnmountAll(Error) && Error.Contains(TEXT("reenter"));
        }
        if (P.PackageId==B.PackageId)
        {
            auto Replacement=P;
            ++Replacement.Version;
            bInstallRevisionChanged=F.Store.UpsertContentPackageRecord(Replacement,Error);
            if (!bInstallRevisionChanged) return false;
        }
        Published.Add(P.PackageId);
        return true;
    };
    C.WithdrawContent=[&](const FOGContentId& Id,FString&)
    {
        FGuid Nested; FString Error;
        const bool Acquired=ActiveHost->Acquire(B.PackageId,Nested,Error);
        bReentryRejected &= !Acquired && !Nested.IsValid() && Error.Contains(TEXT("reenter"));
        if (Acquired) ActiveHost->Release(Nested,Error);
        return Published.Remove(Id)==1;
    };
    FOGOptionalPackageHost Host(F.Store,MoveTemp(C),F.Engine());
    ActiveHost=&Host;
    FGuid Lease;
    if (!TestTrue(TEXT("Acquire first package"),Host.Acquire(A.PackageId,Lease,F.Error))) return false;
    TestTrue(TEXT("Nested mount and shutdown rejected during admission"),bReentryRejected);
    TestEqual(TEXT("Only one physical mount"),F.MountCalls.Num(),1);
    TestTrue(TEXT("Release first lease"),Host.Release(Lease,F.Error));
    F.RejectUnmount=A.InstallUri;
    TestFalse(TEXT("Physical withdrawal rejection retains exact residency"),Host.Unmount(A.PackageId,F.Error));
    TestTrue(TEXT("Nested acquisition rejected during withdrawal"),bReentryRejected);
    TestTrue(TEXT("Failed unmount retains package bookkeeping"),Host.IsMounted(A.PackageId));
    TestFalse(TEXT("Withdrawn definitions are not falsely published"),Published.Contains(A.PackageId));
    TestFalse(TEXT("Unrelated package never mounted"),Host.IsMounted(B.PackageId));
    F.RejectUnmount.Reset();
    if (!TestTrue(TEXT("Reacquire exact retained package and republish"),Host.Acquire(A.PackageId,Lease,F.Error))) return false;
    TestTrue(TEXT("Definitions were readmitted"),Published.Contains(A.PackageId));
    TestEqual(TEXT("Readmission does not mount a second copy"),F.MountCalls.Num(),1);
    TestTrue(TEXT("Release retry lease"),Host.Release(Lease,F.Error));
    TestTrue(TEXT("Final withdrawal succeeds"),Host.UnmountAll(F.Error));
    TestTrue(TEXT("Callbacks remained nonreentrant"),bReentryRejected);
    TestTrue(TEXT("No publications or mounts remain"),Published.IsEmpty() && !Host.HasMountedContainers());

    const bool bAcquiredChanged=Host.Acquire(B.PackageId,Lease,F.Error);
    TestTrue(TEXT("Fixture changed the canonical package during publication"),bInstallRevisionChanged);
    TestFalse(TEXT("Verified old mount cannot activate a different canonical revision"),bAcquiredChanged);
    TestFalse(TEXT("Changed package grants no consumer lease"),Lease.IsValid());
    TestTrue(TEXT("Rejected revision withdraws the prior publication and mount"),
        Published.IsEmpty() && !Host.HasMountedContainers() && F.Mounted.IsEmpty());
    FOGContentPackageRecord Current;
    if (!F.Read(B.PackageId,Current)) return false;
    TestEqual(TEXT("Canonical replacement remains installed"),Current.Version,B.Version+1);
    TestFalse(TEXT("Canonical replacement was not verified and remains inactive"),Current.bActivated);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOptionalCompleteIndexCollisionTest,
    "OfflineGame.Runtime.OptionalPackages.CompleteIndexClaimsPreventHiddenCollisions",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGOptionalCompleteIndexCollisionTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!F.Open()) return false;
    FOGContentPackageRecord Dependency,Root;
    if (!F.Add(TEXT("diagnostic:optional.index_dependency"),Dependency) ||
        !F.Add(TEXT("diagnostic:optional.index_root"),Root)) return false;
    FOGPackageDependencyRecord Edge;
    Edge.PackageId=Root.PackageId; Edge.DependencyPackageId=Dependency.PackageId;
    if (!F.Store.UpsertPackageDependency(Edge,F.Error)) return false;
    auto C=F.Callbacks();
    auto Verify=C.VerifyArtifact;
    bool bConflict=true;
    C.VerifyArtifact=[&](const FOGContentPackageRecord& Record,FOGOptionalPackageContainer& Container,FString& Error)
    {
        if (!Verify(Record,Container,Error)) return false;
        Container.ClaimedFiles={Record.PackageId==Dependency.PackageId || bConflict ?
            TEXT("/native/Content/Packages/shared.data") : TEXT("/native/Content/Packages/unique.data")};
        return true;
    };
    FOGOptionalPackageHost Host(F.Store,MoveTemp(C),F.Engine());
    FGuid Lease;
    TestFalse(TEXT("Unadvertised file collision refuses entire closure"),Host.Acquire(Root.PackageId,Lease,F.Error));
    TestEqual(TEXT("Index collision causes zero mount calls"),F.MountCalls.Num(),0);
    TestFalse(TEXT("Index collision grants no lease"),Lease.IsValid());
    bConflict=false;
    TestTrue(TEXT("Independent full indexes coexist"),Host.Acquire(Root.PackageId,Lease,F.Error));
    TestTrue(TEXT("Release closure lease"),Host.Release(Lease,F.Error));
    bConflict=true;
    TestFalse(TEXT("Changed complete index cannot acquire resident content"),Host.Acquire(Root.PackageId,Lease,F.Error));
    TestTrue(TEXT("Retire both tracked mounts"),Host.UnmountAll(F.Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOptionalDeactivationLifecycleTest,
    "OfflineGame.Runtime.OptionalPackages.AtomicDeactivationAndInactiveRetirement",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGOptionalDeactivationLifecycleTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!F.Open()) return false;
    FOGContentPackageRecord Dep,Root;
    if (!F.Add(TEXT("diagnostic:optional.deactivate_dep"),Dep) ||
        !F.Add(TEXT("diagnostic:optional.deactivate_root"),Root)) return false;
    FOGPackageDependencyRecord Edge;
    Edge.PackageId=Root.PackageId; Edge.DependencyPackageId=Dep.PackageId;
    if (!F.Store.UpsertPackageDependency(Edge,F.Error)) return false;
    auto C=F.Callbacks();
    TSet<FOGContentId> Published;
    bool bRejectWithdrawal=false;
    bool bWriteDuringWithdrawal=false;
    C.AdmitContent=[&](const auto& R,const auto&,const auto&,FString&)
    { Published.Add(R.PackageId); return true; };
    C.WithdrawContent=[&](const FOGContentId& Id,FString& Error)
    {
        if (bRejectWithdrawal && Id==Dep.PackageId) { Error=TEXT("Fixture withdrawal failure"); return false; }
        if (bWriteDuringWithdrawal && Id==Root.PackageId)
        {
            FOGContentPackageRecord Changed=Root;
            Changed.StorageClass=FName(TEXT("fixture_wrong_storage"));
            Changed.bActivated=false;
            if (!F.Store.UpsertContentPackageRecord(Changed,Error)) return false;
        }
        Published.Remove(Id); return true;
    };
    FOGOptionalPackageHost Host(F.Store,MoveTemp(C),F.Engine());
    FGuid Lease;
    TestTrue(TEXT("Begin outer gameplay transaction"),F.Store.BeginTransaction(F.Error));
    TestFalse(TEXT("Acquire may not publish beneath a caller transaction"),Host.Acquire(Root.PackageId,Lease,F.Error));
    TestTrue(TEXT("Rollback unrelated outer transaction"),F.Store.RollbackTransaction(F.Error));
    TestEqual(TEXT("No mounts beneath outer transaction"),F.MountCalls.Num(),0);
    TestTrue(TEXT("Acquire activated dependency closure"),Host.Acquire(Root.PackageId,Lease,F.Error));
    TestFalse(TEXT("Dependent lease prevents logical deactivation"),Host.Deactivate(Dep.PackageId,F.Error));
    TestFalse(TEXT("Activated closure cannot retire for replacement"),Host.RetireInactive(Dep.PackageId,F.Error));
    TestTrue(TEXT("Release live consumer"),Host.Release(Lease,F.Error));
    bRejectWithdrawal=true;
    TestFalse(TEXT("Failed registry withdrawal rolls back deactivation"),Host.Deactivate(Dep.PackageId,F.Error));
    FOGContentPackageRecord SavedRoot,SavedDep;
    TestTrue(TEXT("Read preserved root"),F.Read(Root.PackageId,SavedRoot));
    TestTrue(TEXT("Read preserved dependency"),F.Read(Dep.PackageId,SavedDep));
    TestTrue(TEXT("Root and dependency remain active"),SavedRoot.bActivated && SavedDep.bActivated);
    TestEqual(TEXT("Already withdrawn dependent publication restored"),Published.Num(),2);
    bRejectWithdrawal=false;
    bWriteDuringWithdrawal=true;
    TestFalse(TEXT("Unexpected observer write cannot join active package withdrawal"),
        Host.Deactivate(Dep.PackageId,F.Error));
    TestTrue(TEXT("Read root after rejected observer write"),F.Read(Root.PackageId,SavedRoot));
    TestTrue(TEXT("Rollback restores activation and storage, and republishes both definitions"),
        SavedRoot.bActivated && SavedRoot.StorageClass==Root.StorageClass && Published.Num()==2);
    bWriteDuringWithdrawal=false;
    TestTrue(TEXT("Deactivate entire dependent graph"),Host.Deactivate(Dep.PackageId,F.Error));
    TestTrue(TEXT("Read deactivated root"),F.Read(Root.PackageId,SavedRoot));
    TestTrue(TEXT("Read deactivated dependency"),F.Read(Dep.PackageId,SavedDep));
    TestFalse(TEXT("Both canonical records inactive"),SavedRoot.bActivated || SavedDep.bActivated);
    TestEqual(TEXT("No definitions remain published"),Published.Num(),0);
    F.bSafeUnload=false;
    TestFalse(TEXT("Physical residency may remain safely blocked"),Host.RetireInactive(Dep.PackageId,F.Error));
    TestTrue(TEXT("Blocked mount is retained"),Host.IsMounted(Root.PackageId));
    F.bSafeUnload=true;
    TestTrue(TEXT("Retire dependent-first after native references release"),Host.RetireInactive(Dep.PackageId,F.Error));
    TestFalse(TEXT("No remaining mounts"),Host.HasMountedContainers());
    TestTrue(TEXT("Explicit reactivation remains possible"),Host.Acquire(Root.PackageId,Lease,F.Error));
    TestTrue(TEXT("Release reactivated closure"),Host.Release(Lease,F.Error));
    TestTrue(TEXT("End isolated test host"),Host.UnmountAll(F.Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGTrustedPackageDependenciesTest,
    "OfflineGame.Runtime.OptionalPackages.TrustedDependencyReplacementAndIndependentActivation",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGTrustedPackageDependenciesTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!F.Open()) return false;
    FOGContentPackageRecord Dep,Independent;
    if (!F.Add(TEXT("diagnostic:optional.trusted_dep"),Dep,false,2) ||
        !F.Add(TEXT("diagnostic:optional.unrelated"),Independent,false)) return false;
    FOGContentPackageRecord Pending,Dependent;
    if (!F.Add(TEXT("diagnostic:optional.pending"),Pending,false) ||
        !F.Add(TEXT("diagnostic:optional.pending_dependent"),Dependent,false)) return false;
    Pending.DownloadState=FName(TEXT("pending"));
    if (!F.Store.UpsertContentPackageRecord(Pending,F.Error)) return false;
    TestFalse(TEXT("Direct canonical writer refuses a download still pending"),
        F.Store.SetContentPackageActivated(Pending.PackageId,true,F.Error));
    FOGPackageDependencyRecord PendingEdge;
    PendingEdge.PackageId=Dependent.PackageId;
    PendingEdge.DependencyPackageId=Pending.PackageId;
    FOGPackageManagerService Manager(F.Store);
    if (!Manager.SetDependency(PendingEdge,F.Error) ||
        !F.Trigger("UPDATE content_packages SET activated=1 WHERE package_id='diagnostic:optional.pending';"))
        return false;
    TestFalse(TEXT("Stale active flag cannot satisfy dependency download readiness"),
        Manager.ActivatePackage(Dependent.PackageId,F.Error));
    Pending.DownloadState=FName(TEXT("installed"));
    if (!F.Store.UpsertContentPackageRecord(Pending,F.Error)) return false;
    TestTrue(TEXT("Fully installed dependency allows independent activation"),
        Manager.ActivatePackage(Pending.PackageId,F.Error) && Manager.ActivatePackage(Dependent.PackageId,F.Error));
    const FString Source=FPaths::Combine(F.Root,TEXT("dependency-manifest.pak"));
    if (!WriteEmptyIndexedPak(Source)) return false;
    FOGLocallyInstalledPackageProvider Provider(FPaths::Combine(F.Root,TEXT("trusted-dependencies")));
    FOGTrustedOptionalPackageInstall Expected;
    Expected.PackageId=FOGContentId(TEXT("diagnostic:optional.trusted_root"));
    Expected.ManifestJson=TEXT("{\"dependencies\":[{\"package_id\":\"diagnostic:optional.trusted_dep\",\"minimum_version\":2}]}");
    if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Source,Expected.Sha256,F.Error)) return false;
    FString Uri;
    TestTrue(TEXT("Install records complete trusted dependencies"),Provider.InstallVerifiedPak(F.Store,Expected,Source,Uri,F.Error));
    FOGContentPackageRecord Root;
    if (!F.Read(Expected.PackageId,Root)) return false;
    TArray<FOGPackageDependencyRecord> Edges;
    TestTrue(TEXT("Read exact persisted manifest dependency"),F.Store.ListPackageDependencies(Root.PackageId,Edges,F.Error));
    TestEqual(TEXT("One dependency recorded"),Edges.Num(),1);
    if (Edges.Num()!=1) return false;
    TestTrue(TEXT("Exact minimum version preserved"),Edges[0].MinimumVersion==2 && Edges[0].DependencyPackageId==Dep.PackageId);
    auto C=Provider.MakeCallbacks(F.Store);
    FOGOptionalPackageContainer Container;
    TestTrue(TEXT("Resolve authentic native receipt"),C.ResolveContainer(Root,Container,F.Error));
    TestTrue(TEXT("Verify byte and dependency provenance"),C.VerifyArtifact(Root,Container,F.Error));
    Edges[0].MinimumVersion=99;
    TestTrue(TEXT("Simulate changed imported dependency record"),F.Store.UpsertPackageDependency(Edges[0],F.Error));
    TestFalse(TEXT("Imported graph cannot change trusted dependency authority"),C.VerifyArtifact(Root,Container,F.Error));
    TestTrue(TEXT("Unrelated package activates despite invalid optional dependency"),FOGPackageManagerService(F.Store).ActivatePackage(Independent.PackageId,F.Error));
    TestFalse(TEXT("Explicit global graph diagnostic still detects invalid edge"),FOGPackageManagerService(F.Store).ValidateDependencyGraph(F.Error));
    Expected.Version=2; Expected.ManifestJson=TEXT("{\"dependencies\":[]}");
    TestTrue(TEXT("Inactive revision replacement removes obsolete dependency edge"),Provider.InstallVerifiedPak(F.Store,Expected,Source,Uri,F.Error));
    TestTrue(TEXT("Read replacement graph"),F.Store.ListPackageDependencies(Root.PackageId,Edges,F.Error));
    TestEqual(TEXT("Old dependencies do not survive revision replacement"),Edges.Num(),0);
    TestTrue(TEXT("Read exact replacement record"),F.Read(Expected.PackageId,Root));
    TestTrue(TEXT("Resolve replacement receipt"),C.ResolveContainer(Root,Container,F.Error));
    TestTrue(TEXT("Verify replacement dependency graph"),C.VerifyArtifact(Root,Container,F.Error));
    // Player offers are derived from the native receipt ledger, not the
    // selected database revision or a forged imported package declaration.
    TArray<FOGRetainedOptionalPackageRevision> Retained;
    TestTrue(TEXT("List native retained revisions"),Provider.ListRetainedRevisions(Root,Retained,F.Error));
    TestEqual(TEXT("Both installed revisions retained"),Retained.Num(),2);
    if (Retained.Num()==2)
    {
        TestEqual(TEXT("Newest retained revision first"),Retained[0].Expected.Version,2);
        TestEqual(TEXT("Earlier retained revision second"),Retained[1].Expected.Version,1);
        TestTrue(TEXT("Both installed copies present"),Retained[0].bFilePresent && Retained[1].bFilePresent);
        TestTrue(TEXT("Earlier native dependency declaration retained"),Retained[1].Expected.ManifestJson.Contains(TEXT("minimum_version")));
    }
    auto Imported=Root;
    Imported.Version=99;
    Imported.ManifestJson=TEXT("{}");
    TestTrue(TEXT("Imported selection cannot mint a native offer"),Provider.ListRetainedRevisions(Imported,Retained,F.Error));
    TestEqual(TEXT("Imported selection leaves only actual retained versions"),Retained.Num(),2);
    TestFalse(TEXT("No invented imported revision"),Retained.ContainsByPredicate([](const auto& Offer){return Offer.Expected.Version==99;}));
    Imported.bActivated=true;
    TestFalse(TEXT("Active package cannot offer replacement revisions"),Provider.ListRetainedRevisions(Imported,Retained,F.Error));
    // Roll back to the original native revision without recopying its bytes.
    // Reconstruct its exact trusted installer decision (not imported metadata).
    FOGTrustedOptionalPackageInstall Rollback;
    Rollback.PackageId=FOGContentId(TEXT("diagnostic:optional.trusted_root"));
    Rollback.Version=1;
    Rollback.ManifestJson=TEXT("{\"dependencies\":[{\"package_id\":\"diagnostic:optional.trusted_dep\",\"minimum_version\":2}]}");
    if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Source,Rollback.Sha256,F.Error)) return false;
    FString Restored;
    TestTrue(TEXT("Select retained exact native revision"),Provider.RestoreVerifiedRevision(F.Store,Rollback,Restored,F.Error));
    FOGContentPackageRecord RestoredRecord;
    TestTrue(TEXT("Read selected rollback record"),F.Read(Rollback.PackageId,RestoredRecord));
    TestEqual(TEXT("Rollback reselects original content version"),RestoredRecord.Version,1);
    TArray<FOGPackageDependencyRecord> RestoredEdges;
    TestTrue(TEXT("Read restored dependency declaration"),F.Store.ListPackageDependencies(Rollback.PackageId,RestoredEdges,F.Error));
    TestTrue(TEXT("Rollback restores original declared dependency"),RestoredEdges.ContainsByPredicate([&](const auto& Edge)
    { return Edge.DependencyPackageId==Dep.PackageId && Edge.MinimumVersion==2; }));
    FString SameUri;
    TestTrue(TEXT("Reinstall exact retained revision without replacing its receipt"),Provider.InstallVerifiedPak(F.Store,Rollback,Source,SameUri,F.Error));
    TestTrue(TEXT("Exact reinstall reuses the authenticated file"),FPaths::IsSamePath(SameUri,Restored));
    FOGTrustedOptionalPackageInstall ForgedRollback=Rollback;
    ForgedRollback.ManifestJson=TEXT("{}");
    TestFalse(TEXT("Revision selection cannot rewrite native manifest provenance"),Provider.RestoreVerifiedRevision(F.Store,ForgedRollback,SameUri,F.Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGExactTrustedDependencyTest,
    "OfflineGame.Runtime.OptionalPackages.ExactNativeDependencyCompatibility",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGExactTrustedDependencyTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!F.Open()) return false;
    const FString Source=FPaths::Combine(F.Root,TEXT("exact-dependency.pak"));
    if (!WriteEmptyIndexedPak(Source)) return false;
    FOGLocallyInstalledPackageProvider Provider(FPaths::Combine(F.Root,TEXT("exact-dependencies")));
    FOGTrustedOptionalPackageInstall Dependency;
    Dependency.PackageId=FOGContentId(TEXT("diagnostic:optional.exact_dep"));
    Dependency.Version=2;
    Dependency.ManifestJson=TEXT("{}");
    if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Source,Dependency.Sha256,F.Error)) return false;
    FString Uri;
    if (!TestTrue(TEXT("Install dependency revision"),Provider.InstallVerifiedPak(F.Store,Dependency,Source,Uri,F.Error))) return false;
    FOGTrustedOptionalPackageInstall Root=Dependency;
    Root.PackageId=FOGContentId(TEXT("diagnostic:optional.exact_root"));
    Root.Version=1;
    Root.ManifestJson=TEXT("{\"dependencies\":[{\"package_id\":\"diagnostic:optional.exact_dep\",\"minimum_version\":1,\"exact_version\":2,\"exact_content_hash\":\"sha256:")+Dependency.Sha256+TEXT("\"}]}");
    if (!TestTrue(TEXT("Install an authored exact dependency declaration"),Provider.InstallVerifiedPak(F.Store,Root,Source,Uri,F.Error))) return false;
    FOGContentPackageRecord RootRecord,DependencyRecord;
    if (!F.Read(Root.PackageId,RootRecord) || !F.Read(Dependency.PackageId,DependencyRecord)) return false;
    auto C=Provider.MakeCallbacks(F.Store);
    FOGOptionalPackageContainer Container;
    if (!C.ResolveContainer(RootRecord,Container,F.Error)) return false;
    TestTrue(TEXT("Exact revision and content digest match"),C.VerifyArtifact(RootRecord,Container,F.Error));
    FOGContentPackageRecord Different=DependencyRecord;
    Different.Version=3;
    if (!F.Store.UpsertContentPackageRecord(Different,F.Error)) return false;
    TestFalse(TEXT("A newer minimum-compatible dependency cannot replace an exact revision"),C.VerifyArtifact(RootRecord,Container,F.Error));
    FString Managed;
    TestTrue(TEXT("Inactive artifact management does not depend on selected dependency revision"),
        Provider.ResolveVerifiedInstalledFile(F.Store,RootRecord,Managed,F.Error));
    Different=DependencyRecord;
    Different.ContentHash=TEXT("sha256:")+FString::ChrN(64,TEXT('0'));
    if (!F.Store.UpsertContentPackageRecord(Different,F.Error)) return false;
    TestFalse(TEXT("Same revision with different bytes cannot satisfy an exact digest"),C.VerifyArtifact(RootRecord,Container,F.Error));
    if (!F.Store.UpsertContentPackageRecord(DependencyRecord,F.Error)) return false;
    TestTrue(TEXT("Restoring selected exact dependency reestablishes compatibility"),C.VerifyArtifact(RootRecord,Container,F.Error));
    Root.PackageId=FOGContentId(TEXT("diagnostic:optional.invalid_pin"));
    Root.ManifestJson=TEXT("{\"dependencies\":[{\"package_id\":\"diagnostic:optional.exact_dep\",\"minimum_version\":2,\"exact_version\":1}]}");
    TestFalse(TEXT("Contradictory version pin rejected before installation"),
        Provider.InstallVerifiedPak(F.Store,Root,Source,Uri,F.Error));
    Root.ManifestJson=TEXT("{\"dependencies\":[{\"package_id\":\"diagnostic:optional.exact_dep\",\"minimum_version\":1,\"exact_content_hash\":\"invalid\"}]}");
    TestFalse(TEXT("Malformed digest rejected before installation"),
        Provider.InstallVerifiedPak(F.Store,Root,Source,Uri,F.Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGWorldRegionManifestTest,
    "OfflineGame.World.Packages.CanonicalLocationMappings",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGWorldRegionManifestTest::RunTest(const FString&)
{
    const FString Row=TEXT("{\"location_id\":\"62db5fe8-7124-4f90-b65c-c79fa84683ca\",\"level\":\"/Game/NoWorld/Packages/Independent/Region.Region\"}");
    TArray<FOGPackagedWorldRegion> Regions; FString Error;
    TestTrue(TEXT("Optional map uses a canonical location mapping"),
        FOGWorldRegionManifest::Parse(TEXT("{\"world_regions\":[")+Row+TEXT("]}"),Regions,Error));
    TestEqual(TEXT("Exactly one mapping"),Regions.Num(),1);
    TestFalse(TEXT("Duplicate canonical location is ambiguous"),
        FOGWorldRegionManifest::Parse(TEXT("{\"world_regions\":[")+Row+TEXT(",")+Row+TEXT("]}"),Regions,Error));
    FString Outside=Row.Replace(TEXT("/Game/NoWorld/Packages/Independent/"),TEXT("/Game/Maps/"));
    TestFalse(TEXT("Cannot claim a base-application map"),
        FOGWorldRegionManifest::Parse(TEXT("{\"world_regions\":[")+Outside+TEXT("]}"),Regions,Error));
    TestTrue(TEXT("Non-World package can omit map mappings"),FOGWorldRegionManifest::Parse(TEXT("{}"),Regions,Error));
    FOGContentId Release;
    const FString Link=TEXT("{\"director_first_release_content_id\":\"diagnostic:release.region\",\"world_regions\":[")+
        Row+TEXT("]}");
    TestTrue(TEXT("Map-only manifest retains the exact authored Director association"),
        FOGWorldRegionManifest::Parse(Link,Regions,Error,&Release));
    TestTrue(TEXT("First release is parsed as the canonical content identity, not a package alias"),
        Release==FOGContentId(TEXT("diagnostic:release.region")));
    const FString Bundle=TEXT("/Game/NoWorld/Packages/Independent/Bundle.Bundle");
    const FString Definitions=TEXT("{\"director_first_release_content_id\":\"diagnostic:release.region\",\"definition_bundles\":[\"")+Bundle+TEXT("\"]}");
    TestTrue(TEXT("A definition-only package may have an exact Director first release"),
        FOGWorldRegionManifest::Parse(Definitions,Regions,Error,&Release) && Regions.IsEmpty() && Release.IsValid());
    const FString Mixed=Link.LeftChop(1)+TEXT(",\"definition_bundles\":[\"")+Bundle+TEXT("\"]}");
    TestTrue(TEXT("Mixed definitions and maps share the authenticated release"),
        FOGWorldRegionManifest::Parse(Mixed,Regions,Error,&Release) && Regions.Num()==1 && Release.IsValid());
    TestFalse(TEXT("First release association without any content root gives no package admission"),
        FOGWorldRegionManifest::Parse(TEXT("{\"director_first_release_content_id\":\"diagnostic:release.region\"}"),
            Regions,Error,&Release));
    TestFalse(TEXT("Failed manifest clears the output association"),Release.IsValid());

    TestTrue(TEXT("No invented location"),Regions.IsEmpty());
    return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOptionalExplicitActivationCutoffTest,
    "OfflineGame.Runtime.OptionalPackages.ExplicitActivationCutoffPersistsAndBlocksDependencies",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGOptionalExplicitActivationCutoffTest::RunTest(const FString&)
{
    FOptionalFixture F; FOGContentPackageRecord Root,Dep;
    if (!F.Open() || !F.Add(TEXT("diagnostic:cutoff.root"),Root) ||
        !F.Add(TEXT("diagnostic:cutoff.dependency"),Dep)) return false;
    FOGPackageDependencyRecord Edge;
    Edge.PackageId=Root.PackageId; Edge.DependencyPackageId=Dep.PackageId;
    if (!F.Store.UpsertPackageDependency(Edge,F.Error)) return false;
    {
        FOGOptionalPackageHost Host(F.Store,F.Callbacks(),F.Engine());
        FGuid Lease;
        if (!Host.Acquire(Root.PackageId,Lease,F.Error) || !Host.Release(Lease,F.Error)) return false;
        TestTrue(TEXT("Explicit dependency withdrawal commits cutoff and dependent deactivation"),
            Host.DeactivateForUser(Dep.PackageId,F.Error,20));
        TestFalse(TEXT("Ordinary reacquisition cannot override user withdrawal"),
            Host.Acquire(Dep.PackageId,Lease,F.Error));
        TestFalse(TEXT("Explicit parent selection cannot override its dependency's withdrawal"),
            Host.AcquireForUser(Root.PackageId,Lease,F.Error,21));
        if (!Host.UnmountAll(F.Error)) return false;
    }
    F.Store.Close();
    if (!F.Store.Open(F.DatabasePath,F.Error)) return false;
    FOGOptionalPackageHost Restored(F.Store,F.Callbacks(),F.Engine());
    FGuid Lease;
    bool Suppressed=false; int64 Tick=-1;
    TestTrue(TEXT("User cutoff travels with the canonical World and keeps its exact chronology"),
        FOGPackageManagerService(F.Store).ReadUserActivationCutoff(Dep.PackageId,Suppressed,Tick,F.Error) &&
        Suppressed && Tick==20);
    TestFalse(TEXT("Restart and automatic publication cannot reactivate the cutoff"),
        Restored.Acquire(Root.PackageId,Lease,F.Error));
    F.RejectMount=Dep.InstallUri;
    TestFalse(TEXT("Failed explicit activation preserves the durable cutoff"),
        Restored.AcquireForUser(Dep.PackageId,Lease,F.Error,22));
    TestTrue(TEXT("Cutoff remains after the rejected activation"),
        FOGPackageManagerService(F.Store).ReadUserActivationCutoff(Dep.PackageId,Suppressed,Tick,F.Error) && Suppressed);
    F.RejectMount.Reset();
    if (!TestTrue(TEXT("Explicitly selecting the withdrawn dependency lifts its own cutoff"),
        Restored.AcquireForUser(Dep.PackageId,Lease,F.Error,23)) || !Restored.Release(Lease,F.Error)) return false;
    TestTrue(TEXT("Successful activation atomically records the new intent"),
        FOGPackageManagerService(F.Store).ReadUserActivationCutoff(Dep.PackageId,Suppressed,Tick,F.Error) &&
        !Suppressed && Tick==23);
    if (!Restored.Acquire(Root.PackageId,Lease,F.Error) || !Restored.Release(Lease,F.Error)) return false;
    return Restored.UnmountAll(F.Error);
}



IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOptionalNativePublicationBoundaryTest,
    "OfflineGame.Runtime.OptionalPackages.NativeMountAndAssetPublicationBoundary",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGOptionalNativePublicationBoundaryTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!F.Open()) return false;
    FOGContentPackageRecord Dep,Root;
    if (!F.Add(TEXT("diagnostic:boundary.dep"),Dep) || !F.Add(TEXT("diagnostic:boundary.root"),Root)) return false;
    FOGPackageDependencyRecord Edge;
    Edge.PackageId=Root.PackageId; Edge.DependencyPackageId=Dep.PackageId;
    if (!F.Store.UpsertPackageDependency(Edge,F.Error)) return false;
    auto C=F.Callbacks();
    TSet<FOGContentId> Published;
    bool DropDependency=true,ReleaseDuringAccess=false;
    FOGOptionalAssetRuntime* Loader=nullptr;
    C.StillPhysicallyMounted=[&](const FOGContentId&,const FString& Path)
    { return F.Mounted.Contains(Path); };
    C.ConfirmsPhysicalMountAbsent=[&](const FOGContentId&,const FString& Path)
    { return !F.Mounted.Contains(Path); };
    C.AdmitContent=[&](const auto& Record,const auto&,const auto&,FString&)
    {
        Published.Add(Record.PackageId);
        if (DropDependency && Record.PackageId==Root.PackageId) F.Mounted.Remove(Dep.InstallUri);
        return true;
    };
    C.WithdrawContent=[&](const auto& Id,FString&) { Published.Remove(Id); return true; };
    C.ValidateAssetAccess=[&](const auto&,const auto&,FString&)
    {
        if (ReleaseDuringAccess && Loader) Loader->ReleaseAll();
        return true;
    };
    FOGOptionalPackageHost Host(F.Store,MoveTemp(C),F.Engine());
    FGuid Lease;
    TestFalse(TEXT("Late native dependency loss prevents canonical activation"),Host.Acquire(Root.PackageId,Lease,F.Error));
    TestFalse(TEXT("No lease granted for incomplete native closure"),Lease.IsValid());
    FOGContentPackageRecord Read;
    TestTrue(TEXT("Root remains logically inactive"),F.Read(Root.PackageId,Read) && !Read.bActivated);
    TestTrue(TEXT("Dependency remains logically inactive"),F.Read(Dep.PackageId,Read) && !Read.bActivated);
    TestTrue(TEXT("Failed publication is withdrawn"),Published.IsEmpty());
    TestFalse(TEXT("Failed fixture closure retains no leases"),Host.HasOutstandingLeases());
    DropDependency=false;
    FOGOptionalAssetRuntime Assets(F.Store,&Host);
    Loader=&Assets;
    TStrongObjectPtr<UObject> Existing(NewObject<USoundClass>(GetTransientPackage()));
    FOGOptionalAssetReference Ref{Root.PackageId,FSoftObjectPath(Existing.Get())};
    UObject* Asset=nullptr;
    ReleaseDuringAccess=true;
    TestFalse(TEXT("Release during in-flight access prevents native asset publication"),Assets.ActivateAndLoad(Ref,Asset,F.Error));
    TestNull(TEXT("Cancelled asset acquisition publishes no pointer"),Asset);
    TestFalse(TEXT("Cancelled acquisition releases its pending container lease"),Host.HasOutstandingLeases());
    ReleaseDuringAccess=false;
    if (!TestTrue(TEXT("Exact closure can be acquired on a clean retry"),Assets.ActivateAndLoad(Ref,Asset,F.Error))) return false;
    TestTrue(TEXT("Exact live cached reference is valid"),Assets.ValidateResident(Ref,Asset,F.Error));
    ReleaseDuringAccess=true;
    TestFalse(TEXT("Release during cached ownership validation cannot return stale success"),Assets.ValidateResident(Ref,Asset,F.Error));
    TestFalse(TEXT("Released cache has no remaining container lease"),Host.HasOutstandingLeases());
    ReleaseDuringAccess=false;
    TestTrue(TEXT("Isolated mounts can be retired safely"),Host.UnmountAll(F.Error));
    return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGOptionalForwardLocationCustodyTest,
    "OfflineGame.Runtime.OptionalPackages.ForwardRevisionPreservesCanonicalLocations",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGOptionalForwardLocationCustodyTest::RunTest(const FString&)
{
    FOptionalFixture F;
    if (!F.Open()) return false;
    const FString Root=FPaths::Combine(F.Root,TEXT("native-location-authority"));
    const FString Source=FPaths::Combine(F.Root,TEXT("native-location.pak"));
    if (!WriteEmptyIndexedPak(Source)) return false;
    FOGLocallyInstalledPackageProvider Provider(Root);
    FOGTrustedOptionalPackageInstall Expected;
    Expected.PackageId=FOGContentId(TEXT("diagnostic:optional.location_revision"));
    if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Source,Expected.Sha256,F.Error)) return false;
    FString Uri;
    if (!Provider.InstallVerifiedPak(F.Store,Expected,Source,Uri,F.Error)) return false;
    FOGContentPackageRecord Old;
    if (!F.Read(Expected.PackageId,Old)) return false;
    const FString Key=Old.PackageId.ToString()+TEXT("|")+FString::FromInt(Old.Version)+TEXT("|")+Old.ContentHash;
    const FString ReceiptPath=FPaths::Combine(Root,TEXT("Receipts"),FMD5::HashAnsiString(*Key)+TEXT(".json"));
    FString Original;
    TSharedPtr<FJsonObject> Receipt;
    if (!FFileHelper::LoadFileToString(Original,*ReceiptPath) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Original),Receipt) || !Receipt) return false;
    // Simulate a historically authenticated mapping for the guard, not a
    // real cooked map. The original bytes deliberately contain no map.
    Old.ManifestJson=TEXT("{\"world_regions\":[{\"location_id\":\"62db5fe8-7124-4f90-b65c-c79fa84683ca\",\"level\":\"/Game/NoWorld/Packages/Independent/Region.Region\"}]}");
    Receipt->SetStringField(TEXT("manifest"),Old.ManifestJson);
    FString Bound;
    if (!FJsonSerializer::Serialize(Receipt.ToSharedRef(),TJsonWriterFactory<>::Create(&Bound)) ||
        !FFileHelper::SaveStringToFile(Bound,*ReceiptPath) ||
        !F.Store.UpsertContentPackageRecord(Old,F.Error)) return false;
    auto Next=Expected; Next.Version=2;
    TestFalse(TEXT("Forward update cannot remove a receipted canonical location"),
        Provider.InstallVerifiedPak(F.Store,Next,Source,Uri,F.Error));
    TestTrue(TEXT("Location guard runs before opening the candidate Pak"),
        F.Error.Contains(TEXT("Existing canonical World location removed")));
    TestTrue(TEXT("Rejected forward update publishes no URI"),Uri.IsEmpty());
    TestFalse(TEXT("Retained selection uses the same canonical location guard"),
        Provider.RestoreVerifiedRevision(F.Store,Next,Uri,F.Error));
    TestTrue(TEXT("Retained selection reports the actual location conflict"),
        F.Error.Contains(TEXT("Existing canonical World location removed")));
    FOGContentPackageRecord Still;
    TestTrue(TEXT("Rejected update leaves the original selected revision intact"),
        F.Read(Old.PackageId,Still) && Still.Version==Old.Version &&
        Still.ManifestJson==Old.ManifestJson && Still.ContentHash==Old.ContentHash);
    // An imported row with the same mapping but without matching native
    // custody must not be able to veto a valid independent install.
    if (!FFileHelper::SaveStringToFile(Original,*ReceiptPath)) return false;
    TestTrue(TEXT("Unauthenticated imported mapping cannot veto independent installation"),
        Provider.InstallVerifiedPak(F.Store,Next,Source,Uri,F.Error));
    return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGSignedNativeRevisionTransitionTest,
    "OfflineGame.Runtime.OptionalPackages.SignedPriorRevisionAndReopenedReceipt",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGSignedNativeRevisionTransitionTest::RunTest(const FString&)
{
    // Signature parsing is exercised separately with real Ed25519. This
    // diagnostic supplies its verified-decision shape to the actual receipt
    // and canonical transaction path using two isolated real Pak indexes.
    FOptionalFixture F;
    if (!F.Open()) return false;
    const FString Root=FPaths::Combine(F.Root,TEXT("signed-transition"));
    const FString Source1=FPaths::Combine(F.Root,TEXT("signed-v1.pak"));
    const FString Source2=FPaths::Combine(F.Root,TEXT("signed-v2.pak"));
    if (!WriteEmptyIndexedPak(Source1) ||
        !WriteEmptyIndexedPak(Source2,FPaths::ProjectContentDir()/TEXT("NoWorld/Packages/"))) return false;
    FOGLocallyInstalledPackageProvider Provider(Root);
    FOGTrustedOptionalPackageInstall First;
    First.PackageId=FOGContentId(TEXT("diagnostic:optional.signed_transition"));
    First.bAuthenticatedDelivery=true;
    if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Source1,First.Sha256,F.Error)) return false;
    FString Uri1,Uri2;
    if (!TestTrue(TEXT("Initial signed decision installs absent package"),
        Provider.InstallVerifiedPak(F.Store,First,Source1,Uri1,F.Error))) return false;
    auto Next=First; Next.Version=2;
    if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Source2,Next.Sha256,F.Error) ||
        !TestNotEqual(TEXT("Distinct indexed Pak revisions"),Next.Sha256,First.Sha256)) return false;
    TestFalse(TEXT("Initial signature cannot authorize an arbitrary forward replacement"),
        Provider.InstallVerifiedPak(F.Store,Next,Source2,Uri2,F.Error));
    TestTrue(TEXT("Mismatched transition fails before publication"),Uri2.IsEmpty());
    Next.PreviousVersion=First.Version;
    Next.PreviousSha256=FString::ChrN(64,TEXT('f'));
    Next.PreviousManifestSha256=TEXT("44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a");
    TestFalse(TEXT("Different prior Pak digest cannot authorize update"),
        Provider.InstallVerifiedPak(F.Store,Next,Source2,Uri2,F.Error));
    Next.PreviousSha256=First.Sha256;
    const FString CorrectManifest=Next.PreviousManifestSha256;
    Next.PreviousManifestSha256=FString::ChrN(64,TEXT('a'));
    TestFalse(TEXT("Different prior manifest digest cannot authorize update"),
        Provider.InstallVerifiedPak(F.Store,Next,Source2,Uri2,F.Error));
    TestTrue(TEXT("Rejection identifies exact manifest mismatch"),F.Error.Contains(TEXT("prior manifest")));
    FOGContentPackageRecord Selected;
    TestTrue(TEXT("Refusal leaves original selection intact"),F.Read(First.PackageId,Selected) &&
        Selected.Version==First.Version && Selected.ContentHash==TEXT("sha256:")+First.Sha256);
    Next.PreviousManifestSha256=CorrectManifest;
    if (!TestTrue(TEXT("Exact prior receipt and manifest permit independently signed update"),
        Provider.InstallVerifiedPak(F.Store,Next,Source2,Uri2,F.Error))) return false;
    TestTrue(TEXT("Previous payload remains retained"),IFileManager::Get().FileExists(*Uri1));
    TestTrue(TEXT("New revision has separate exact bytes"),IFileManager::Get().FileExists(*Uri2) &&
        !FPaths::IsSamePath(Uri1,Uri2));

    F.Store.Close();
    if (!F.Store.Open(F.DatabasePath,F.Error)) return false;
    FOGLocallyInstalledPackageProvider Reopened(Root);
    TestTrue(TEXT("Restart reopens exact selected revision"),F.Read(Next.PackageId,Selected) &&
        Selected.Version==Next.Version && Selected.ContentHash==TEXT("sha256:")+Next.Sha256);
    FString Repair;
    TestFalse(TEXT("Wrong source bytes cannot repair selected revision"),
        Reopened.InstallVerifiedPak(F.Store,Next,Source1,Repair,F.Error));
    TestTrue(TEXT("Exact signed repair after reopen reuses native custody"),
        Reopened.InstallVerifiedPak(F.Store,Next,Source2,Repair,F.Error) && FPaths::IsSamePath(Repair,Uri2));
    TestFalse(TEXT("Old initial delivery cannot act as implicit rollback"),
        Reopened.InstallVerifiedPak(F.Store,First,Source1,Repair,F.Error));
    TestTrue(TEXT("Explicit retained selection can roll back exact previous native receipt"),
        Reopened.RestoreVerifiedRevision(F.Store,First,Repair,F.Error) && FPaths::IsSamePath(Repair,Uri1));
    TestTrue(TEXT("Canonical row retains same package ID and original exact revision"),
        F.Read(First.PackageId,Selected) && Selected.Version==First.Version &&
        Selected.ContentHash==TEXT("sha256:")+First.Sha256);
    return true;
}

#endif
