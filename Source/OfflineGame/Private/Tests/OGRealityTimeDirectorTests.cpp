#include "Persistence/OGSQLiteWorldStore.h"
#include "World/OGRealityGraphService.h"
#include "World/OGWorldDirectorService.h"
#include "World/OGWorldRegionManifest.h"
#include "World/OGWorldTimeService.h"
#include "Runtime/OGCanonicalClockRuntime.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/ScopeExit.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"

namespace
{
FString MakeRealityTimeTestDirectory()
{
    return FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("Automation"),
        FGuid::NewGuid().ToString(
            EGuidFormats::Digits));
}

bool PersistDirectorScope(
    FOGSQLiteWorldStore& Store,
    const FOGEntityId& ScopeId,
    FString& Error)
{
    return Store.UpsertEntity(
        ScopeId,
        FName(TEXT("ruler")),
        0,
        TEXT("{}"),
        Error);
}

FString ValidDirectorProvenance(
    const TCHAR* Reason)
{
    return FString::Printf(
        TEXT("{\"audit_reason\":\"%s\",")
        TEXT("\"world_state_inputs\":{\"test_state\":1},")
        TEXT("\"package_versions\":{\"test:package\":3},")
        TEXT("\"participating_content_ids\":[\"test:character.alpha\"]}"),
        Reason);
}
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGCanonicalDueTieReplayTest,
    "OfflineGame.Core.Clock.DueTiePreservesCanonicalRegistrationOrderAfterReopen",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FOGCanonicalDueTieReplayTest::RunTest(const FString&)
{
    const FString Directory = MakeRealityTimeTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory, true);
    const FString Database = FPaths::Combine(Directory, TEXT("due-tie.db"));
    FOGSQLiteWorldStore Store;
    FString Error;
    const auto Scope = FOGEntityId::NewId();
    if (!TestTrue(TEXT("Open isolated schedule store"),
        Store.Open(Database, Error) && PersistDirectorScope(Store, Scope, Error))) return false;

    FOGCanonicalClockPolicy Policy;
    Policy.PolicyId = TEXT("test.clock"); Policy.Version = 1; Policy.RateDenominator = 1;
    Policy.WorldRateNumerator = 2; Policy.RulerRateNumerator = 1; Policy.OfflineRateNumerator = 1;
    Policy.TurnLocalRateDivisor = 2; Policy.MaxDueActionsPerPump = 1;
    Policy.CalendarId = FOGContentId(TEXT("test:calendar.clock")); Policy.LocalTicksPerDay = 1; Policy.DaysPerMonth = 1;
    const FName Key = TEXT("test.equal_due_actions");
    FOGWorldDirectorScheduleRequest Request;
    Request.ContentId = FOGContentId(TEXT("test:director.equal_due"));
    Request.EarliestStartWorldTick = Request.LatestStartWorldTick = 1;
    Request.ResolutionSeed = 17;
    Request.DecisionProvenanceJson = ValidDirectorProvenance(TEXT("first equal candidate"));
    FOGWorldDirectorScheduleRecord A, B;
    FOGWorldDirectorService Director(Store);
    if (!TestTrue(TEXT("Schedule first equal candidate"), Director.ScheduleEligibleContent(Request, A, Error))) return false;
    Request.DecisionProvenanceJson = ValidDirectorProvenance(TEXT("second equal candidate"));
    if (!TestTrue(TEXT("Schedule second equal candidate"), Director.ScheduleEligibleContent(Request, B, Error))) return false;

    // Register the lexical larger ID first so the previous GUID tiebreak
    // necessarily took the opposite decision while all authored keys tie.
    const bool bAGuidFirst = A.ScheduleId.ToString() < B.ScheduleId.ToString();
    const FOGEntityId RegisteredFirst = bAGuidFirst ? B.ScheduleId : A.ScheduleId;
    const FOGEntityId RegisteredSecond = bAGuidFirst ? A.ScheduleId : B.ScheduleId;
    {
        FOGCanonicalClockRuntime Clock(Store);
        if (!TestTrue(TEXT("Save ordered due registry"), Clock.LoadOrCreate(Policy, 0, Error) &&
            Clock.RegisterDueAction(RegisteredFirst, Key, Scope, 0, 0, false, false, Error) &&
            Clock.RegisterDueAction(RegisteredSecond, Key, Scope, 0, 0, false, false, Error))) return false;
    }
    Store.Close();
    if (!TestTrue(TEXT("Reopen saved due registry"), Store.Open(Database, Error))) return false;

    FOGCanonicalClockRuntime Reopened(Store);
    if (!TestTrue(TEXT("Load ordered due registry"), Reopened.LoadOrCreate(Policy, 0, Error))) return false;
    TArray<FOGEntityId> Resolved;
    Reopened.RegisterResolver(Key, [&](IOGWorldStore&, const FOGWorldDirectorScheduleRecord& Schedule,
        int64, bool, FString& Outcome, FString&)
    {
        Resolved.Add(Schedule.ScheduleId);
        Outcome = TEXT("{}");
        return true;
    });
    if (!TestTrue(TEXT("Resolve only one candidate per pump"),
        Reopened.CatchupOffline(1, Error) && Resolved.Num() == 1)) return false;
    TestTrue(TEXT("Earlier persisted registration resolves before lexical GUID"),
        Resolved[0] == RegisteredFirst);
    if (!TestTrue(TEXT("Resolve remaining equal candidate"),
        Reopened.CatchupOffline(1, Error) && Resolved.Num() == 2)) return false;
    TestTrue(TEXT("Later registration still resolves next"), Resolved[1] == RegisteredSecond);
    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGCanonicalOfflineCatchupBudgetTest,
    "OfflineGame.Core.Clock.CatchupLossBudgetSurvivesRetryAndRestart",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGCanonicalOfflineCatchupBudgetTest::RunTest(const FString&)
{
    const FString Directory=MakeRealityTimeTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory,true);
    const FString Database=FPaths::Combine(Directory,TEXT("catchup-budget.db"));
    FOGSQLiteWorldStore Store;
    FString Error;
    const FOGEntityId Scope=FOGEntityId::NewId(), OtherScope=FOGEntityId::NewId();
    if (!TestTrue(TEXT("Create isolated sovereign scopes"), Store.Open(Database,Error) &&
        PersistDirectorScope(Store,Scope,Error) && PersistDirectorScope(Store,OtherScope,Error))) return false;
    FOGCanonicalClockPolicy Policy;
    Policy.PolicyId=TEXT("test.clock"); Policy.Version=1; Policy.RateDenominator=1;
    Policy.WorldRateNumerator=2; Policy.RulerRateNumerator=1; Policy.OfflineRateNumerator=1;
    Policy.TurnLocalRateDivisor=2; Policy.MaxDueActionsPerPump=1;
    Policy.CalendarId=FOGContentId(TEXT("test:calendar.clock")); Policy.LocalTicksPerDay=1; Policy.DaysPerMonth=1;
    FOGWorldDirectorService Director(Store);
    const FName Key=TEXT("test.catchup_budget");
    const FOGContentId First(TEXT("test:budget.first")), Deferred(TEXT("test:budget.deferred")),
        Other(TEXT("test:budget.other")), Locked(TEXT("test:budget.locked")), Next(TEXT("test:budget.next"));
    TArray<FOGContentId> Committed;
    bool bInjectFailure=true;
    auto Resolver=[&](IOGWorldStore&,const FOGWorldDirectorScheduleRecord& Schedule,int64,bool bOffline,
        FString& Outcome,FString& Failure)
    {
        if (bInjectFailure)
        { bInjectFailure=false; Failure=TEXT("Injected consequence failure"); return false; }
        TestEqual(TEXT("A deferred event executes only during active progression"),bOffline,Schedule.ContentId!=Deferred);
        Committed.Add(Schedule.ContentId);
        Outcome=TEXT("{}");
        return true;
    };
    auto Register=[&](FOGCanonicalClockRuntime& Clock, const FOGContentId& Id,const FOGEntityId& Owner,
        int64 Tick,int32 Loss,bool bLocked)
    {
        FOGWorldDirectorScheduleRequest Request;
        Request.ContentId=Id; Request.EarliestStartWorldTick=Tick; Request.LatestStartWorldTick=Tick;
        Request.DecisionProvenanceJson=ValidDirectorProvenance(TEXT("cumulative budget fixture"));
        FOGWorldDirectorScheduleRecord Schedule;
        return Director.ScheduleEligibleContent(Request,Schedule,Error) &&
            Clock.RegisterDueAction(Schedule.ScheduleId,Key,Owner,Loss,1500,bLocked,false,Error);
    };
    auto CheckGovernor=[&](int32 Count,int64 Cumulative,int32 Reports)
    {
        TArray<FOGWorldEvent> Decisions;
        TArray<FOGReportRecord> Inbox;
        FOGOfflineSimulationStateRecord Snapshot; bool Found=false;
        TestTrue(TEXT("Read canonical governor evidence"),
            Store.ListWorldEvents(Scope,TEXT("world_director.offline_catchup_governed"),false,20,Decisions,Error) &&
            Store.ListReportsByOwner(Scope,Inbox,Error) &&
            Store.TryReadOfflineSimulationState(Scope,Found,Snapshot,Error) && Found);
        TestEqual(TEXT("Only committed decisions entered the event history"),Decisions.Num(),Count);
        TestEqual(TEXT("Deferred entry creates exactly one active report"),Inbox.Num(),Reports);
        if (Count>0)
        {
            TSharedPtr<FJsonObject> Audit;
            double Spent=-1;
            TestTrue(TEXT("Read the persisted aggregate loss"),
                FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Snapshot.GovernorStateJson),Audit) && Audit &&
                Audit->TryGetNumberField(TEXT("cumulative_new_loss_bps"),Spent));
            TestEqual(TEXT("Canonical consumed budget matches executed nonexempt losses"),Spent,static_cast<double>(Cumulative));
        }
    };
    {
        FOGCanonicalClockRuntime Clock(Store);
        if (!TestTrue(TEXT("Initialize clock and register independent due losses"),Clock.LoadOrCreate(Policy,0,Error) &&
            Register(Clock,First,Scope,1,1000,false) && Register(Clock,Deferred,Scope,2,1000,false) &&
            Register(Clock,Other,OtherScope,3,1000,false) && Register(Clock,Locked,Scope,4,3000,true) &&
            Register(Clock,Next,Scope,10,1000,false))) return false;
        Clock.RegisterResolver(Key,Resolver);
        TestFalse(TEXT("Failed consequence rolls back tentative budget and receipt"),Clock.CatchupOffline(1,Error));
        CheckGovernor(0,0,0);
        if (!TestTrue(TEXT("Retry first loss in its existing catch-up interval"),Clock.CatchupOffline(1,Error))) return false;
        CheckGovernor(1,1000,0);
    }
    Store.Close();
    if (!TestTrue(TEXT("Reopen canonical catch-up mid-interval"),Store.Open(Database,Error))) return false;
    {
        FOGCanonicalClockRuntime Clock(Store);
        if (!TestTrue(TEXT("Recover the same open offline interval"),Clock.LoadOrCreate(Policy,1,Error))) return false;
        Clock.RegisterResolver(Key,Resolver);
        if (!TestTrue(TEXT("A new due action cannot spend the same scope's remaining budget twice"),
            Clock.CatchupOffline(2,Error))) return false;
        CheckGovernor(2,1000,1);
        TestTrue(TEXT("Over-budget resolver has not run offline"),!Committed.Contains(Deferred));
        if (!TestTrue(TEXT("Another sovereign scope retains its own budget"),Clock.CatchupOffline(3,Error))) return false;
        TestTrue(TEXT("Independent scope resolved"),Committed.Contains(Other));
        if (!TestTrue(TEXT("Pre-logout causal lock stays exempt"),Clock.CatchupOffline(4,Error))) return false;
        CheckGovernor(3,1000,1);
        TestTrue(TEXT("Pre-logout locked resolver ran"),Committed.Contains(Locked));
        if (!TestTrue(TEXT("Anchor active time without triggering irreversible collapse"),Clock.PumpOnline(1.0,4,Error))) return false;
        TestTrue(TEXT("Anchor alone does not resolve a deferred crisis"),!Committed.Contains(Deferred));
        if (!TestTrue(TEXT("Resume through an actual active clock step"),Clock.PumpOnline(1.0015,5,Error))) return false;
        TestTrue(TEXT("The deferred resolver ran during the active session"),Committed.Contains(Deferred));
        if (!TestTrue(TEXT("The next distinct catch-up gets a new budget"),Clock.CatchupOffline(12,Error))) return false;
        CheckGovernor(4,1000,1);
        TestTrue(TEXT("A new interval can commit genuinely caused loss"),Committed.Contains(Next));
    }
    Store.Close(); IFileManager::Get().DeleteDirectory(*Directory,false,true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGCanonicalDueActionAtomicTest,
    "OfflineGame.Core.Clock.DueActionConsequencesAreAtomic",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGCanonicalDueActionAtomicTest::RunTest(const FString& Parameters)
{
    const FString Directory = MakeRealityTimeTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory,true);
    const FString Database = FPaths::Combine(Directory,TEXT("due-atomic.db"));
    FOGSQLiteWorldStore Store;
    FString Error;
    if (!TestTrue(TEXT("Open isolated store"),Store.Open(Database,Error))) return false;
    const FOGEntityId Scope=FOGEntityId::NewId(), Effect=FOGEntityId::NewId();
    if (!TestTrue(TEXT("Persist scope"),PersistDirectorScope(Store,Scope,Error))) return false;
    FOGCanonicalClockPolicy Policy;
    Policy.PolicyId=TEXT("test.clock"); Policy.Version=1; Policy.RateDenominator=1;
    Policy.WorldRateNumerator=2; Policy.RulerRateNumerator=1; Policy.OfflineRateNumerator=1;
    Policy.TurnLocalRateDivisor=2; Policy.MaxDueActionsPerPump=4;
    Policy.CalendarId=FOGContentId(TEXT("test:calendar.clock")); Policy.LocalTicksPerDay=1; Policy.DaysPerMonth=1;
    FOGWorldDirectorService Director(Store);
    FOGWorldDirectorScheduleRequest Request;
    Request.ContentId=FOGContentId(TEXT("test:due.atomic"));
    Request.EarliestStartWorldTick=1; Request.LatestStartWorldTick=1;
    Request.DecisionProvenanceJson=ValidDirectorProvenance(TEXT("atomic failure injection"));
    FOGWorldDirectorScheduleRecord Schedule;
    if (!TestTrue(TEXT("Schedule due action"),Director.ScheduleEligibleContent(Request,Schedule,Error))) return false;
    const FName Key(TEXT("test.atomic_due"));
    int32 Calls=0;
    auto Resolver=[&](IOGWorldStore& S,const FOGWorldDirectorScheduleRecord&,int64 Tick,bool,FString& Outcome,FString& Err)
    {
        ++Calls;
        TestTrue(TEXT("Resolver executes within dispatcher transaction"),S.IsWriteTransactionActive());
        if (!S.BeginTransaction(Err)) return false;
        if (!S.UpsertEntity(Effect,FName(TEXT("test.effect")),Tick,TEXT("{}"),Err))
        { FString R; S.RollbackTransaction(R); return false; }
        if (!S.CommitTransaction(Err)) { FString R; S.RollbackTransaction(R); return false; }
        if (Calls==1) { Err=TEXT("Injected resolver failure after nested commit"); return false; }
        Outcome=Calls==2?TEXT("[]"):TEXT("{}");
        return true;
    };
    auto Inspect=[&](bool Completed)
    {
        bool Found=false;
        FOGWorldDirectorScheduleRecord Read;
        TestTrue(TEXT("Read durable schedule"),Store.TryReadWorldDirectorSchedule(Schedule.ScheduleId,Found,Read,Error)&&Found);
        TestEqual(TEXT("Schedule state matches whole outcome"),Read.Status,FName(Completed?TEXT("completed"):TEXT("scheduled")));
        FName Kind; FString Json; int64 Created=0; Found=false;
        TestTrue(TEXT("Read effect"),Store.TryReadEntity(Effect,Found,Kind,Json,Created,Error));
        TestEqual(TEXT("Effect commits only with valid completion"),Found,Completed);
        FOGOfflineSimulationStateRecord Governor; Found=false;
        TestTrue(TEXT("Read governor"),Store.TryReadOfflineSimulationState(Scope,Found,Governor,Error)&&Found);
        TestEqual(TEXT("Governor rollback agrees with consequences"),Governor.LastCatchupWorldTick,Completed?int64(1):int64(0));
        TestFalse(TEXT("No leaked write transaction"),Store.IsWriteTransactionActive());
    };
    {
        FOGCanonicalClockRuntime Clock(Store);
        if (!TestTrue(TEXT("Initialize clock"),Clock.LoadOrCreate(Policy,0,Error))) return false;
        Clock.RegisterResolver(Key,Resolver);
        // Failing after a valid first registration must leave neither its
        // initial governor boundary nor its in-memory due entry behind.
        if (!TestTrue(TEXT("Begin originating transaction"),Store.BeginTransaction(Error))) return false;
        TestFalse(TEXT("Standalone registration cannot publish into an unknown outer transaction"),
            Clock.RegisterDueAction(Schedule.ScheduleId,Key,Scope,0,0,false,false,Error));
        if (!TestTrue(TEXT("Begin nested transaction"),Store.BeginTransaction(Error))) return false;
        TestFalse(TEXT("Nested transaction cannot masquerade as originating root"),
            Clock.CommitTransactionWithDueActions({Schedule.ScheduleId},Key,Scope,Error));
        if (!TestTrue(TEXT("Close nested savepoint"),Store.RollbackTransaction(Error))) return false;
        TestFalse(TEXT("Second invalid schedule aborts whole staged registration"),
            Clock.CommitTransactionWithDueActions({Schedule.ScheduleId,FOGEntityId::NewId()},Key,Scope,Error));
        bool BoundaryFound=false;
        FOGOfflineSimulationStateRecord Boundary;
        TestTrue(TEXT("Read staged governor boundary"),Store.TryReadOfflineSimulationState(Scope,BoundaryFound,Boundary,Error));
        TestFalse(TEXT("Failed batch leaves no governor boundary"),BoundaryFound);
        if (!TestTrue(TEXT("Rollback originating transaction"),Store.RollbackTransaction(Error))) return false;
        if (!TestTrue(TEXT("Begin retry originating transaction"),Store.BeginTransaction(Error))) return false;
        if (!TestTrue(TEXT("Persist due action with originating root"),
            Clock.CommitTransactionWithDueActions({Schedule.ScheduleId},Key,Scope,Error))) return false;
        TestFalse(TEXT("Root and staged savepoint both committed"),Store.IsWriteTransactionActive());
        if (!TestTrue(TEXT("Idempotent standalone registration"),Clock.RegisterDueAction(Schedule.ScheduleId,Key,Scope,0,0,false,false,Error))) return false;
        // A later governor boundary rejects a clock session boundary.  The
        // failed update must not publish the later UTC anchor in SQLite or RAM.
        const FOGEntityId FutureScope=FOGEntityId::NewId();
        if (!TestTrue(TEXT("Persist future scope"),PersistDirectorScope(Store,FutureScope,Error))) return false;
        FOGWorldDirectorScheduleRequest FutureRequest=Request;
        FutureRequest.ContentId=FOGContentId(TEXT("test:due.future"));
        FutureRequest.EarliestStartWorldTick=100;
        FutureRequest.LatestStartWorldTick=100;
        FOGWorldDirectorScheduleRecord FutureSchedule;
        if (!TestTrue(TEXT("Schedule future action"),Director.ScheduleEligibleContent(FutureRequest,FutureSchedule,Error))) return false;
        if (!TestTrue(TEXT("Register future scope"),Clock.RegisterDueAction(FutureSchedule.ScheduleId,Key,FutureScope,0,0,false,false,Error))) return false;
        if (!TestTrue(TEXT("Advance only future governor boundary"),Director.RecordActiveSessionBoundary(FutureScope,1,Error))) return false;
        TestFalse(TEXT("Reject inconsistent scope boundary"),Clock.RecordBoundary(10,Error));
        TestFalse(TEXT("Boundary failure closes transaction"),Store.IsWriteTransactionActive());
        TestFalse(TEXT("Resolver failure rejects due resolution"),Clock.CatchupOffline(1,Error));
        TestEqual(TEXT("Elapsed time still committed once"),Clock.GetCanonicalWorldTick(),int64(1));
        Inspect(false);
    }
    Store.Close();
    if (!TestTrue(TEXT("Reopen after failure"),Store.Open(Database,Error))) return false;
    {
        FOGCanonicalClockRuntime Clock(Store);
        if (!TestTrue(TEXT("Recover persisted clock"),Clock.LoadOrCreate(Policy,1,Error))) return false;
        Clock.RegisterResolver(Key,Resolver);
        TestFalse(TEXT("Invalid completion rolls back resolver writes"),Clock.CatchupOffline(1,Error));
        Inspect(false);
        TestTrue(TEXT("Retry commits one complete outcome"),Clock.CatchupOffline(1,Error));
        Inspect(true);
        TestEqual(TEXT("Retry does not duplicate elapsed time"),Clock.GetCanonicalWorldTick(),int64(1));
    }
    Store.Close();
    if (!TestTrue(TEXT("Reopen completed outcome"),Store.Open(Database,Error))) return false;
    {
        FOGCanonicalClockRuntime Clock(Store);
        if (!TestTrue(TEXT("Recover completed clock"),Clock.LoadOrCreate(Policy,1,Error))) return false;
        Clock.RegisterResolver(Key,Resolver);
        TestTrue(TEXT("No replay of completed action"),Clock.CatchupOffline(1,Error));
        TestEqual(TEXT("Exactly two failed attempts and one committed attempt"),Calls,3);
        Inspect(true);
    }
    Store.Close(); IFileManager::Get().DeleteDirectory(*Directory,false,true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGWorldTimeExactEndpointTest,
    "OfflineGame.World.Time.ExactRepresentableRationalEndpoints",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGWorldTimeExactEndpointTest::RunTest(const FString& Parameters)
{
    const FString Directory=MakeRealityTimeTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory,true);
    FOGSQLiteWorldStore Store;
    FString Error;
    if (!TestTrue(TEXT("Open isolated current world store"),Store.Open(FPaths::Combine(Directory,TEXT("wide-time.db")),Error))) return false;
    FOGWorldTimeService Time(Store);
    FOGTimeDomainRecord D; D.TimeDomainId=FOGEntityId::NewId();
    auto Check=[&](int64 Tick,int64 Parent,int64 Local,int64 N,int64 Den,bool Valid,int64 Expected)
    {
        D.ParentEpochTick=Parent; D.LocalEpochTick=Local; D.RateNumerator=N; D.RateDenominator=Den;
        if (!TestTrue(TEXT("Persist exact rational domain"),Time.SaveTimeDomain(D,0,Error))) return;
        FOGLocalTimeProjection Projection;
        const bool Projected=Time.ProjectCanonicalTick(D.TimeDomainId,Tick,Projection,Error);
        TestEqual(TEXT("Exact final endpoint representability"),Projected,Valid);
        if (Projected && Valid) TestEqual(TEXT("Exact signed local tick"),Projection.LocalTick,Expected);
    };
    Check(MAX_int64-1,0,0,MAX_int64,MAX_int64,true,MAX_int64-1);
    Check(MAX_int64,MIN_int64,MIN_int64,1,1,true,MAX_int64);
    Check(MAX_int64,0,MIN_int64,2,1,true,MAX_int64-1);
    Check(0,MAX_int64,MAX_int64,2,1,true,-MAX_int64);
    Check(0,MAX_int64,0,1,2,true,-MAX_int64/2);
    Check(MAX_int64,0,0,2,1,false,0);
    Store.Close(); IFileManager::Get().DeleteDirectory(*Directory,false,true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGWorldTimeRetainedCalendarAuthorityTest,
    "OfflineGame.World.Time.RetainedAncestorMappingsQualifyActualElapsedCalendarTime",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGWorldTimeRetainedCalendarAuthorityTest::RunTest(const FString&)
{
    const FString Directory=MakeRealityTimeTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory,true);
    const FString Path=FPaths::Combine(Directory,TEXT("historical-ratios.db"));
    FOGSQLiteWorldStore Store;
    FString Error;
    ON_SCOPE_EXIT { Store.Close(); IFileManager::Get().DeleteDirectory(*Directory,false,true); };
    if (!Store.Open(Path,Error)) return false;
    FOGWorldTimeService Time(Store);
    FOGTimeDomainRecord Root,Child;
    Root.TimeDomainId=FOGEntityId::NewId(); Child.TimeDomainId=FOGEntityId::NewId();
    Child.ParentTimeDomainId=Root.TimeDomainId;
    Child.CalendarId=FOGContentId(TEXT("test:calendar.retained"));
    if (!Time.SaveTimeDomain(Root,0,Error) || !Time.SaveTimeDomain(Child,0,Error)) return false;

    // Continuous slowdown in an ancestor: 60 local ticks + 20, not the
    // 50 ticks obtained by applying the newer rate to the whole interval.
    Root.RateDenominator=2; Root.ParentEpochTick=60; Root.LocalEpochTick=60;
    if (!Time.SaveTimeDomain(Root,60,Error)) return false;
    Store.Close(); if (!Store.Open(Path,Error)) return false;
    FOGLocalTimeProjection Earlier;
    if (!Time.ProjectCanonicalTick(Child.TimeDomainId,20,Earlier,Error)) return false;
    TestEqual(TEXT("Earlier child date uses the original ancestor ratio"),Earlier.LocalTick,static_cast<int64>(20));
    const auto Calendar=FOGWorldTimeService::MakeFixedDayCalendarResolver(Child.CalendarId,1,70);
    bool Elapsed=false;
    if (!Time.HasStrictlyMoreThanCalendarDuration(Child.TimeDomainId,0,100,TEXT("month"),1,Calendar,Elapsed,Error))
        return false;
    TestTrue(TEXT("A continuous ancestor change preserves actual prior elapsed time"),Elapsed);

    // Replacing a local coordinate is not an interval of elapsed gameplay.
    Root.RateDenominator=1; Root.ParentEpochTick=110; Root.LocalEpochTick=1000;
    if (!Time.SaveTimeDomain(Root,110,Error)) return false;
    if (!Time.HasStrictlyMoreThanCalendarDuration(Child.TimeDomainId,0,120,TEXT("month"),1,Calendar,Elapsed,Error))
        return false;
    TestFalse(TEXT("A coordinate jump cannot qualify a month"),Elapsed);
    if (!Time.HasStrictlyMoreThanCalendarDuration(Child.TimeDomainId,0,181,TEXT("month"),1,Calendar,Elapsed,Error))
        return false;
    TestTrue(TEXT("Continuous time after a jump can still establish positive proof"),Elapsed);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGWorldTimeNestedProjectionTest,
    "OfflineGame.World.Time.NestedRationalProjectionAndCalendarResolver",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGWorldTimeNestedProjectionTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeRealityTimeTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("time.db"));
    IFileManager::Get().MakeDirectory(
        *Directory,
        true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(
        TEXT("Open schema-14 database"),
        Store.Open(
            DatabasePath,
            Error));
    TestEqual(
        TEXT("Schema version is current"),
        Store.GetSchemaVersion(
            Error),
        FOGSQLiteWorldStore::LatestSchemaVersion());

    const FOGEntityId RootId =
        FOGEntityId::NewId();
    const FOGEntityId ChildId =
        FOGEntityId::NewId();

    FOGWorldTimeService Time(
        Store);

    FOGTimeDomainRecord Root;
    Root.TimeDomainId =
        RootId;
    Root.RateNumerator = 2;
    Root.RateDenominator = 1;
    Root.ParentEpochTick = 0;
    Root.LocalEpochTick = 0;

    TestTrue(
        TEXT("Persist root Time Domain"),
        Time.SaveTimeDomain(
            Root,
            0,
            Error));

    FOGTimeDomainRecord Child;
    Child.TimeDomainId =
        ChildId;
    Child.ParentTimeDomainId =
        RootId;
    Child.RateNumerator = 1;
    Child.RateDenominator = 2;
    Child.ParentEpochTick = 0;
    Child.LocalEpochTick = 0;
    Child.CalendarId =
        FOGContentId(
            TEXT("test:calendar.child"));

    TestTrue(
        TEXT("Persist child Time Domain"),
        Time.SaveTimeDomain(
            Child,
            0,
            Error));

    FOGLocalTimeProjection Projection;
    TestTrue(
        TEXT("Project canonical tick through nested rational domains"),
        Time.ProjectCanonicalTick(
            ChildId,
            37,
            Projection,
            Error));
    TestEqual(
        TEXT("2x parent then 1/2x child preserves deterministic local tick"),
        Projection.LocalTick,
        static_cast<int64>(37));
    TestTrue(
        TEXT("Leaf authored calendar is preserved"),
        Projection.CalendarId ==
            Child.CalendarId);

    int32 ResolverCalls = 0;
    const FOGCalendarElapsedResolver Resolver =
        [&ResolverCalls](
            const FOGCalendarElapsedQuery& Query,
            bool& bOutElapsed,
            FString& OutError)
        {
            ++ResolverCalls;
            OutError.Reset();

            if (Query.CalendarId !=
                    FOGContentId(
                        TEXT("test:calendar.child")) ||
                Query.DurationKind !=
                    FName(TEXT("month")) ||
                Query.DurationCount != 1)
            {
                OutError =
                    TEXT("Unexpected authored calendar query.");
                return false;
            }

            // Test content defines one month as 30 local ticks. Production
            // calendars remain package/content data.
            const int64 MonthTicks = 30;
            const int64 Delta =
                Query.EndLocalTick -
                Query.StartLocalTick;
            bOutElapsed =
                Query.bStrictlyMoreThan
                    ? Delta > MonthTicks
                    : Delta >= MonthTicks;
            return true;
        };

    bool bElapsed = true;
    TestTrue(
        TEXT("Resolve exactly one authored month"),
        Time.HasStrictlyMoreThanCalendarDuration(
            ChildId,
            10,
            40,
            FName(TEXT("month")),
            1,
            Resolver,
            bElapsed,
            Error));
    TestFalse(
        TEXT("Exactly one month is not strictly more than one month"),
        bElapsed);

    TestTrue(
        TEXT("Resolve more than one authored month"),
        Time.HasStrictlyMoreThanCalendarDuration(
            ChildId,
            10,
            41,
            FName(TEXT("month")),
            1,
            Resolver,
            bElapsed,
            Error));
    TestTrue(
        TEXT("31 local ticks is strictly more than the test month"),
        bElapsed);
    TestEqual(
        TEXT("Calendar semantics are delegated on each query"),
        ResolverCalls,
        2);

    Root.ParentTimeDomainId =
        ChildId;
    TestFalse(
        TEXT("Time Domain cycle is rejected"),
        Time.SaveTimeDomain(
            Root,
            50,
            Error));

    Store.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGRealityGraphAndJunctionTest,
    "OfflineGame.World.Reality.GraphWorldRankAndJunctionLifecycle",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGRealityGraphAndJunctionTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeRealityTimeTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("reality.db"));
    IFileManager::Get().MakeDirectory(
        *Directory,
        true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(
        TEXT("Open database"),
        Store.Open(
            DatabasePath,
            Error));

    FOGWorldTimeService Time(
        Store);
    const FOGEntityId TimeDomainId =
        FOGEntityId::NewId();

    FOGTimeDomainRecord Domain;
    Domain.TimeDomainId =
        TimeDomainId;
    Domain.CalendarId =
        FOGContentId(
            TEXT("test:calendar.dimension"));
    TestTrue(
        TEXT("Persist Reality Time Domain"),
        Time.SaveTimeDomain(
            Domain,
            0,
            Error));

    const FOGEntityId DimensionId =
        FOGEntityId::NewId();
    const FOGEntityId WorldId =
        FOGEntityId::NewId();
    const FOGEntityId OtherWorldId =
        FOGEntityId::NewId();

    FOGRealityGraphService Reality(
        Store);

    FOGRealityNodeRecord Dimension;
    Dimension.RealityId =
        DimensionId;
    Dimension.Kind =
        FName(TEXT("dimension"));
    Dimension.TimeDomainId =
        TimeDomainId;
    Dimension.LawProfileId =
        FOGContentId(
            TEXT("test:law.dimension"));

    TestTrue(
        TEXT("Persist Dimension Reality node"),
        Reality.SaveRealityNode(
            Dimension,
            0,
            Error));

    FOGRealityNodeRecord World;
    World.RealityId =
        WorldId;
    World.ParentRealityId =
        DimensionId;
    World.Kind =
        FName(TEXT("world"));
    World.WorldRankId =
        FOGContentId(
            TEXT("test:world_rank.low"));
    World.TimeDomainId =
        TimeDomainId;

    TestTrue(
        TEXT("Persist child World Reality node"),
        Reality.SaveRealityNode(
            World,
            0,
            Error));

    FOGRealityNodeRecord OtherWorld =
        World;
    OtherWorld.RealityId =
        OtherWorldId;
    OtherWorld.WorldRankId =
        FOGContentId(
            TEXT("test:world_rank.high"));

    TestTrue(
        TEXT("Persist second World Reality node"),
        Reality.SaveRealityNode(
            OtherWorld,
            0,
            Error));

    Dimension.ParentRealityId =
        WorldId;
    TestFalse(
        TEXT("Reality parent cycle is rejected"),
        Reality.SaveRealityNode(
            Dimension,
            1,
            Error));

    TestTrue(
        TEXT("World Rank may change with explicit causal provenance"),
        Reality.SetWorldRank(
            WorldId,
            FOGContentId(
                TEXT("test:world_rank.mid")),
            10,
            TEXT("{\"cause\":\"anchor_stabilization\"}"),
            Error));

    bool bFound = false;
    FOGRealityNodeRecord StoredWorld;
    TestTrue(
        TEXT("Read evolved World"),
        Store.TryReadRealityNode(
            WorldId,
            bFound,
            StoredWorld,
            Error));
    TestTrue(
        TEXT("World exists"),
        bFound);
    TestTrue(
        TEXT("World Rank remains a content identity"),
        StoredWorld.WorldRankId ==
            FOGContentId(
                TEXT("test:world_rank.mid")));

    FOGJunctionRecord Junction;
    Junction.JunctionId =
        FOGEntityId::NewId();
    Junction.FromRealityId =
        WorldId;
    Junction.ToRealityId =
        OtherWorldId;
    Junction.State =
        FName(TEXT("closed"));
    Junction.StabilityBps = 7500;
    Junction.RequirementsJson =
        TEXT("{\"requires\":\"test:key.dimension\"}");

    TestTrue(
        TEXT("Persist causal Junction"),
        Reality.SaveJunction(
            Junction,
            10,
            Error));

    TestFalse(
        TEXT("Junction does not open when content requirements fail"),
        Reality.OpenJunction(
            Junction.JunctionId,
            20,
            false,
            Error));

    TestTrue(
        TEXT("Junction opens after requirements resolve true"),
        Reality.OpenJunction(
            Junction.JunctionId,
            21,
            true,
            Error));

    FOGJunctionRecord StoredJunction;
    bFound = false;
    TestTrue(
        TEXT("Read open Junction"),
        Store.TryReadJunction(
            Junction.JunctionId,
            bFound,
            StoredJunction,
            Error));
    TestTrue(
        TEXT("Junction exists"),
        bFound);
    TestEqual(
        TEXT("Junction is open"),
        StoredJunction.State,
        FName(TEXT("open")));

    auto Retargeted=StoredJunction;
    Retargeted.ToRealityId=DimensionId;
    TestFalse(TEXT("An opened Junction ID cannot silently acquire another endpoint"),
        Reality.SaveJunction(Retargeted,22,Error));

    TestTrue(
        TEXT("Close Junction causally"),
        Reality.CloseJunction(
            Junction.JunctionId,
            30,
            FName(TEXT("stability_failure")),
            Error));

    Store.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGWorldDirectorDeterminismAndBoundsTest,
    "OfflineGame.World.Director.DeterministicSchedulingBoundsAndProvenance",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGWorldDirectorDeterminismAndBoundsTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeRealityTimeTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("director.db"));
    IFileManager::Get().MakeDirectory(
        *Directory,
        true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(
        TEXT("Open database"),
        Store.Open(
            DatabasePath,
            Error));

    FOGWorldDirectorService Director(
        Store);

    FOGWorldDirectorScheduleRequest Request;
    Request.ContentId =
        FOGContentId(
            TEXT("test:event.crisis_alpha"));
    Request.TemplateId =
        FOGContentId(
            TEXT("test:template.crisis"));
    Request.EligibleSinceWorldTick = 100;
    Request.EarliestStartWorldTick = 120;
    Request.LatestStartWorldTick = 180;
    Request.PreferredStartWorldTick = 140;
    Request.PreferredEndWorldTick = 145;
    Request.ResolutionSeed = 0x5A17;
    Request.DecisionProvenanceJson =
        ValidDirectorProvenance(
            TEXT("eligible_window"));

    FOGWorldDirectorScheduleRecord First;
    FOGWorldDirectorScheduleRecord Second;
    auto UnboundedPreference=Request;
    UnboundedPreference.PreferredEndWorldTick=181;
    TestFalse(TEXT("Reject a preferred window outside authored hard bounds"),
        Director.ScheduleEligibleContent(UnboundedPreference,First,Error));
    UnboundedPreference.PreferredEndWorldTick.Reset();
    TestFalse(TEXT("Reject a partial preferred window"),
        Director.ScheduleEligibleContent(UnboundedPreference,First,Error));
    TestTrue(
        TEXT("Schedule first deterministic Director decision"),
        Director.ScheduleEligibleContent(
            Request,
            First,
            Error));
    TestTrue(
        TEXT("Schedule second replay-equivalent Director decision"),
        Director.ScheduleEligibleContent(
            Request,
            Second,
            Error));

    TestEqual(
        TEXT("Same seed and authored window resolve the same start tick"),
        First.ScheduledStartWorldTick,
        Second.ScheduledStartWorldTick);
    TestTrue(
        TEXT("Initial placement respects start of the distinct preferred window"),
        First.ScheduledStartWorldTick >=
            Request.PreferredStartWorldTick.GetValue());
    TestTrue(
        TEXT("Initial placement respects end of the distinct preferred window"),
        First.ScheduledStartWorldTick <=
            Request.PreferredEndWorldTick.GetValue());
    TArray<FOGWorldEvent> SchedulingEvents;
    TestTrue(TEXT("Original authored bounds remain durable for decision replay"),
        Store.ListWorldEvents(First.ScheduleId,TEXT("world_director.scheduled"),false,10,SchedulingEvents,Error) &&
        SchedulingEvents.Num()==1 && SchedulingEvents[0].PayloadJson.Contains(TEXT("\"preferred_start\":140")) &&
        SchedulingEvents[0].PayloadJson.Contains(TEXT("\"preferred_end\":145")));

    FOGWorldDirectorScheduleRequest Wide = Request;
    Wide.ContentId = FOGContentId(TEXT("test:event.wide_director"));
    Wide.EligibleSinceWorldTick = 9007199254740993LL;
    Wide.EarliestStartWorldTick = Wide.EligibleSinceWorldTick + 11;
    Wide.PreferredStartWorldTick = Wide.EarliestStartWorldTick + 10;
    Wide.PreferredEndWorldTick = Wide.EarliestStartWorldTick + 13;
    Wide.LatestStartWorldTick = Wide.EarliestStartWorldTick + 19;
    Wide.ResolutionSeed = -9007199254740993LL;
    FOGWorldDirectorScheduleRecord WideSchedule;
    if (!TestTrue(TEXT("Schedule wide Director seed and ticks"), Director.ScheduleEligibleContent(Wide, WideSchedule, Error))) return false;
    int64 ReplayedStart = 0;
    TestTrue(TEXT("Replay original placement from the exact versioned receipt"),
        Director.ReplayInitialScheduleStart(WideSchedule.ScheduleId, ReplayedStart, Error));
    TestEqual(TEXT("Wide seed and authored bounds survive parsed replay"), ReplayedStart, WideSchedule.ScheduledStartWorldTick);
    TArray<FOGWorldEvent> WideEvents;
    TestTrue(TEXT("Receipt keeps signed seed and decision epoch as exact JSON strings"),
        Store.ListWorldEvents(WideSchedule.ScheduleId, TEXT("world_director.scheduled"), false, 1, WideEvents, Error) &&
        WideEvents.Num() == 1 && WideEvents[0].PayloadJson.Contains(TEXT("\"seed_i64\":\"-9007199254740993\"")) &&
        WideEvents[0].PayloadJson.Contains(TEXT("\"decision_epoch_i64\":\"9007199254740993\"")));

    TestFalse(
        TEXT("Director cannot delay beyond authored latest-start bound"),
        Director.DelayScheduleWithinAuthoredBound(
            First.ScheduleId,
            Request.LatestStartWorldTick + 1,
            110,
            ValidDirectorProvenance(
                TEXT("illegal_delay")),
            Error));

    FString ChangedParticipants = ValidDirectorProvenance(TEXT("illegal_substitution"));
    ChangedParticipants.ReplaceInline(TEXT("test:character.alpha"), TEXT("test:character.beta"));
    TestFalse(TEXT("A valid timing delay cannot substitute composed participants"),
        Director.DelayScheduleWithinAuthoredBound(First.ScheduleId, Request.LatestStartWorldTick, 111,
            ChangedParticipants, Error));

    TestTrue(
        TEXT("Director may delay within authored bound"),
        Director.DelayScheduleWithinAuthoredBound(
            First.ScheduleId,
            Request.LatestStartWorldTick,
            111,
            ValidDirectorProvenance(
                TEXT("bounded_surprise_delay")),
            Error));

    auto AuthoredAction = Request;
    AuthoredAction.ContentId = FOGContentId(TEXT("test:event.generic_due"));
    AuthoredAction.TemplateId = FOGContentId();
    AuthoredAction.DecisionProvenanceJson = ValidDirectorProvenance(TEXT("born_action"));
    AuthoredAction.DecisionProvenanceJson.ReplaceInline(TEXT("\"audit_reason\""),
        TEXT("\"resolver_key\":\"test.born_resolver\",\"subject_id\":\"born_subject\",\"audit_reason\""));
    FOGWorldDirectorScheduleRecord Born, Delayed;
    if (!TestTrue(TEXT("Issue standalone execution provenance"), Director.ScheduleEligibleContent(AuthoredAction,Born,Error)))
        return false;
    FString Rerouted = ValidDirectorProvenance(TEXT("reroute"));
    Rerouted.ReplaceInline(TEXT("\"audit_reason\""), TEXT("\"resolver_key\":\"test.other_resolver\",\"audit_reason\""));
    TestFalse(TEXT("Uncomposed timing cannot take over a different resolver"),
        Director.DelayScheduleWithinAuthoredBound(Born.ScheduleId,AuthoredAction.LatestStartWorldTick,111,Rerouted,Error));
    bool bDelayed = false;
    TestTrue(TEXT("Uncomposed timing need not duplicate the original execution payload"),
        Director.DelayScheduleWithinAuthoredBound(Born.ScheduleId,AuthoredAction.LatestStartWorldTick,111,
            ValidDirectorProvenance(TEXT("timing_only")),Error) &&
        Store.TryReadWorldDirectorSchedule(Born.ScheduleId,bDelayed,Delayed,Error) && bDelayed);
    TestEqual(TEXT("Original execution basis survives independently"), Delayed.DecisionProvenanceJson, Born.DecisionProvenanceJson);
    TestFalse(TEXT("Outcome-only callers cannot release keyed authored actions"),
        Director.ActivateDueContent(Born.ScheduleId, AuthoredAction.LatestStartWorldTick, Error));
    const auto AuthoredScope = FOGEntityId::NewId();
    if (!PersistDirectorScope(Store, AuthoredScope, Error)) return false;
    FOGCanonicalClockPolicy AuthoredPolicy;
    AuthoredPolicy.PolicyId = TEXT("test.director_authored_owner"); AuthoredPolicy.Version = 1;
    AuthoredPolicy.RateDenominator = 1; AuthoredPolicy.WorldRateNumerator = 2;
    AuthoredPolicy.RulerRateNumerator = 1; AuthoredPolicy.OfflineRateNumerator = 1;
    AuthoredPolicy.TurnLocalRateDivisor = 2; AuthoredPolicy.MaxDueActionsPerPump = 4;
    AuthoredPolicy.CalendarId = FOGContentId(TEXT("test:calendar.director_owner"));
    AuthoredPolicy.LocalTicksPerDay = 1; AuthoredPolicy.DaysPerMonth = 1;
    FOGCanonicalClockRuntime AuthoredClock(Store);
    const FName AuthoredKey = TEXT("test.born_resolver");
    bool bResolved = false;
    AuthoredClock.RegisterResolver(AuthoredKey, [&](IOGWorldStore&, const FOGWorldDirectorScheduleRecord& Active,
        int64 Tick, bool, FString& Outcome, FString&)
    {
        FString GenericError;
        TestTrue(TEXT("Registered handler observes canonical activation"), Active.Status == TEXT("active"));
        TestFalse(TEXT("Even an active keyed schedule rejects generic completion"),
            Director.CompleteSchedule(Active.ScheduleId, Tick, TEXT("{}"), GenericError));
        bResolved = true;
        Outcome = TEXT("{}");
        return true;
    });
    if (!TestTrue(TEXT("Only registered clock execution activates and settles keyed content"),
            AuthoredClock.LoadOrCreate(AuthoredPolicy, 0, Error) &&
            AuthoredClock.RegisterDueAction(Born.ScheduleId, AuthoredKey, AuthoredScope, 0, 0, false, false, Error) &&
            AuthoredClock.CatchupOffline(AuthoredAction.LatestStartWorldTick, Error) && bResolved)) return false;

    int64 ReplayedBeforeDelay = 0;
    TestTrue(TEXT("Later delay does not rewrite the initial decision receipt"),
        Director.ReplayInitialScheduleStart(First.ScheduleId, ReplayedBeforeDelay, Error));
    TestEqual(TEXT("Replay returns initial, not delayed, placement"), ReplayedBeforeDelay, First.ScheduledStartWorldTick);

    TestFalse(TEXT("Retroactive delay cannot precede the latest canonical decision"),
        Director.DelayScheduleWithinAuthoredBound(First.ScheduleId, Request.LatestStartWorldTick, 110,
            ValidDirectorProvenance(TEXT("retroactive")), Error));
    auto Rewritten = First;
    Rewritten.LatestStartWorldTick = Request.LatestStartWorldTick + 10;
    TestFalse(TEXT("Raw store rejects rewritten authored bounds"),
        Store.UpsertWorldDirectorSchedule(Rewritten, 112, Error));
    TestTrue(
        TEXT("Catch-up observation activates due content at scheduled canonical start"),
        Director.ActivateDueContent(
            First.ScheduleId,
            250,
            Error));

    FOGWorldDirectorScheduleRecord ActivatedSchedule;
    bool FoundActivation=false; FOGWorldEvent ActivationReceipt;
    if (!Store.TryReadWorldDirectorSchedule(First.ScheduleId,FoundActivation,ActivatedSchedule,Error) || !FoundActivation)
        return false;
    TestTrue(TEXT("Exact activation can be observed at effective scheduled tick after catch-up"),
        Director.ReadCanonicalActivation(ActivatedSchedule,Request.LatestStartWorldTick,ActivationReceipt,Error));
    auto WrongSeed=ActivatedSchedule;
    WrongSeed.ResolutionSeed^=1;
    TestFalse(TEXT("Typed content and event tick alone cannot bless a mismatched authored seed"),
        Director.ReadCanonicalActivation(WrongSeed,250,ActivationReceipt,Error));

    TestFalse(TEXT("Map visibility cannot observe the release before its exact causal tick"),
        FOGWorldRegionManifest::HasCommittedFirstRelease(Store,Request.ContentId,
            Request.LatestStartWorldTick-1,Error));
    TestTrue(TEXT("Map visibility recognizes the exact committed Director release"),
        FOGWorldRegionManifest::HasCommittedFirstRelease(Store,Request.ContentId,
            Request.LatestStartWorldTick,Error));

    FOGContentUnlockStateRecord Unwitnessed;
    Unwitnessed.ContentId=FOGContentId(TEXT("test:event.unwitnessed_release"));
    Unwitnessed.State=FName(TEXT("eligible"));
    Unwitnessed.bHasEligibleWorldTick=true;
    Unwitnessed.EligibleWorldTick=100;
    TestFalse(TEXT("Raw store cannot pin eligibility without an actual Director admission"),
        Store.UpsertContentUnlockState(Unwitnessed,Error));
    auto EligibilityRequest = Request;
    EligibilityRequest.ContentId = Unwitnessed.ContentId;
    FOGWorldDirectorScheduleRecord EligibilitySchedule;
    if (!TestTrue(TEXT("The actual Director admission establishes eligibility"),
        Director.ScheduleEligibleContent(EligibilityRequest, EligibilitySchedule, Error))) return false;
    auto UnissuedSchedule = EligibilitySchedule;
    UnissuedSchedule.ScheduleId = FOGEntityId::NewId();
    TestFalse(TEXT("Raw store cannot mint another schedule from that eligibility"),
        Store.UpsertWorldDirectorSchedule(UnissuedSchedule, Request.EligibleSinceWorldTick, Error));
    Unwitnessed.State=FName(TEXT("released"));
    Unwitnessed.bHasReleasedWorldTick=true;
    Unwitnessed.ReleasedWorldTick=Request.LatestStartWorldTick;
    TestFalse(TEXT("Reject standalone release without the owning Director activation"),
        Store.UpsertContentUnlockState(Unwitnessed,Error));
    TestFalse(TEXT("Unreleased content cannot grant authored map visibility"),
        FOGWorldRegionManifest::HasCommittedFirstRelease(Store,Unwitnessed.ContentId,250,Error));

    TArray<FOGWorldEvent> CompositionAudit;
    TestTrue(TEXT("Delay reason remains a separate decision and retains the exact due tick"),
        Store.ListWorldEvents(First.ScheduleId, TEXT("world_director.delayed"), false, 10, CompositionAudit, Error) &&
        CompositionAudit.Num() == 1 && CompositionAudit[0].PayloadJson.Contains(TEXT("bounded_surprise_delay")) &&
        CompositionAudit[0].PayloadJson.Contains(TEXT("\"new_start_i64\":\"180\"")));
    TestTrue(TEXT("Activation uses the original composition evidence"),
        Store.ListWorldEvents(First.ScheduleId, TEXT("world_director.activated"), false, 10, CompositionAudit, Error) &&
        CompositionAudit.Num() == 1 && CompositionAudit[0].PayloadJson.Contains(TEXT("test:character.alpha")) &&
        CompositionAudit[0].PayloadJson.Contains(TEXT("eligible_window")) &&
        !CompositionAudit[0].PayloadJson.Contains(TEXT("bounded_surprise_delay")));

    bool bUnlockFound = false;
    FOGContentUnlockStateRecord Unlock;
    TestTrue(
        TEXT("Read released content state"),
        Store.TryReadContentUnlockState(
            Request.ContentId,
            bUnlockFound,
            Unlock,
            Error));
    TestTrue(
        TEXT("Content release state exists"),
        bUnlockFound);
    TestEqual(
        TEXT("Release tick is effective scheduled start rather than reconnect time"),
        Unlock.ReleasedWorldTick,
        Request.LatestStartWorldTick);

    bool bScheduleFound = false;
    FOGWorldDirectorScheduleRecord Stored;
    TestTrue(
        TEXT("Read Director schedule"),
        Store.TryReadWorldDirectorSchedule(
            First.ScheduleId,
            bScheduleFound,
            Stored,
            Error));
    TestTrue(
        TEXT("Director schedule persists"),
        bScheduleFound);
    TestTrue(
        TEXT("Decision provenance is retained"),
        Stored.DecisionProvenanceJson.Contains(
            TEXT("package_versions")));
    TestEqual(
        TEXT("Deterministic resolution seed is retained"),
        Stored.ResolutionSeed,
        Request.ResolutionSeed);

    TestTrue(
        TEXT("Complete active Director event"),
        Director.CompleteSchedule(
            First.ScheduleId,
            300,
            TEXT("{\"result\":\"aftermath_persisted\"}"),
            Error));

    Stored.Status = FName(TEXT("scheduled"));
    TestFalse(TEXT("Completed schedule cannot be reopened by a stale writer"),
        Store.UpsertWorldDirectorSchedule(Stored, 301, Error));
    TestTrue(TEXT("A deferred activation uses observation time"),
        Director.ActivateDueContent(Second.ScheduleId, 250, Error, true));
    TestFalse(TEXT("Completion cannot predate a deferred actual activation"),
        Director.CompleteSchedule(Second.ScheduleId, 249, TEXT("{}"), Error));
    TestTrue(TEXT("Deferred activation completes causally"),
        Director.CompleteSchedule(Second.ScheduleId, 250, TEXT("{}"), Error));

    Store.Close();

    FOGSQLiteWorldStore Reopened;
    TestTrue(
        TEXT("Reopen Director database"),
        Reopened.Open(
            DatabasePath,
            Error));
    bScheduleFound = false;
    TestTrue(
        TEXT("Read completed schedule after restart"),
        Reopened.TryReadWorldDirectorSchedule(
            First.ScheduleId,
            bScheduleFound,
            Stored,
            Error));
    TestTrue(
        TEXT("Completed schedule survives restart"),
        bScheduleFound);
    TestEqual(
        TEXT("Completed status survives restart"),
        Stored.Status,
        FName(TEXT("completed")));

    TestTrue(TEXT("Completed Director release still grants historical map visibility after restart"),
        FOGWorldRegionManifest::HasCommittedFirstRelease(Reopened,Request.ContentId,300,Error));
    TestFalse(TEXT("An unwitnessed row remains hidden after restart"),
        FOGWorldRegionManifest::HasCommittedFirstRelease(Reopened,Unwitnessed.ContentId,300,Error));

    Reopened.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGWorldDirectorOfflineGovernorTest,
    "OfflineGame.World.Director.OfflineGovernorDefersNewCatastropheButPreservesLockedConsequences",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGWorldDirectorOfflineGovernorTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeRealityTimeTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("offline_governor.db"));
    IFileManager::Get().MakeDirectory(
        *Directory,
        true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(
        TEXT("Open database"),
        Store.Open(
            DatabasePath,
            Error));

    const FOGEntityId ScopeId =
        FOGEntityId::NewId();
    TestTrue(
        TEXT("Persist sovereign scope"),
        PersistDirectorScope(
            Store,
            ScopeId,
            Error));

    FOGWorldDirectorService Director(
        Store);
    TestTrue(
        TEXT("Record last active-session boundary"),
        Director.RecordActiveSessionBoundary(
            ScopeId,
            100,
            Error));

    FOGOfflineCatchupGovernorRequest Request;
    Request.ScopeEntityId =
        ScopeId;
    Request.CatchupWorldTick = 200;
    Request.RequestedNewIrreversibleLossBps = 1600;

    // Test-owned tuning input. Production value comes from the versioned tuning
    // set; the World Director service contains no 15% literal.
    Request.MaxNewIrreversibleLossBps = 1500;
    Request.DecisionStateJson =
        TEXT("{\"cause\":\"new_offline_conflict\"}");

    FOGOfflineCatchupGovernorResult Result;
    TestTrue(
        TEXT("Evaluate newly-generated loss beyond supplied ceiling"),
        Director.EvaluateOfflineCatchupGovernor(
            Request,
            Result,
            Error));
    TestTrue(
        TEXT("Excess newly-generated irreversible loss is deferred"),
        Result.bDeferred);
    TestEqual(
        TEXT("Deferred catastrophe commits no irreversible loss"),
        Result.ApprovedIrreversibleLossBps,
        0);

    Request.CatchupWorldTick = 201;
    Request.RequestedNewIrreversibleLossBps = 1000;
    Request.bWouldCauseProtectedCatastrophicCollapse =
        true;
    Request.DecisionStateJson =
        TEXT("{\"cause\":\"main_domain_collapse\"}");

    TestTrue(
        TEXT("Evaluate protected catastrophic collapse"),
        Director.EvaluateOfflineCatchupGovernor(
            Request,
            Result,
            Error));
    TestTrue(
        TEXT("New protected catastrophic final collapse is deferred"),
        Result.bDeferred);

    Request.CatchupWorldTick = 202;
    Request.RequestedNewIrreversibleLossBps = 3000;
    Request.bWouldCauseProtectedCatastrophicCollapse =
        true;
    Request.bCausallyLockedBeforeLogout =
        true;
    Request.DecisionStateJson =
        TEXT("{\"cause\":\"locked_before_logout\"}");

    TestTrue(
        TEXT("Evaluate consequence causally locked before logout"),
        Director.EvaluateOfflineCatchupGovernor(
            Request,
            Result,
            Error));
    TestTrue(
        TEXT("Causally locked consequence remains approved"),
        Result.bApproved);
    TestFalse(
        TEXT("Locked consequence is not retroactively deferred"),
        Result.bDeferred);
    TestEqual(
        TEXT("Locked consequence is not clipped by new-event ceiling"),
        Result.ApprovedIrreversibleLossBps,
        3000);

    TestFalse(
        TEXT("Active-session boundary cannot move canonical time backward"),
        Director.RecordActiveSessionBoundary(
            ScopeId,
            150,
            Error));

    Store.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);
    return true;
}

#endif
