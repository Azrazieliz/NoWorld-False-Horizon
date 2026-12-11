#include "Persistence/OGRecoveryCatalogService.h"
#include "Persistence/OGSQLiteWorldStore.h"
#include "Persistence/OGSnapshotService.h"
#include "Progression/OGGrandConvergenceService.h"
#include "Progression/OGGrandConvergenceDefinition.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Characters/OGCharacterSourceDefinition.h"
#include "Content/OGDefinitionLibrary.h"
#include "UObject/Package.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"
#include "Runtime/OGManifestationManagementService.h"
#include "Runtime/OGPackageManagerService.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "Runtime/OGReportService.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "sqlite/sqlite3.h"

namespace
{
FString Make0014TestDirectory()
{
    return FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("Automation"),
        FGuid::NewGuid().ToString(EGuidFormats::Digits));
}

bool Persist0014Entity(
    FOGSQLiteWorldStore& Store,
    const FOGEntityId& Id,
    FName Kind,
    FString& Error)
{
    return Store.UpsertEntity(
        Id,
        Kind,
        0,
        TEXT("{}"),
        Error);
}

bool Persist0014Manifestation(
    FOGSQLiteWorldStore& Store,
    const FOGEntityId& ManifestationId,
    const FOGEntityId& RulerId,
    const FOGContentId& IdentityId,
    const FOGContentId& VersionId,
    int32 Ordinal,
    FString& Error)
{
    FOGCharacterManifestationRecord Manifestation;
    Manifestation.ManifestationId = ManifestationId;
    Manifestation.OwningRulerId = RulerId;
    Manifestation.IdentityId = IdentityId;
    Manifestation.ActiveVersionId = VersionId;
    Manifestation.Level = 1;
    Manifestation.AcquisitionWorldTick = 10 + Ordinal;
    Manifestation.AcquisitionOrdinal = Ordinal;
    Manifestation.LifecycleState = FName(TEXT("active"));
    return Store.UpsertCharacterManifestation(
        Manifestation,
        Manifestation.AcquisitionWorldTick,
        Error);
}

bool MaxReinforce0014(
    FOGSQLiteWorldStore& Store,
    const FOGEntityId& ManifestationId,
    FString& Error)
{
    FOGManifestationReinforcementRecord State;
    State.ManifestationId = ManifestationId;
    State.ReinforcementState = FName(TEXT("max_reinforced"));
    State.bMaxReinforced = true;
    State.UpdatedWorldTick = 20;
    return Store.UpsertManifestationReinforcement(
        State,
        Error);
}

bool ReadEventPayload0014(
    const FString& DatabasePath,
    const FOGEntityId& EventId,
    FString& OutPayload,
    FString& OutError)
{
    OutPayload.Reset();
    OutError.Reset();

    sqlite3* Database = nullptr;
    FTCHARToUTF8 PathUtf8(*DatabasePath);
    if (sqlite3_open_v2(
            PathUtf8.Get(),
            &Database,
            SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX,
            nullptr) != SQLITE_OK ||
        !Database)
    {
        OutError = TEXT("Failed to open test database read-only.");
        if (Database) sqlite3_close_v2(Database);
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT payload_json FROM world_events WHERE event_id = ?;";
    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = TEXT("Failed to prepare source-event read.");
        sqlite3_close_v2(Database);
        return false;
    }

    FTCHARToUTF8 IdUtf8(*EventId.ToString());
    sqlite3_bind_text(
        Statement,
        1,
        IdUtf8.Get(),
        IdUtf8.Length(),
        SQLITE_TRANSIENT);

    const int32 Step = sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        const unsigned char* Text = sqlite3_column_text(Statement, 0);
        OutPayload = Text
            ? UTF8_TO_TCHAR(reinterpret_cast<const char*>(Text))
            : FString();
    }
    else
    {
        OutError = TEXT("Source world event was not found.");
    }

    sqlite3_finalize(Statement);
    sqlite3_close_v2(Database);
    return Step == SQLITE_ROW;
}

