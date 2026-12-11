#if WITH_DEV_AUTOMATION_TESTS
#include "Persistence/OGSQLiteWorldStore.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
namespace
{
struct FCommittedEventFixture
{
    FOGSQLiteWorldStore Store; FString Path,Error;
    ~FCommittedEventFixture() { Store.Close(); if (!Path.IsEmpty()) IFileManager::Get().Delete(*Path); }
    bool Open()
    {
        const auto Folder=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("Automation"));
        IFileManager::Get().MakeDirectory(*Folder,true);
        Path=FPaths::Combine(Folder,FGuid::NewGuid().ToString(EGuidFormats::Digits)+TEXT(".eventfeed.db"));
        return Store.Open(Path,Error);
    }
    FOGWorldEvent Event()
    {
        FOGWorldEvent E; E.EventId=FOGEntityId::NewId(); E.EventType=TEXT("test.actual_committed_event");
        E.PayloadJson=TEXT("{}"); return E;
    }
};
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCommittedEventSavepointTest,
    "OfflineGame.Persistence.EventFeed.OnlySuccessfulOuterCommitPublishes",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCommittedEventSavepointTest::RunTest(const FString&)
{
    FCommittedEventFixture F; if (!F.Open()) return false;
    auto Feed=F.Store.GetCommittedEventFeed(); TArray<FOGWorldEvent> Seen; int32 Batches=0;
    const auto Handle=Feed->AddLambda([&](const TArray<FOGWorldEvent>& Batch){Seen.Append(Batch); ++Batches;});
    const auto A=F.Event(),B=F.Event(),C=F.Event(),D=F.Event();
    if (!F.Store.BeginTransaction(F.Error) || !F.Store.AppendWorldEvent(A,F.Error) ||
        !F.Store.BeginTransaction(F.Error) || !F.Store.AppendWorldEvent(B,F.Error) ||
        !F.Store.RollbackTransaction(F.Error) || !F.Store.AppendWorldEvent(C,F.Error) ||
        !F.Store.BeginTransaction(F.Error) || !F.Store.AppendWorldEvent(D,F.Error) ||
        !F.Store.CommitTransaction(F.Error)) return false;
    TestEqual(TEXT("Released inner savepoint does not publish gameplay feedback"),Batches,0);
    if (!F.Store.CommitTransaction(F.Error)) return false;
    TestEqual(TEXT("One actual outer commit publishes one batch"),Batches,1);
    if (!TestEqual(TEXT("Only retained events are published"),Seen.Num(),3)) return false;
    TestEqual(TEXT("First actual event retains order"),Seen[0].EventId,A.EventId);
    TestEqual(TEXT("Rolled-back inner event is absent"),Seen[1].EventId,C.EventId);
    TestEqual(TEXT("Committed inner event retains order"),Seen[2].EventId,D.EventId);
    Feed->Remove(Handle); return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCommittedEventRollbackTest,
    "OfflineGame.Persistence.EventFeed.RollbackAndRejectedAppendNeverAnimate",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCommittedEventRollbackTest::RunTest(const FString&)
{
    FCommittedEventFixture F; if (!F.Open()) return false;
    auto Feed=F.Store.GetCommittedEventFeed(); int32 Count=0;
    const auto Handle=Feed->AddLambda([&](const TArray<FOGWorldEvent>& Batch){Count+=Batch.Num();});
    const auto A=F.Event();
    if (!F.Store.BeginTransaction(F.Error) || !F.Store.AppendWorldEvent(A,F.Error) || !F.Store.RollbackTransaction(F.Error)) return false;
    TestEqual(TEXT("A rolled-back transaction emits nothing"),Count,0);
    if (!F.Store.AppendWorldEvent(A,F.Error)) return false;
    TestEqual(TEXT("Successful autocommit emits its actual event"),Count,1);
    TestFalse(TEXT("A duplicate event is rejected"),F.Store.AppendWorldEvent(A,F.Error));
    TestEqual(TEXT("Rejected append emits no extra feedback"),Count,1);

    const auto Aborted=F.Event(), AfterAbort=F.Event();
    if (!F.Store.BeginTransaction(F.Error) || !F.Store.BeginTransaction(F.Error) ||
        !F.Store.AppendWorldEvent(Aborted,F.Error)) return false;
    const auto AbortSql=FString::Printf(
        TEXT("INSERT OR ROLLBACK INTO world_events(event_id,event_type,world_tick) VALUES('%s','test.abort',0);"),
        *Aborted.EventId.ToString());
    TestFalse(TEXT("SQLite conflict aborts both scopes"),F.Store.ExecuteSql(AbortSql,F.Error));
    TestFalse(TEXT("An aborted parent cannot open a new child"),F.Store.BeginTransaction(F.Error));
    TestFalse(TEXT("An aborted child cannot commit"),F.Store.CommitTransaction(F.Error));
    TestFalse(TEXT("An event cannot escape the aborted scope"),F.Store.AppendWorldEvent(AfterAbort,F.Error));
    TestTrue(TEXT("Rollback acknowledges SQLite already removed every scope"),F.Store.RollbackTransaction(F.Error));
    TestFalse(TEXT("No phantom transaction remains"),F.Store.IsWriteTransactionActive());
    TestEqual(TEXT("No abandoned receipts reach the feed"),Count,1);

    if (!F.Store.BeginTransaction(F.Error) || !F.Store.AppendWorldEvent(AfterAbort,F.Error) ||
        !F.Store.CommitTransaction(F.Error)) return false;
    TestEqual(TEXT("Only the new successful commit reaches the feed"),Count,2);
    bool bFound=false;
    FOGWorldEvent ReadEvent;
    TestTrue(TEXT("Read aborted event identity"),F.Store.TryReadWorldEvent(Aborted.EventId,bFound,ReadEvent,F.Error));
    TestFalse(TEXT("Aborted event was never persisted"),bFound);
    Feed->Remove(Handle); return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCommittedEventPayloadTest,
    "OfflineGame.Persistence.EventFeed.PayloadMatchesDurableReceipt",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCommittedEventPayloadTest::RunTest(const FString&)
{
    FCommittedEventFixture F; if (!F.Open()) return false;
    auto Feed=F.Store.GetCommittedEventFeed(); TArray<FOGWorldEvent> Seen;
    const auto Handle=Feed->AddLambda([&](const TArray<FOGWorldEvent>& Batch){Seen.Append(Batch);});
    auto Empty=F.Event(), Transactional=F.Event(), Explicit=F.Event();
    Empty.PayloadJson.Reset(); Transactional.PayloadJson.Reset();
    Explicit.PayloadJson=TEXT("{ \"kept\": 1 }");
    if (!F.Store.AppendWorldEvent(Empty,F.Error) || !F.Store.BeginTransaction(F.Error) ||
        !F.Store.AppendWorldEvent(Transactional,F.Error) ||
        !F.Store.AppendWorldEvent(Explicit,F.Error) || !F.Store.CommitTransaction(F.Error))
    { Feed->Remove(Handle); return false; }
    if (!TestEqual(TEXT("Both paths publish all three events"),Seen.Num(),3))
    { Feed->Remove(Handle); return false; }
    TestEqual(TEXT("Autocommit uses the canonical default"),Seen[0].PayloadJson,FString(TEXT("{}")));
    TestEqual(TEXT("A transaction uses the canonical default"),Seen[1].PayloadJson,FString(TEXT("{}")));
    TestEqual(TEXT("Non-empty payload is preserved exactly"),Seen[2].PayloadJson,Explicit.PayloadJson);
    for (const auto& Published:Seen)
    {
        bool Found=false; FOGWorldEvent Stored;
        if (!TestTrue(TEXT("Find the persisted receipt"),F.Store.TryReadWorldEvent(Published.EventId,Found,Stored,F.Error) && Found))
            continue;
        TestEqual(TEXT("Published receipt payload equals canonical replay"),Published.PayloadJson,Stored.PayloadJson);
    }
    Feed->Remove(Handle); return true;
}
#endif
