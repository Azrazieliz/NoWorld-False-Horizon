#include "Persistence/OGSQLiteWorldStore.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "sqlite/sqlite3.h"

namespace
{
FString MakeTestDirectory()
{
    return FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("Automation"),
        FGuid::NewGuid().ToString(EGuidFormats::Digits));
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGPersistenceRestartTest,
    "OfflineGame.Persistence.EntitySurvivesRestart",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGPersistenceRestartTest::RunTest(const FString& Parameters)
{
    const FString Directory = MakeTestDirectory();
    const FString DatabasePath = FPaths::Combine(Directory, TEXT("restart.db"));
    IFileManager::Get().MakeDirectory(*Directory, true);

    const FOGEntityId EntityId = FOGEntityId::NewId();

    {
        FOGSQLiteWorldStore Store;
        FString Error;
        TestTrue(TEXT("Open database"), Store.Open(DatabasePath, Error));
        TestEqual(TEXT("Schema version is current"), Store.GetSchemaVersion(Error), FOGSQLiteWorldStore::LatestSchemaVersion());

        TestTrue(
            TEXT("Persist entity"),
            Store.UpsertEntity(
                EntityId,
                TEXT("test_character"),
                100,
                TEXT("{\"level\":7}"),
                Error));

        FOGWorldEvent Event;
        Event.EventId = FOGEntityId::NewId();
        Event.EventType = TEXT("test.persisted");
        Event.WorldTick = 100;
        Event.PrimaryEntity = EntityId;
        Event.PayloadJson = TEXT("{\"proof\":true}");
        Event.bChronicleEligible = true;
        TestTrue(TEXT("Append event"), Store.AppendWorldEvent(Event, Error));
    }

    {
        FOGSQLiteWorldStore Store;
        FString Error;
        TestTrue(TEXT("Reopen database"), Store.Open(DatabasePath, Error));

        bool bFound = false;
        FName Kind = NAME_None;
        FString StateJson;
        int64 Revision = -1;

        TestTrue(
            TEXT("Read entity after restart"),
            Store.TryReadEntity(EntityId, bFound, Kind, StateJson, Revision, Error));

        TestTrue(TEXT("Entity exists after restart"), bFound);
        TestEqual(TEXT("Entity kind persisted"), Kind, FName(TEXT("test_character")));
        TestEqual(TEXT("Entity state persisted"), StateJson, FString(TEXT("{\"level\":7}")));
        TestEqual(TEXT("Initial revision is zero"), Revision, static_cast<int64>(0));

        FString IntegrityReport;
        TestTrue(TEXT("Integrity check passes"), Store.RunIntegrityCheck(IntegrityReport, Error));
        TestEqual(TEXT("Integrity report is ok"), IntegrityReport, FString(TEXT("ok")));
    }

    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGPersistenceBackupRestoreTest,
    "OfflineGame.Persistence.BackupRestore",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGPersistenceBackupRestoreTest::RunTest(const FString& Parameters)
{
    const FString Directory = MakeTestDirectory();
    const FString DatabasePath = FPaths::Combine(Directory, TEXT("world.db"));
    const FString BackupPath = FPaths::Combine(Directory, TEXT("snapshot.db"));
    IFileManager::Get().MakeDirectory(*Directory, true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(TEXT("Open database"), Store.Open(DatabasePath, Error));

    const FOGEntityId EntityId = FOGEntityId::NewId();
    TestTrue(
        TEXT("Persist v1"),
        Store.UpsertEntity(EntityId, TEXT("test"), 0, TEXT("{\"value\":1}"), Error));

    TestTrue(TEXT("Create backup"), Store.BackupTo(BackupPath, Error));

    TestFalse(TEXT("Live world is not a backup destination"), Store.BackupTo(DatabasePath, Error));
    TestFalse(TEXT("Live journal is not a backup destination"),
        Store.BackupTo(DatabasePath + TEXT("-wal"), Error));

    TestTrue(TEXT("Begin write before rejected backup"), Store.BeginTransaction(Error));
    TestFalse(TEXT("A backup cannot overwrite a recovery file during a source write"),
        Store.BackupTo(BackupPath, Error));
    TestTrue(TEXT("Rollback rejected backup transaction"), Store.RollbackTransaction(Error));

    TestTrue(TEXT("Clear WAL before opening a read snapshot"), Store.Checkpoint(Error));
    sqlite3* Reader = nullptr;
    FTCHARToUTF8 PathUtf8(*DatabasePath);
    const int OpenReader = sqlite3_open_v2(PathUtf8.Get(), &Reader, SQLITE_OPEN_READONLY, nullptr);
    if (TestEqual(TEXT("Open pinned read connection"), OpenReader, SQLITE_OK))
    {
        TestEqual(TEXT("Pin the current WAL snapshot"),
            sqlite3_exec(Reader, "BEGIN; SELECT id FROM entities;", nullptr, nullptr, nullptr), SQLITE_OK);
    }

    TestTrue(
        TEXT("Persist v2"),
        Store.UpsertEntity(EntityId, TEXT("test"), 0, TEXT("{\"value\":2}"), Error));

    if (OpenReader == SQLITE_OK)
    {
        TestFalse(TEXT("Pinned read prevents a successful WAL truncation"), Store.Checkpoint(Error));
        TestEqual(TEXT("Release the pinned reader"),
            sqlite3_exec(Reader, "ROLLBACK;", nullptr, nullptr, nullptr), SQLITE_OK);
    }
    if (Reader)
    {
        sqlite3_close_v2(Reader);
    }
    TestTrue(TEXT("WAL truncates after reader exits"), Store.Checkpoint(Error));

    TestTrue(TEXT("Restore unchanged prior backup"), Store.RestoreFrom(BackupPath, Error));

    bool bFound = false;
    FName Kind = NAME_None;
    FString StateJson;
    int64 Revision = -1;
    TestTrue(
        TEXT("Read restored entity"),
        Store.TryReadEntity(EntityId, bFound, Kind, StateJson, Revision, Error));

    TestTrue(TEXT("Restored entity exists"), bFound);
    TestEqual(TEXT("Backup restored previous state"), StateJson, FString(TEXT("{\"value\":1}")));

    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGCharacterManifestationPersistenceTest,
    "OfflineGame.Persistence.CharacterManifestationSurvivesRestart",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGCharacterManifestationPersistenceTest::RunTest(const FString& Parameters)
{
    const FString Directory = MakeTestDirectory();
    const FString DatabasePath = FPaths::Combine(Directory, TEXT("manifestation.db"));
    IFileManager::Get().MakeDirectory(*Directory, true);

    const FOGEntityId RulerId = FOGEntityId::NewId();
    const FOGEntityId ManifestationId = FOGEntityId::NewId();

    {
        FOGSQLiteWorldStore Store;
        FString Error;
        TestTrue(TEXT("Open database"), Store.Open(DatabasePath, Error));
        TestEqual(TEXT("Schema version is current"), Store.GetSchemaVersion(Error), FOGSQLiteWorldStore::LatestSchemaVersion());

        TestTrue(
            TEXT("Persist owning Ruler"),
            Store.UpsertEntity(RulerId, TEXT("ruler"), 0, TEXT("{}"), Error));

        FOGCharacterManifestationRecord Manifestation;
        Manifestation.ManifestationId = ManifestationId;
        Manifestation.OwningRulerId = RulerId;
        Manifestation.IdentityId = FOGContentId(TEXT("test:character.identity"));
        Manifestation.ActiveVersionId = FOGContentId(TEXT("test:character.identity.base"));
        Manifestation.Level = 37;
        Manifestation.CurrentRarity = TEXT("test_rarity");
        Manifestation.ProgressionStateJson = TEXT("{\"branch\":\"alpha\"}");

        TestTrue(
            TEXT("Persist Character Manifestation"),
            Store.UpsertCharacterManifestation(Manifestation, 10, Error));
    }

    {
        FOGSQLiteWorldStore Store;
        FString Error;
        TestTrue(TEXT("Reopen database"), Store.Open(DatabasePath, Error));

        bool bFound = false;
        FOGCharacterManifestationRecord Loaded;
        TestTrue(
            TEXT("Read Manifestation after restart"),
            Store.TryReadCharacterManifestation(
                ManifestationId,
                bFound,
                Loaded,
                Error));

        TestTrue(TEXT("Manifestation exists after restart"), bFound);
        TestTrue(TEXT("Owner persisted"), Loaded.OwningRulerId == RulerId);
        TestEqual(
            TEXT("Identity persisted"),
            Loaded.IdentityId,
            FOGContentId(TEXT("test:character.identity")));
        TestEqual(
            TEXT("Version persisted"),
            Loaded.ActiveVersionId,
            FOGContentId(TEXT("test:character.identity.base")));
        TestEqual(TEXT("Level persisted"), Loaded.Level, 37);
        TestEqual(TEXT("Current rarity persisted"), Loaded.CurrentRarity, FName(TEXT("test_rarity")));
        TestEqual(
            TEXT("Progression payload persisted"),
            Loaded.ProgressionStateJson,
            FString(TEXT("{\"branch\":\"alpha\"}")));
    }

    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGContentPackageActivationTest,
    "OfflineGame.Persistence.ContentPackage.RequiresValidationBeforeActivation",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGContentPackageActivationTest::RunTest(const FString& Parameters)
{
    const FString Directory = MakeTestDirectory();
    const FString DatabasePath = FPaths::Combine(Directory, TEXT("packages.db"));
    IFileManager::Get().MakeDirectory(*Directory, true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(TEXT("Open database"), Store.Open(DatabasePath, Error));

    const FOGContentId PackageId(TEXT("test:characters.pack"));

    TestTrue(
        TEXT("Register installed but unvalidated package"),
        Store.UpsertContentPackage(
            PackageId,
            1,
            TEXT("hash-v1"),
            true,
            false,
            TEXT("{}"),
            Error));

    TestFalse(
        TEXT("Unvalidated package cannot activate"),
        Store.SetContentPackageActivated(PackageId, true, Error));

    TestTrue(
        TEXT("Register validated package"),
        Store.UpsertContentPackage(
            PackageId,
            1,
            TEXT("hash-v1"),
            true,
            true,
            TEXT("{}"),
            Error));

    TestTrue(
        TEXT("Validated package can activate"),
        Store.SetContentPackageActivated(PackageId, true, Error));

    bool bKnown = false;
    bool bActivated = false;
    TestTrue(
        TEXT("Read package activation"),
        Store.IsContentPackageActivated(
            PackageId,
            bKnown,
            bActivated,
            Error));

    TestTrue(TEXT("Package is known"), bKnown);
    TestTrue(TEXT("Package is active"), bActivated);

    TestTrue(
        TEXT("Changing package content resets activation"),
        Store.UpsertContentPackage(
            PackageId,
            2,
            TEXT("hash-v2"),
            true,
            true,
            TEXT("{}"),
            Error));

    bKnown = false;
    bActivated = true;
    TestTrue(
        TEXT("Read package activation after content change"),
        Store.IsContentPackageActivated(
            PackageId,
            bKnown,
            bActivated,
            Error));

    TestTrue(TEXT("Package remains known"), bKnown);
    TestFalse(TEXT("New package version requires re-activation"), bActivated);

    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGPersistenceExactIntegerStorageTest,
    "OfflineGame.Persistence.ExactIntegerStorageClasses",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGPersistenceExactIntegerStorageTest::RunTest(const FString& Parameters)
{
    const FString Directory = MakeTestDirectory();
    const FString Path = FPaths::Combine(Directory, TEXT("integer-storage.db"));
    IFileManager::Get().MakeDirectory(*Directory, true);
    FOGSQLiteWorldStore Store;
    FString Error;
    auto Finish = [&](bool bOk)
    {
        Store.Close();
        IFileManager::Get().DeleteDirectory(*Directory, false, true);
        return bOk;
    };
    const FOGEntityId Ruler = FOGEntityId::NewId();
    const FOGContentId Resource(TEXT("test:resource.exact"));
    FOGGachaStateRecord Pity;
    Pity.RulerId = Ruler;
    Pity.PityCategory = TEXT("test_pity");
    Pity.PullsSinceTopRarity = 20;
    Pity.TotalPulls = MAX_int64;
    Pity.UpdatedWorldTick = MAX_int64;
    FOGTimeDomainRecord Domain;
    Domain.TimeDomainId = FOGEntityId::NewId();
    Domain.RateNumerator = MAX_int64;
    Domain.RateDenominator = 1;
    Domain.ParentEpochTick = MIN_int64;
    Domain.LocalEpochTick = MAX_int64;
    if (!TestTrue(TEXT("Persist exact legitimate integer endpoints"),
        Store.Open(Path, Error) &&
        Store.UpsertEntity(Ruler, TEXT("ruler"), 0, TEXT("{}"), Error) &&
        Store.SetResourceBalance(Ruler, Resource, MAX_int64, Error) &&
        Store.UpsertGachaState(Pity, Error) && Store.UpsertTimeDomain(Domain, 0, Error)))
        return Finish(false);
    Store.Close();
    if (!TestTrue(TEXT("Reopen legitimate integer endpoints"), Store.Open(Path, Error)))
        return Finish(false);
    bool bKnown = false;
    int64 Balance = 0;
    TestTrue(TEXT("Resource endpoint survives restart"),
        Store.TryReadResourceBalance(Ruler, Resource, bKnown, Balance, Error) && bKnown && Balance == MAX_int64);
    FOGGachaStateRecord LoadedPity;
    TestTrue(TEXT("Gacha counter endpoint survives restart"),
        Store.TryReadGachaState(Ruler, Pity.PityCategory, bKnown, LoadedPity, Error) && bKnown &&
        LoadedPity.TotalPulls == MAX_int64 && LoadedPity.UpdatedWorldTick == MAX_int64);
    FOGGachaStateRecord Alias;
    if (!TestTrue(TEXT("A compatible case variant reads the same saved pity"),
        Store.TryReadGachaState(Ruler,FName(TEXT("TEST_PITY")),bKnown,Alias,Error) && bKnown &&
        Alias.TotalPulls==Pity.TotalPulls && Alias.PullsSinceTopRarity==Pity.PullsSinceTopRarity)) return Finish(false);
    Alias.TotalPulls--;
    TestFalse(TEXT("Raw pity update cannot rewind the shared category"),Store.UpsertGachaState(Alias,Error));

    FOGTimeDomainRecord LoadedDomain;
    TestTrue(TEXT("Signed epoch endpoints survive restart"),
        Store.TryReadTimeDomain(Domain.TimeDomainId, bKnown, LoadedDomain, Error) && bKnown &&
        LoadedDomain.RateNumerator == MAX_int64 && LoadedDomain.ParentEpochTick == MIN_int64 &&
        LoadedDomain.LocalEpochTick == MAX_int64);
    Store.Close();

    // SQLite's non-STRICT INTEGER affinity accepts these representationally invalid rows.
    // The test mutates only its disposable fixture, never an actual player database.
    sqlite3* Raw = nullptr;
    FTCHARToUTF8 PathUtf8(*Path);
    const int OpenResult = sqlite3_open_v2(PathUtf8.Get(), &Raw, SQLITE_OPEN_READWRITE, nullptr);
    bool bInjected = false;
    if (OpenResult == SQLITE_OK)
    {
        bInjected = sqlite3_exec(Raw,
            "BEGIN; UPDATE resource_balances SET amount=1.5;"
            "INSERT INTO gacha_states SELECT ruler_entity_id,'LegacySplit',1,0,1,1 FROM gacha_states;"
            "INSERT INTO gacha_states SELECT ruler_entity_id,'legacysplit',2,1,2,2 FROM gacha_states WHERE pity_category='LegacySplit';"
            "UPDATE gacha_states SET pulls_since_top_rarity=4294967296 WHERE lower(pity_category)='test_pity';"
            "UPDATE time_domains SET rate_numerator=1.5; COMMIT;",
            nullptr, nullptr, nullptr) == SQLITE_OK;
    }
    if (Raw) sqlite3_close(Raw);
    if (!TestTrue(TEXT("Inject noncanonical storage into disposable fixture"), bInjected) ||
        !TestTrue(TEXT("Reopen structurally valid but noncanonical fixture"), Store.Open(Path, Error)))
        return Finish(false);
    bKnown = true; Balance = -1;
    TestFalse(TEXT("Fractional resource cannot be silently truncated"), Store.TryReadResourceBalance(Ruler, Resource, bKnown, Balance, Error));
    TestFalse(TEXT("Rejected balance is not marked known"), bKnown);
    bKnown = true;
    TestFalse(TEXT("Wide invalid pity cannot wrap to zero"), Store.TryReadGachaState(Ruler, Pity.PityCategory, bKnown, LoadedPity, Error));
    TestFalse(TEXT("Rejected pity is not marked found"), bKnown);
    TestFalse(TEXT("Already split aliases cannot silently choose or merge a history"),
        Store.TryReadGachaState(Ruler,FName(TEXT("LegacySplit")),bKnown,Alias,Error));
    TestFalse(TEXT("Ambiguous category has no projected pity"),bKnown);
    bKnown = true;
    TestFalse(TEXT("Fractional rational rate cannot be silently truncated"), Store.TryReadTimeDomain(Domain.TimeDomainId, bKnown, LoadedDomain, Error));
    TestFalse(TEXT("Rejected rate is not marked found"), bKnown);
    return Finish(true);
}

#endif