class FOGTestAndroidNotificationBridge final
    : public IOGAndroidNotificationBridge
{
public:
    bool bCalled = false;

    virtual bool ProjectNotification(
        const FOGReportRecord& Report,
        const FOGReportDeliveryRecord& Delivery,
        FString& OutPlatformNotificationId,
        FString& OutError) override
    {
        OutError.Reset();
        bCalled =
            Report.ReportId.IsValid() &&
            Delivery.Channel ==
                FName(TEXT("android_notification"));
        OutPlatformNotificationId =
            TEXT("test-notification-001");
        return bCalled;
    }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGPackageDependencyLifecycleTest,
    "OfflineGame.Runtime.Packages.MinimumVersionsCyclesAndActivation",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGPackageDependencyLifecycleTest::RunTest(
    const FString& Parameters)
{
    const FString Directory = Make0014TestDirectory();
    const FString DatabasePath = FPaths::Combine(Directory, TEXT("packages.db"));
    IFileManager::Get().MakeDirectory(*Directory, true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(TEXT("Open schema-14 database"), Store.Open(DatabasePath, Error));
    TestEqual(TEXT("Schema version is current"), Store.GetSchemaVersion(Error), FOGSQLiteWorldStore::LatestSchemaVersion());

    FOGPackageManagerService Packages(Store);

    FOGContentPackageRecord Core;
    Core.PackageId = FOGContentId(TEXT("test:package.core"));
    Core.Version = 1;
    Core.ContentHash = TEXT("hash-core-v1");
    Core.bInstalled = true;
    Core.bValidated = true;
    Core.DownloadState = FName(TEXT("installed"));

    FOGContentPackageRecord Expansion;
    Expansion.PackageId = FOGContentId(TEXT("test:package.expansion"));
    Expansion.Version = 1;
    Expansion.ContentHash = TEXT("hash-expansion-v1");
    Expansion.bInstalled = true;
    Expansion.bValidated = true;
    Expansion.DownloadState = FName(TEXT("installed"));

    TestTrue(TEXT("Register core package"), Packages.RegisterPackage(Core, Error));
    TestTrue(TEXT("Register expansion package"), Packages.RegisterPackage(Expansion, Error));
    TestTrue(TEXT("Activate dependency root"), Packages.ActivatePackage(Core.PackageId, Error));

    FOGPackageDependencyRecord TooNew;
    TooNew.PackageId = Expansion.PackageId;
    TooNew.DependencyPackageId = Core.PackageId;
    TooNew.MinimumVersion = 2;
    TestFalse(
        TEXT("Dependency minimum version is enforced transactionally"),
        Packages.SetDependency(
            TooNew,
            Error));

    TArray<FOGPackageDependencyRecord> Dependencies;
    TestTrue(
        TEXT("Read dependencies after rejected minimum"),
        Store.ListPackageDependencies(
            Expansion.PackageId,
            Dependencies,
            Error));
    TestTrue(
        TEXT("Rejected dependency was rolled back"),
        Dependencies.IsEmpty());

    Core.Version = 2;
    Core.ContentHash = TEXT("hash-core-v2");
    TestTrue(TEXT("Update core package to required version"), Packages.RegisterPackage(Core, Error));
    TestTrue(TEXT("Updated package must be reactivated"), Packages.ActivatePackage(Core.PackageId, Error));

    FOGPackageDependencyRecord ValidDependency = TooNew;
    TestTrue(TEXT("Accept satisfiable dependency"), Packages.SetDependency(ValidDependency, Error));
    TestTrue(TEXT("Activate expansion after ready dependency"), Packages.ActivatePackage(Expansion.PackageId, Error));

    TestTrue(
        TEXT("Deactivating dependency root succeeds"),
        Packages.DeactivatePackage(
            Core.PackageId,
            Error));

    bool bPackageFound = false;
    FOGContentPackageRecord PersistedPackage;
    TestTrue(
        TEXT("Read dependent after root deactivation"),
        Store.TryReadContentPackageRecord(
            Expansion.PackageId,
            bPackageFound,
            PersistedPackage,
            Error));
    TestTrue(
        TEXT("Dependent package remains registered"),
        bPackageFound);
    TestFalse(
        TEXT("Dependent package is transitively deactivated"),
        PersistedPackage.bActivated);

    TestTrue(
        TEXT("Reactivate dependency root"),
        Packages.ActivatePackage(
            Core.PackageId,
            Error));
    TestTrue(
        TEXT("Reactivate dependent"),
        Packages.ActivatePackage(
            Expansion.PackageId,
            Error));

    Core.Version = 3;
    Core.ContentHash = TEXT("hash-core-v3");
    TestTrue(
        TEXT("Updating an active dependency invalidates activation"),
        Packages.RegisterPackage(
            Core,
            Error));

    bPackageFound = false;
    PersistedPackage = FOGContentPackageRecord();
    TestTrue(
        TEXT("Read dependent after dependency update"),
        Store.TryReadContentPackageRecord(
            Expansion.PackageId,
            bPackageFound,
            PersistedPackage,
            Error));
    TestTrue(
        TEXT("Dependent remains registered after dependency update"),
        bPackageFound);
    TestFalse(
        TEXT("Dependent is deactivated after dependency update"),
        PersistedPackage.bActivated);

    TestTrue(
        TEXT("Re-activate updated dependency root"),
        Packages.ActivatePackage(
            Core.PackageId,
            Error));
    TestTrue(
        TEXT("Re-activate dependent after updated root"),
        Packages.ActivatePackage(
            Expansion.PackageId,
            Error));

    FOGPackageDependencyRecord Tightened = ValidDependency;
    Tightened.MinimumVersion = 3;
    TestTrue(
        TEXT("Changing an active package dependency invalidates its activation proof"),
        Packages.SetDependency(
            Tightened,
            Error));

    bPackageFound = false;
    PersistedPackage = FOGContentPackageRecord();
    TestTrue(
        TEXT("Read package after dependency change"),
        Store.TryReadContentPackageRecord(
            Expansion.PackageId,
            bPackageFound,
            PersistedPackage,
            Error));
    TestTrue(
        TEXT("Package remains registered after dependency change"),
        bPackageFound);
    TestFalse(
        TEXT("Package is deactivated after dependency change"),
        PersistedPackage.bActivated);

    TestTrue(
        TEXT("Re-activate package after dependency change is satisfied"),
        Packages.ActivatePackage(
            Expansion.PackageId,
            Error));

    FOGPackageDependencyRecord Cycle;
    Cycle.PackageId = Core.PackageId;
    Cycle.DependencyPackageId = Expansion.PackageId;
    Cycle.MinimumVersion = 1;
    TestFalse(
        TEXT("Dependency cycle is rejected"),
        Packages.SetDependency(
            Cycle,
            Error));
    TestTrue(
        TEXT("Cycle rejection leaves graph valid"),
        Packages.ValidateDependencyGraph(
            Error));

    FString ValidationReport;
    TestTrue(
        TEXT("Application validator accepts dependency-ready package graph"),
        Store.RunApplicationValidation(
            ValidationReport,
            Error));

    TestTrue(
        TEXT("Inject active-package dependency corruption for validator proof"),
        Store.ExecuteSql(
            FString::Printf(
                TEXT("UPDATE content_packages SET activated = 0 WHERE package_id = '%s';"),
                *Core.PackageId.ToString()),
            Error));
    TestFalse(
        TEXT("Application validator rejects active package with inactive dependency"),
        Store.RunApplicationValidation(
            ValidationReport,
            Error));

    TestTrue(
        TEXT("Restore dependency activation through package manager"),
        Packages.ActivatePackage(
            Core.PackageId,
            Error));
    TestTrue(
        TEXT("Application validator returns green after package graph repair"),
        Store.RunApplicationValidation(
            ValidationReport,
            Error));

    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGReportProjectionTest,
    "OfflineGame.Runtime.Reports.AcknowledgementAndAndroidProjectionDoNotRewriteWorldEvent",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGReportProjectionTest::RunTest(
    const FString& Parameters)
{
    const FString Directory = Make0014TestDirectory();
    const FString DatabasePath = FPaths::Combine(Directory, TEXT("reports.db"));
    IFileManager::Get().MakeDirectory(*Directory, true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(TEXT("Open database"), Store.Open(DatabasePath, Error));

    const FOGEntityId OwnerId = FOGEntityId::NewId();
    TestTrue(TEXT("Persist Report owner"), Persist0014Entity(Store, OwnerId, FName(TEXT("ruler")), Error));

    FOGWorldEvent SourceEvent;
    SourceEvent.EventId = FOGEntityId::NewId();
    SourceEvent.EventType = FName(TEXT("territory.raid_detected"));
    SourceEvent.WorldTick = 100;
    SourceEvent.PrimaryEntity = OwnerId;
    SourceEvent.PayloadJson = TEXT("{\"immutable_source\":\"raid_alpha\"}");
    TestTrue(TEXT("Persist source world event"), Store.AppendWorldEvent(SourceEvent, Error));

    bool bSourceBeforeFound = false;
    FOGWorldEvent SourceBefore;
    TestTrue(
        TEXT("Read source event before Report projection"),
        Store.TryReadWorldEvent(
            SourceEvent.EventId,
            bSourceBeforeFound,
            SourceBefore,
            Error));
    TestTrue(TEXT("Source event exists before Report projection"), bSourceBeforeFound);
    const FString PayloadBefore = SourceBefore.PayloadJson;

    FOGReportService Reports(Store);
    FOGEntityId ReportId;
    TestTrue(
        TEXT("Create Report projection"),
        Reports.CreateReport(
            OwnerId,
            SourceEvent.EventId,
            FName(TEXT("threat")),
            90,
            101,
            TEXT("{\"summary\":\"raid detected\"}"),
            ReportId,
            Error));
    TestTrue(TEXT("Acknowledge Report"), Reports.AcknowledgeReport(ReportId, 102, Error));

    FOGWorldEvent FutureSource = SourceEvent;
    FutureSource.EventId = FOGEntityId::NewId();
    FutureSource.WorldTick = 103;
    TestTrue(TEXT("Persist another source event"), Store.AppendWorldEvent(FutureSource, Error));
    FOGEntityId RetroactiveReport;
    TestFalse(TEXT("Report cannot precede its real source"),
        Reports.CreateReport(OwnerId, FutureSource.EventId, TEXT("threat"), 90, 101, TEXT("{}"),
            RetroactiveReport, Error));

    bool bReportFound = false;
    FOGReportRecord ExistingReport;
    TestTrue(TEXT("Read acknowledgement record"), Store.TryReadReport(ReportId, bReportFound, ExistingReport, Error));
    if (!TestTrue(TEXT("Report exists"), bReportFound)) return false;

    bool bEntityFound = false;
    int64 RevisionBefore = INDEX_NONE;
    FName EntityKind;
    FString EntityJson;
    TestTrue(TEXT("Read Report entity before rejected child operation"),
        Store.TryReadEntity(ReportId, bEntityFound, EntityKind, EntityJson, RevisionBefore, Error));
    const FOGEntityId OtherOwner = FOGEntityId::NewId();
    if (!Persist0014Entity(Store, OtherOwner, TEXT("ruler"), Error)) return false;
    if (!TestTrue(TEXT("Begin outer transaction"), Store.BeginTransaction(Error))) return false;
    FOGReportRecord Forged = ExistingReport;
    Forged.OwnerEntityId = OtherOwner;
    TestFalse(TEXT("Raw report writer cannot move history to another recipient"), Store.UpsertReport(Forged, 101, Error));
    Forged = ExistingReport;
    Forged.ReportId = OtherOwner;
    TestFalse(TEXT("Raw report writer cannot occupy an existing Ruler ID"), Store.UpsertReport(Forged, 101, Error));
    Forged = ExistingReport;
    Forged.SourceWorldEventId = FOGEntityId();
    TestFalse(TEXT("Raw writer cannot clear the original source"), Store.UpsertReport(Forged, 101, Error));
    Forged = ExistingReport;
    Forged.bAcknowledged = false;
    TestFalse(TEXT("Raw writer cannot clear a recorded acknowledgement"), Store.UpsertReport(Forged, 101, Error));
    TestFalse(TEXT("Raw writer cannot rewind acknowledgement"), Reports.AcknowledgeReport(ReportId, 101, Error));
    TestTrue(TEXT("Outer transaction is still valid"), Store.CommitTransaction(Error));

    int64 RevisionAfter = INDEX_NONE;
    TestTrue(TEXT("Read Report entity after rejected child operations"),
        Store.TryReadEntity(ReportId, bEntityFound, EntityKind, EntityJson, RevisionAfter, Error));
    TestEqual(TEXT("Rejected Reports leave the generic entity revision unchanged"), RevisionAfter, RevisionBefore);
    TestTrue(TEXT("Read Report after rejected child operations"),
        Store.TryReadReport(ReportId, bReportFound, ExistingReport, Error));
    TestEqual(TEXT("Stored source remains the original event"), ExistingReport.SourceWorldEventId, SourceEvent.EventId);
    TestEqual(TEXT("Original recipient remains bound"), ExistingReport.OwnerEntityId, OwnerId);
    TestTrue(TEXT("Read the unmodified foreign Ruler"),
        Store.TryReadEntity(OtherOwner, bEntityFound, EntityKind, EntityJson, RevisionAfter, Error));
    TestTrue(TEXT("The foreign Ruler was not overwritten"), bEntityFound && EntityKind == TEXT("ruler"));
    TestTrue(TEXT("Acknowledgement remains persisted at its causal tick"),
        ExistingReport.bAcknowledged && ExistingReport.AcknowledgedWorldTick == 102);

    FOGTestAndroidNotificationBridge Bridge;
    TestTrue(
        TEXT("Project Report to Android notification bridge"),
        Reports.DeliverAndroidProjection(
            ReportId,
            FName(TEXT("redacted")),
            TEXT("2026-10-05T10:00:00Z"),
            TEXT("2026-10-05T10:00:01Z"),
            Bridge,
            Error));
    TestTrue(TEXT("Android bridge was invoked"), Bridge.bCalled);

    bool bFound = false;
    FOGReportDeliveryRecord Delivery;
    TestTrue(
        TEXT("Read persisted Android delivery projection"),
        Store.TryReadReportDelivery(
            ReportId,
            FName(TEXT("android_notification")),
            bFound,
            Delivery,
            Error));
    TestTrue(TEXT("Delivery projection exists"), bFound);
    TestEqual(TEXT("Delivery is marked delivered"), Delivery.State, FName(TEXT("delivered")));
    TestEqual(TEXT("Platform notification ID is retained"), Delivery.PlatformNotificationId, FString(TEXT("test-notification-001")));

    bool bSourceAfterFound = false;
    FOGWorldEvent SourceAfter;
    TestTrue(
        TEXT("Read source event after Report operations"),
        Store.TryReadWorldEvent(
            SourceEvent.EventId,
            bSourceAfterFound,
            SourceAfter,
            Error));
    TestTrue(TEXT("Source event exists after Report operations"), bSourceAfterFound);
    TestEqual(
        TEXT("Report acknowledgement/delivery never rewrites source event"),
        SourceAfter.PayloadJson,
        PayloadBefore);

    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGProfileAndRecoverySidecarsTest,
    "OfflineGame.Runtime.Sidecars.ProfileOrientationAndRecoveryCatalogStayOutsideWorldCausality",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGProfileAndRecoverySidecarsTest::RunTest(
    const FString& Parameters)
{
    const FString Directory = Make0014TestDirectory();
    const FString DatabasePath = FPaths::Combine(Directory, TEXT("world.db"));
    const FString SettingsPath = FPaths::Combine(Directory, TEXT("Profile"), TEXT("settings.json"));
    const FString BackupDirectory = FPaths::Combine(Directory, TEXT("Backups"));
    const FString CatalogPath = FPaths::Combine(Directory, TEXT("RecoveryCatalog.json"));
    IFileManager::Get().MakeDirectory(*Directory, true);

    FOGPlayerProfileSettings Defaults;
    TestEqual(
        TEXT("Player profile defaults to current schema version"),
        Defaults.Version,
        4);
    TestEqual(
        TEXT("Orientation defaults to automatic"),
        Defaults.OrientationLock,
        FName(TEXT("automatic")));
    TestEqual(
        TEXT("Roster defaults to frozen dense three-column profile"),
        Defaults.RosterDensity,
        FName(TEXT("dense")));
    TestTrue(
        TEXT("Large package downloads default to automatic"),
        Defaults.bAutoDownload);
    TestTrue(
        TEXT("Default download policy is unmetered/Wi-Fi only"),
        Defaults.NetworkPreferencesJson.Contains(
            TEXT("unmetered_only")));
    TestFalse(
        TEXT("Default runtime profile path is stable and non-empty"),
        FOGPlayerProfileSettingsService::DefaultProfilePath().IsEmpty());
    TestEqual(
        TEXT("Automatic World Mode orientation resolves to landscape"),
        FOGPlayerProfileSettingsService::ResolveOrientation(
            Defaults,
            FName(TEXT("landscape"))),
        FName(TEXT("landscape")));
    TestEqual(
        TEXT("Automatic Ruler Mode orientation resolves to portrait"),
        FOGPlayerProfileSettingsService::ResolveOrientation(
            Defaults,
            FName(TEXT("portrait"))),
        FName(TEXT("portrait")));
    TestFalse(
        TEXT("Default camera X is not inverted"),
        Defaults.bInvertCameraX);
    TestFalse(
        TEXT("Default camera Y is not inverted"),
        Defaults.bInvertCameraY);
    TestTrue(
        TEXT("Default horizontal camera sensitivity is positive"),
        Defaults.CameraHorizontalSensitivity > 0.0f);
    TestTrue(
        TEXT("Default vertical camera sensitivity is positive"),
        Defaults.CameraVerticalSensitivity > 0.0f);
    TestTrue(
        TEXT("Camera response curve defaults to precision-biased exponent"),
        Defaults.CameraResponseExponent > 1.0f);

    FOGPlayerProfileSettings Profile = Defaults;
    Profile.bSfwPresentation = true;
    Profile.OrientationLock = FName(TEXT("portrait"));
    Profile.RosterDensity = FName(TEXT("dense"));
    Profile.bReducedMotion = true;
    Profile.CameraHorizontalSensitivity = 1.35f;
    Profile.CameraVerticalSensitivity = 0.70f;
    Profile.CameraResponseExponent = 1.75f;
    Profile.bInvertCameraX = true;
    Profile.bInvertCameraY = true;
    Profile.bSprintToggle = true;
    Profile.AutoCombatPresetJson = TEXT("{\"focus\":\"weakest\"}");

    FString Error;
    TestTrue(TEXT("Save non-authoritative profile sidecar"), FOGPlayerProfileSettingsService::Save(SettingsPath, Profile, Error));
    const FString VersionPath = FPaths::Combine(Directory, TEXT("profile_versions.json"));
    const FString PreviousVersionPath = VersionPath + TEXT(".previous");
    FOGPlayerProfileSettings VersionedProfile;
    TestTrue(TEXT("Stage a valid prior profile"), FFileHelper::SaveStringToFile(
        TEXT("{\"version\":3,\"invert_camera_x\":true}"), *PreviousVersionPath));
    for (const TCHAR* InvalidVersion : {TEXT("4294967300"), TEXT("4.25"), TEXT("-1"), TEXT("null"), TEXT("\"4\"")})
    {
        TestTrue(TEXT("Stage malformed schema version"), FFileHelper::SaveStringToFile(
            FString::Printf(TEXT("{\"version\":%s}"), InvalidVersion), *VersionPath));
        TestTrue(TEXT("Malformed version uses the valid previous profile"),
            FOGPlayerProfileSettingsService::Load(VersionPath, VersionedProfile, Error));
        TestEqual(TEXT("Malformed version never narrows to a new schema"), VersionedProfile.Version, 3);
        TestTrue(TEXT("Previous preference remains recoverable"), VersionedProfile.bInvertCameraX);
    }
    TestTrue(TEXT("Stage historical versionless profile"), FFileHelper::SaveStringToFile(
        TEXT("{\"invert_camera_y\":true}"), *VersionPath));
    TestTrue(TEXT("Historical profile remains readable"),
        FOGPlayerProfileSettingsService::Load(VersionPath, VersionedProfile, Error));
    TestEqual(TEXT("Versionless profile retains the default version"), VersionedProfile.Version, Defaults.Version);
    TestTrue(TEXT("Versionless profile retains its own preference"), VersionedProfile.bInvertCameraY);

    TestEqual(
        TEXT("Player orientation lock overrides device"),
        FOGPlayerProfileSettingsService::ResolveOrientation(
            Profile,
            FName(TEXT("landscape"))),
        FName(TEXT("portrait")));

    FOGSQLiteWorldStore Store;
    TestTrue(TEXT("Open canonical world database"), Store.Open(DatabasePath, Error));
    const FOGEntityId MarkerId = FOGEntityId::NewId();
    TestTrue(TEXT("Persist canonical marker"), Persist0014Entity(Store, MarkerId, FName(TEXT("world_marker")), Error));

    FString SnapshotPath;
    TestTrue(
        TEXT("Create cataloged canonical backup"),
        FOGSnapshotService::CreateRotatingSnapshot(
            Store,
            BackupDirectory,
            1,
            CatalogPath,
            TEXT("test:world.alpha"),
            TEXT("test-build"),
            SnapshotPath,
            Error));

    const FString FirstSnapshotPath =
        SnapshotPath;

    TestTrue(
        TEXT("Create second rotating backup in the same validation cycle"),
        FOGSnapshotService::CreateRotatingSnapshot(
            Store,
            BackupDirectory,
            1,
            CatalogPath,
            TEXT("test:world.alpha"),
            TEXT("test-build"),
            SnapshotPath,
            Error));
    TestTrue(
        TEXT("Newest snapshot produced by the current call survives rotation"),
        IFileManager::Get().FileExists(
            *SnapshotPath));
    TestFalse(
        TEXT("Obsolete snapshot is removed at KeepCount one"),
        IFileManager::Get().FileExists(
            *FirstSnapshotPath));
    Store.Close();

    TArray<FOGBackupCatalogEntry> Entries;
    TestTrue(TEXT("Load external recovery catalog"), FOGRecoveryCatalogService::LoadEntries(CatalogPath, Entries, Error));
    TestEqual(TEXT("Catalog contains snapshot metadata"), Entries.Num(), 1);
    TestTrue(TEXT("Catalog records backup hash"), Entries.Num() == 1 && !Entries[0].ContentHash.IsEmpty());
    TestTrue(
        TEXT("Snapshot is cataloged as validated only after reopen/application/integrity validation"),
        Entries.Num() == 1 &&
        Entries[0].ValidationState ==
            FName(TEXT("validated")));
    TestTrue(
        TEXT("Recovery catalog is pruned with snapshot rotation"),
        Entries.Num() == 1 &&
        Entries[0].BackupPathOrUri ==
            SnapshotPath);

    TestTrue(
        TEXT("Clear World preserves backups by default"),
        FOGRecoveryCatalogService::ClearWorld(
            DatabasePath,
            CatalogPath,
            BackupDirectory,
            false,
            Error));
    TestFalse(TEXT("Authoritative world database was cleared"), IFileManager::Get().FileExists(*DatabasePath));
    TestTrue(TEXT("Backup survives Clear World"), IFileManager::Get().FileExists(*SnapshotPath));
    TestTrue(TEXT("Recovery catalog survives Clear World"), IFileManager::Get().FileExists(*CatalogPath));
    TestTrue(TEXT("Profile sidecar survives Clear World"), IFileManager::Get().FileExists(*SettingsPath));

    FOGPlayerProfileSettings Reloaded;
    TestTrue(TEXT("Reload player profile sidecar"), FOGPlayerProfileSettingsService::Load(SettingsPath, Reloaded, Error));
    TestTrue(TEXT("Privacy/SFW setting remains outside canonical DB lifecycle"), Reloaded.bSfwPresentation);
    TestEqual(TEXT("Roster density survives sidecar reload"), Reloaded.RosterDensity, FName(TEXT("dense")));
    TestTrue(TEXT("Auto-download preference survives sidecar reload"), Reloaded.bAutoDownload);
    TestTrue(TEXT("Camera X inversion survives sidecar reload"), Reloaded.bInvertCameraX);
    TestTrue(TEXT("Camera Y inversion survives sidecar reload"), Reloaded.bInvertCameraY);
    TestTrue(
        TEXT("Horizontal camera sensitivity survives sidecar reload"),
        FMath::IsNearlyEqual(Reloaded.CameraHorizontalSensitivity, 1.35f));
    TestTrue(
        TEXT("Vertical camera sensitivity survives sidecar reload"),
        FMath::IsNearlyEqual(Reloaded.CameraVerticalSensitivity, 0.70f));
    TestTrue(
        TEXT("Camera response exponent survives sidecar reload"),
        FMath::IsNearlyEqual(Reloaded.CameraResponseExponent, 1.75f));
    TestTrue(
        TEXT("Sprint hold/toggle preference survives sidecar reload"),
        Reloaded.bSprintToggle);
    TestTrue(
        TEXT("Unmetered-only download policy survives sidecar reload"),
        Reloaded.NetworkPreferencesJson.Contains(
            TEXT("unmetered_only")));

    TestTrue(
        TEXT("Explicit backup deletion may remove catalog/backups"),
        FOGRecoveryCatalogService::ClearWorld(
            DatabasePath,
            CatalogPath,
            BackupDirectory,
            true,
            Error));
    TestFalse(TEXT("Catalog removed only after explicit backup deletion"), IFileManager::Get().FileExists(*CatalogPath));

    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGManualRecoveryExportImportTest,
    "OfflineGame.Runtime.Recovery.ManualExportImportPreservesPreviousWorld",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGManualRecoveryExportImportTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        Make0014TestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("world.db"));
    const FString ExportPath =
        FPaths::Combine(
            Directory,
            TEXT("Exports"),
            TEXT("manual_export.db"));
    const FString CatalogPath =
        FPaths::Combine(
            Directory,
            TEXT("RecoveryCatalog.json"));
    const FString ArchiveDirectory =
        FPaths::Combine(
            Directory,
            TEXT("ProtectedArchive"));

    IFileManager::Get().MakeDirectory(
        *Directory,
        true);

    FString Error;
    FOGSQLiteWorldStore Store;
    TestTrue(
        TEXT("Open canonical world for manual recovery test"),
        Store.Open(
            DatabasePath,
            Error));

    const FOGEntityId ExportedMarker =
        FOGEntityId::NewId();
    TestTrue(
        TEXT("Persist marker included in manual export"),
        Persist0014Entity(
            Store,
            ExportedMarker,
            FName(TEXT("exported_marker")),
            Error));
    Store.Close();

    FString BackupId;
    TestTrue(
        TEXT("Manual export uses SQLite backup and recovery catalog"),
        FOGRecoveryCatalogService::ExportWorldBackup(
            DatabasePath,
            ExportPath,
            CatalogPath,
            TEXT("test:world.manual_recovery"),
            TEXT("test-build"),
            BackupId,
            Error));
    TestFalse(
        TEXT("Manual export returns stable catalog identity"),
        BackupId.IsEmpty());
    TestTrue(
        TEXT("Manual export file exists"),
        IFileManager::Get().FileExists(
            *ExportPath));

    TestTrue(
        TEXT("Reopen canonical world after export"),
        Store.Open(
            DatabasePath,
            Error));
    const FOGEntityId PostExportMarker =
        FOGEntityId::NewId();
    TestTrue(
        TEXT("Persist post-export mutation"),
        Persist0014Entity(
            Store,
            PostExportMarker,
            FName(TEXT("post_export_marker")),
            Error));
    Store.Close();

    const FString OriginalExportHash = FOGRecoveryCatalogService::HashFile(ExportPath);
    FString ReusedBackupId;
    TestFalse(TEXT("Healthy changed World cannot overwrite an existing export"),
        FOGRecoveryCatalogService::ExportWorldBackup(DatabasePath, ExportPath, CatalogPath,
            TEXT("test:world.manual_recovery"), TEXT("test-build"), ReusedBackupId, Error));
    TestTrue(TEXT("Occupied export path receives no catalog identity"), ReusedBackupId.IsEmpty());
    TestEqual(TEXT("Occupied path preserves the original export bytes"),
        FOGRecoveryCatalogService::HashFile(ExportPath), OriginalExportHash);

    TestTrue(TEXT("Reopen World to construct inconsistent export source"), Store.Open(DatabasePath, Error));
    TestTrue(TEXT("Construct an orphan fact with raw SQLite"), Store.ExecuteSql(
        TEXT("PRAGMA foreign_keys=OFF;")
        TEXT("INSERT INTO knowledge_facts(owner_entity_id,fact_key,learned_world_tick,updated_world_tick) ")
        TEXT("VALUES('missing-owner','export-failure-fixture',0,0);"), Error));
    Store.Close();

    FString RejectedBackupId;
    TestFalse(TEXT("Report invalid source rather than overwriting a validated export"),
        FOGRecoveryCatalogService::ExportWorldBackup(DatabasePath, ExportPath, CatalogPath,
            TEXT("test:world.manual_recovery"), TEXT("test-build"), RejectedBackupId, Error));
    TestTrue(TEXT("Invalid export reports the source validation failure"),
        Error.Contains(TEXT("Foreign-key validation failed")));
    TestTrue(TEXT("Invalid export receives no catalog identity"), RejectedBackupId.IsEmpty());
    TestEqual(TEXT("Previous export file was not overwritten"),
        FOGRecoveryCatalogService::HashFile(ExportPath), OriginalExportHash);

    const FString InvalidImportPath = FPaths::Combine(Directory, TEXT("invalid_current_schema.db"));
    TestTrue(TEXT("Open raw invalid World for import fixture"), Store.Open(DatabasePath, Error));
    TestTrue(TEXT("Create current-schema image with orphan fact"), Store.BackupTo(InvalidImportPath, Error));
    Store.Close();

    TestTrue(TEXT("Reopen World to remove fixture corruption"), Store.Open(DatabasePath, Error));
    TestTrue(TEXT("Remove raw orphan fact"), Store.ExecuteSql(
        TEXT("DELETE FROM knowledge_facts WHERE fact_key='export-failure-fixture';"), Error));
    Store.Close();

    const FString PriorCanonicalHash = FOGRecoveryCatalogService::HashFile(DatabasePath);
    FString RejectedImportArchive;
    bool bCanonicalSafeAfterInvalidImport = false;
    TestFalse(TEXT("Reject integrity-consistent current-schema import with orphan FK"),
        FOGRecoveryCatalogService::ImportWorldBackup(InvalidImportPath, DatabasePath, ArchiveDirectory,
            CatalogPath, TEXT("test:world.manual_recovery"), TEXT("test-build"), RejectedImportArchive,
            Error, false, &bCanonicalSafeAfterInvalidImport));
    TestTrue(TEXT("Reject invalid staged input before displacing preexisting World"),
        Error.Contains(TEXT("Foreign-key validation failed")) && RejectedImportArchive.IsEmpty() &&
        bCanonicalSafeAfterInvalidImport);
    TestEqual(TEXT("Invalid staged input leaves canonical bytes unchanged"),
        FOGRecoveryCatalogService::HashFile(DatabasePath), PriorCanonicalHash);

    const FString MissingWorldPath = FPaths::Combine(Directory, TEXT("new_world.db"));
    const FString UnwriteableCatalogPath = FPaths::Combine(Directory, TEXT("CatalogIsDirectory"));
    IFileManager::Get().MakeDirectory(*UnwriteableCatalogPath, true);
    bool bCanonicalSafeAfterUnpublishedImport = true;
    TestFalse(TEXT("First import does not succeed when recovery catalog publication fails"),
        FOGRecoveryCatalogService::ImportWorldBackup(ExportPath, MissingWorldPath, ArchiveDirectory,
            UnwriteableCatalogPath, TEXT("test:world.manual_recovery"), TEXT("test-build"),
            RejectedImportArchive, Error, true, &bCanonicalSafeAfterUnpublishedImport));
    TestFalse(TEXT("Failed first import must not remain openable"), bCanonicalSafeAfterUnpublishedImport);
    TestFalse(TEXT("Unpublished first import leaves no replacement database"),
        IFileManager::Get().FileExists(*MissingWorldPath));
    TestFalse(TEXT("A subsequent startup cannot create a blank World after first import failure"),
        FOGRecoveryCatalogService::ResolveInterruptedWorldImport(MissingWorldPath, ArchiveDirectory, false, Error));
    TestTrue(TEXT("Restart admission leaves first-import intent durable"),
        IFileManager::Get().FileExists(*(MissingWorldPath + TEXT(".import-pending"))));
    TestFalse(TEXT("Explicit clear cannot bypass pending recovery"),
        FOGRecoveryCatalogService::ClearWorld(MissingWorldPath, CatalogPath, ArchiveDirectory, false, Error));
    TestTrue(TEXT("Clear refusal preserves the intent"),
        FOGRecoveryCatalogService::HasInterruptedWorldImport(MissingWorldPath));
    TestTrue(TEXT("Explicit valid retry can finish the interrupted first import"),
        FOGRecoveryCatalogService::ImportWorldBackup(ExportPath, MissingWorldPath, ArchiveDirectory,
            CatalogPath, TEXT("test:world.manual_recovery"), TEXT("test-build"),
            RejectedImportArchive, Error, true, &bCanonicalSafeAfterUnpublishedImport));
    TestTrue(TEXT("Committed retry is safe across subsequent startup"),
        bCanonicalSafeAfterUnpublishedImport &&
        !IFileManager::Get().FileExists(*(MissingWorldPath + TEXT(".import-pending"))) &&
        FOGRecoveryCatalogService::ResolveInterruptedWorldImport(MissingWorldPath, ArchiveDirectory, false, Error));

    FString PreservedWorldPath;
    TestTrue(
        TEXT("Manual import validates/migrates source and preserves current canonical world"),
        FOGRecoveryCatalogService::ImportWorldBackup(
            ExportPath,
            DatabasePath,
            ArchiveDirectory,
            CatalogPath,
            TEXT("test:world.manual_recovery"),
            TEXT("test-build"),
            PreservedWorldPath,
            Error));

    TestFalse(
        TEXT("Import returns protected pre-import world path"),
        PreservedWorldPath.IsEmpty());
    TestTrue(
        TEXT("Pre-import canonical world is archived"),
        IFileManager::Get().FileExists(
            *PreservedWorldPath));

    auto ReadEntityPresence =
        [&Error](
            FOGSQLiteWorldStore& ReadStore,
            const FOGEntityId& EntityId,
            bool& bFound)
        {
            FName Kind;
            FString StateJson;
            int64 UpdatedWorldTick = 0;
            return ReadStore.TryReadEntity(
                EntityId,
                bFound,
                Kind,
                StateJson,
                UpdatedWorldTick,
                Error);
        };

    TestTrue(
        TEXT("Open canonical world after import"),
        Store.Open(
            DatabasePath,
            Error));

    bool bExportedMarkerFound = false;
    TestTrue(
        TEXT("Read exported marker after import"),
        ReadEntityPresence(
            Store,
            ExportedMarker,
            bExportedMarkerFound));
    TestTrue(
        TEXT("Imported canonical world contains exported marker"),
        bExportedMarkerFound);

    bool bPostExportMarkerFound = false;
    TestTrue(
        TEXT("Read post-export marker after import"),
        ReadEntityPresence(
            Store,
            PostExportMarker,
            bPostExportMarkerFound));
    TestFalse(
        TEXT("Imported canonical world does not retain later mutation"),
        bPostExportMarkerFound);
    Store.Close();

    FOGSQLiteWorldStore PreservedStore;
    TestTrue(
        TEXT("Open protected pre-import world"),
        PreservedStore.Open(
            PreservedWorldPath,
            Error));

    bool bPreservedMutationFound = false;
    TestTrue(
        TEXT("Read post-export marker from preserved world"),
        ReadEntityPresence(
            PreservedStore,
            PostExportMarker,
            bPreservedMutationFound));
    TestTrue(
        TEXT("Protected pre-import world retains later mutation"),
        bPreservedMutationFound);
    PreservedStore.Close();

    TArray<FOGBackupCatalogEntry> Entries;
    TestTrue(
        TEXT("Recovery catalog loads after export/import"),
        FOGRecoveryCatalogService::LoadEntries(
            CatalogPath,
            Entries,
            Error));
    TestTrue(
        TEXT("Recovery catalog records manual export, pre-import protection and import source"),
        Entries.Num() >= 3);

    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGProtectedManifestationConvergenceTest,
    "OfflineGame.Runtime.Management.ProtectedManifestationSurvivesBackupAndBlocksConvergenceUntilConfirmed",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGProtectedManifestationConvergenceTest::RunTest(
    const FString& Parameters)
{
    const FString Directory = Make0014TestDirectory();
    const FString DatabasePath = FPaths::Combine(Directory, TEXT("protected.db"));
    const FString BackupPath = FPaths::Combine(Directory, TEXT("protected_backup.db"));
    IFileManager::Get().MakeDirectory(*Directory, true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(TEXT("Open database"), Store.Open(DatabasePath, Error));

    const FOGEntityId RulerId = FOGEntityId::NewId();
    const FOGEntityId SourceA = FOGEntityId::NewId();
    const FOGEntityId SourceB = FOGEntityId::NewId();
    const FOGEntityId ResultId = FOGEntityId::NewId();
    const FOGContentId IdentityId(TEXT("test:identity.convergence"));
    const FOGContentId VersionId(TEXT("test:version.convergence_base"));

    TestTrue(TEXT("Persist Ruler"), Persist0014Entity(Store, RulerId, FName(TEXT("ruler")), Error));
    TestTrue(TEXT("Persist source A"), Persist0014Manifestation(Store, SourceA, RulerId, IdentityId, VersionId, 0, Error));
    TestTrue(TEXT("Persist source B"), Persist0014Manifestation(Store, SourceB, RulerId, IdentityId, VersionId, 1, Error));
    TestTrue(TEXT("Max-reinforce source A"), MaxReinforce0014(Store, SourceA, Error));
    TestTrue(TEXT("Max-reinforce source B"), MaxReinforce0014(Store, SourceB, Error));

    FOGManifestationManagementService Management(Store);
    TestTrue(
        TEXT("Protect source A"),
        Management.SetFlags(
            SourceA,
            true,
            true,
            true,
            25,
            Error));

    TestTrue(TEXT("Backup canonical protection metadata"), Store.BackupTo(BackupPath, Error));

    FOGSQLiteWorldStore Backup;
    TestTrue(TEXT("Open backup on simulated migrated device"), Backup.Open(BackupPath, Error));
    bool bMetadataFound = false;
    FOGManifestationManagementMetadataRecord BackupMetadata;
    TestTrue(
        TEXT("Read Protected/Locked state from backup"),
        Backup.TryReadManifestationManagementMetadata(
            SourceA,
            bMetadataFound,
            BackupMetadata,
            Error));
    TestTrue(TEXT("Protection metadata survives backup/device transfer"), bMetadataFound && BackupMetadata.bProtected && BackupMetadata.bLocked);
    Backup.Close();

    FOGCharacterManifestationRecord Result;
    Result.ManifestationId = ResultId;
    Result.OwningRulerId = RulerId;
    Result.IdentityId = IdentityId;
    Result.ActiveVersionId = VersionId;
    Result.Level = 1;

    const auto RuleId=FOGContentId(TEXT("test:convergence.absolute"));
    const auto RouteA=FOGContentId(TEXT("test:lineage.protected_a"));
    const auto RouteB=FOGContentId(TEXT("test:lineage.protected_b"));
    TStrongObjectPtr<UOGGrandConvergenceDefinition> Definition(NewObject<UOGGrandConvergenceDefinition>());
    Definition->DefinitionId=RuleId; Definition->IdentityId=IdentityId; Definition->ResultVersionId=VersionId;
    Definition->OriginalSourceReference=TEXT("Isolated protected-source regression");
    Definition->ResultLevel=1; Definition->ResultRarity=TEXT("MR");
    auto* GrandLibrary=UOGDefinitionLibrary::Get();
    if (!GrandLibrary) return false;
    GrandLibrary->EnsureDiscovered();
    const FString GrandSuffix=FGuid::NewGuid().ToString(EGuidFormats::Digits);
    auto* GrandPackage=CreatePackage(*(TEXT("/Game/NoWorldQualification/GrandIdentity_")+GrandSuffix));
    auto* GrandIdentity=NewObject<UOGCharacterIdentityAsset>(GrandPackage,TEXT("Identity"),RF_Public|RF_Standalone);
    GrandIdentity->DefinitionId=IdentityId; GrandIdentity->Identity.IdentityId=IdentityId;
    GrandIdentity->Identity.DisplayNameKey=TEXT("test.identity.grand");
    GrandIdentity->Identity.OriginRarity=TEXT("SSR");
    GrandIdentity->OriginalSourceReference=TEXT("isolated Grand MR provenance fixture");
    auto* GrandBundle=NewObject<UOGDefinitionBundle>(GrandPackage,TEXT("Bundle"),RF_Public|RF_Standalone);
    GrandBundle->BundleId=FOGContentId(TEXT("test:grand.origin.")+GrandSuffix);
    FOGDefinitionAssetEntry GrandEntry;
    GrandEntry.System=TEXT("character_identity"); GrandEntry.Id=IdentityId; GrandEntry.Asset=GrandIdentity;
    GrandBundle->Assets={GrandEntry};
    if (!GrandLibrary->InstallBundle(GrandBundle,Error)) return false;
    ON_SCOPE_EXIT { FString Cleanup; GrandLibrary->RemoveBundle(GrandBundle->BundleId,Cleanup); };

    auto Seed=[&](const FOGEntityId& Copy,const FOGContentId& Route,const FOGContentId& NodeId)
    {
        FOGConvergenceLineageRequirement L; L.LineageId=Route; L.RequiredReinforcementState=TEXT("max_reinforced");
        FOGConvergenceRouteNode N; N.RouteId=Route; N.NodeId=NodeId; L.CompletedNodes.Add(N);
        Definition->Lineages.Add(L);
        FOGManifestationRouteNodeRecord Node; Node.ManifestationId=Copy; Node.RouteId=Route; Node.NodeId=NodeId;
        Node.State=TEXT("completed"); Node.bHasEnteredWorldTick=Node.bHasCompletedWorldTick=true;
        Node.EnteredWorldTick=15; Node.CompletedWorldTick=19;
        return Store.UpsertManifestationRouteNode(Node,Error);
    };
    if (!Seed(SourceA,RouteA,FOGContentId(TEXT("test:node.protected_a"))) ||
        !Seed(SourceB,RouteB,FOGContentId(TEXT("test:node.protected_b")))) return false;
    if (!UOGCharacterGameplayDefinition::RegisterNativeKitProvider(IdentityId,VersionId,
        [&](FOGResolvedSkillSet& Kit,FString& E)
        { E.Reset(); Kit.CurrentForm=VersionId; Kit.ActiveSkills={FOGContentId(TEXT("test:skill.protected"))}; return true; })) return false;
    ON_SCOPE_EXIT { UOGCharacterGameplayDefinition::UnregisterNativeKitProvider(IdentityId,VersionId); };
    FOGGrandConvergenceService Convergence(Store);
    FOGEntityId ConvergenceId;
    TestFalse(
        TEXT("Protected source blocks default destructive Convergence"),
        Convergence.PerformResolved(
            Result,
            {SourceA, SourceB},
            {RouteA,RouteB},
            *Definition.Get(),
            30,
            TEXT("{}"),
            false,
            ConvergenceId,
            Error));

    TestTrue(
        TEXT("Explicit confirmation permits Protected-source Convergence"),
        Convergence.PerformResolved(
            Result,
            {SourceA, SourceB},
            {RouteA,RouteB},
            *Definition.Get(),
            30,
            TEXT("{}"),
            true,
            ConvergenceId,
            Error));
    TestTrue(TEXT("Convergence result ID exists"), ConvergenceId.IsValid());

    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

#endif
