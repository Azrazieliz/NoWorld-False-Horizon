#if WITH_DEV_AUTOMATION_TESTS

#include "Persistence/OGSQLiteWorldStore.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "sqlite/sqlite3.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGWorldConnectionAdmissionTest,
    "OfflineGame.Persistence.WorldConnectionAdmission",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGWorldConnectionAdmissionTest::RunTest(const FString& Parameters)
{
    const FString Root=FPaths::ProjectSavedDir()/TEXT("Automation/WorldConnectionAdmission")/FGuid::NewGuid().ToString();
    auto& Files=IFileManager::Get();
    if (!TestTrue(TEXT("Create isolated recovery fixture"),Files.MakeDirectory(*Root,true))) return false;
    ON_SCOPE_EXIT { Files.DeleteDirectory(*Root,false,true); };
    const FString Unrelated=Root/TEXT("unrelated.db");
    const FString Live=Root/TEXT("world.db");
    sqlite3* Raw=nullptr;
    FTCHARToUTF8 Path(*Unrelated);
    const int Opened=sqlite3_open_v2(Path.Get(),&Raw,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX,nullptr);
    ON_SCOPE_EXIT { if (Raw) sqlite3_close_v2(Raw); };
    if (!TestTrue(TEXT("Open unrelated isolated SQLite image"),Opened==SQLITE_OK && Raw)) return false;
    if (!TestEqual(TEXT("Create unrelated WAL history"),sqlite3_exec(Raw,
        "PRAGMA journal_mode=WAL; PRAGMA wal_autocheckpoint=0; CREATE TABLE unrelated(value INTEGER); INSERT INTO unrelated VALUES(42);",
        nullptr,nullptr,nullptr),SQLITE_OK)) return false;
    const FString Wal=Unrelated+TEXT("-wal");
    const int64 PriorWal=Files.FileSize(*Wal);
    if (!TestTrue(TEXT("Unrelated WAL contains uncheckpointed bytes"),PriorWal>0)) return false;

    FOGSQLiteWorldStore Rejected;
    FString Error;
    TestFalse(TEXT("Reject unrelated image without initializing or checkpointing it"),Rejected.OpenExisting(Unrelated,Error));
    TestEqual(TEXT("Rejected connection preserves the existing WAL bytes"),Files.FileSize(*Wal),PriorWal);

    FOGSQLiteWorldStore Store;
    if (!TestTrue(TEXT("Open canonical isolated World"),Store.Open(Live,Error))) return false;
    const auto Marker=FOGEntityId::NewId();
    if (!TestTrue(TEXT("Write a canonical marker"),Store.UpsertEntity(Marker,TEXT("npc"),0,TEXT("{}"),Error))) return false;
    TestFalse(TEXT("Restore rejects unrelated source before replacing the World"),Store.RestoreFrom(Unrelated,Error));
    bool Found=false; FName Kind; FString State; int64 Tick=INDEX_NONE;
    TestTrue(TEXT("Original marker survives rejected restore"),Store.TryReadEntity(Marker,Found,Kind,State,Tick,Error) && Found);
    TestEqual(TEXT("Restore admission did not checkpoint unrelated bytes"),Files.FileSize(*Wal),PriorWal);

    const FString Snapshot=Root/TEXT("snapshot.db");
    if (!TestTrue(TEXT("Capture actual canonical recovery image"),Store.BackupTo(Snapshot,Error))) return false;
    const auto Extra=FOGEntityId::NewId();
    if (!TestTrue(TEXT("Mutate only the isolated canonical fixture"),Store.UpsertEntity(Extra,TEXT("npc"),1,TEXT("{}"),Error))) return false;
    if (!TestTrue(TEXT("Restore from admitted compatible snapshot"),Store.RestoreFrom(Snapshot,Error))) return false;
    Found=false;
    TestTrue(TEXT("Snapshot preserves original marker"),Store.TryReadEntity(Marker,Found,Kind,State,Tick,Error) && Found);
    Found=true;
    TestTrue(TEXT("Snapshot replacement removes later fixture-only state"),Store.TryReadEntity(Extra,Found,Kind,State,Tick,Error) && !Found);
    Store.Close();

    FOGSQLiteWorldStore History;
    if (!TestTrue(TEXT("Open exact read-only canonical image"),History.OpenReadOnlyExisting(Live,Error))) return false;
    TestFalse(TEXT("Read-only image cannot begin a writer"),History.BeginTransaction(Error));
    TestFalse(TEXT("Read-only image cannot checkpoint"),History.Checkpoint(Error));
    TestFalse(TEXT("Read-only image cannot restore"),History.RestoreFrom(Snapshot,Error));
    return true;
}

#endif
