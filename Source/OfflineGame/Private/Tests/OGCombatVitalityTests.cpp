#if WITH_DEV_AUTOMATION_TESTS
#include "Combat/OGCombatVitalityService.h"
#include "Combat/OGCanonicalCombatOperations.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Combat/OGCombatActionJournal.h"
#include "Persistence/OGSQLiteWorldStore.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
namespace
{
struct FVitalityFixture
{
    FOGSQLiteWorldStore Store;
    FOGCombatVitalityService Service{Store};
    FOGTurnBattleState State;
    FOGEntityId Ruler=FOGEntityId::NewId(),Enemy=FOGEntityId::NewId();
    FString Path,Error;
    FString Original=TEXT("{\"approved_name\":\"Preserved fixture\",\"unrelated\":{\"value\":71}}");
    int64 Tick=1;
    ~FVitalityFixture() { Store.Close(); if (!Path.IsEmpty()) IFileManager::Get().Delete(*Path); }
    bool Open(FOGLargeNumber InitialHp=FOGLargeNumber::FromInt64(100))
    {
        const auto Directory=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("Automation"));
        IFileManager::Get().MakeDirectory(*Directory,true);
        Path=FPaths::Combine(Directory,FGuid::NewGuid().ToString(EGuidFormats::Digits)+TEXT(".vitality.db"));
        if (!Store.Open(Path,Error) || !Store.UpsertEntity(Ruler,TEXT("ruler"),0,TEXT("{}"),Error) ||
            !Store.UpsertEntity(Enemy,TEXT("test_npc"),0,Original,Error)) return false;
        State.BattleId=FOGEntityId::NewId(); State.Status=EOGTurnBattleStatus::Running;
        for (int32 I=0;I<2;++I)
        {
            FOGCombatUnitState U; U.UnitEntityId=I?Enemy:Ruler;
            U.IdentityId=FOGContentId(I?TEXT("test:vitality.enemy"):TEXT("test:vitality.ruler"));
            U.SkillSet.CurrentForm=FOGContentId(TEXT("test:vitality.version"));
            U.Stats.MaxHp=U.CurrentHp=InitialHp;
            U.Presence=EOGCombatPresence::Active; U.TeamIndex=I; State.Units.Add(U);
            FOGTurnTeamState Team; Team.TeamIndex=I;
            FOGTurnSuccessionLane Lane; Lane.LaneIndex=0; Lane.OrderedUnitIds.Add(U.UnitEntityId);
            Team.Lanes.Add(Lane); State.Teams.Add(Team);
        }
        return CommitOpening();
    }
    bool CommitOpening()
    {
        FOGWorldEvent Opening;
        if (!FOGCombatActionJournal::BuildEncounterStartedEvent(State,State,{},Ruler,Tick++,Opening,Error) ||
            !Store.BeginTransaction(Error)) return false;
        if (!Store.AppendWorldEvent(Opening,Error) || !Service.Commit(State,State,Ruler,Opening,Error))
        { FString Ignored; Store.RollbackTransaction(Ignored); return false; }
        return Store.CommitTransaction(Error);
    }
    bool ApplyHp(int64 Hp,bool Rollback=false,bool Stale=false)
    { return ApplyExactHp(FOGLargeNumber::FromInt64(Hp),Rollback,Stale); }
    bool ApplyExactHp(const FOGLargeNumber& Hp,bool Rollback=false,bool Stale=false)
    {
        auto Before=State;
        if (Stale) Before.Units[1].CurrentHp=FOGLargeNumber::FromInt64(100);
        auto After=Before; After.Units[1].CurrentHp=Hp;
        After.Units[1].Presence=Hp.GetSign()>0?EOGCombatPresence::Active:EOGCombatPresence::Defeated;
        FOGResolvedCombatAction Action; Action.ActionId=FOGEntityId::NewId(); Action.SourceUnitId=Ruler;
        Action.SkillId=FOGContentId(TEXT("test:vitality.damage")); Action.TargetUnitIds={Enemy}; Action.ActionDelay=100;
        FOGWorldEvent Receipt;
        if (!FOGCombatActionJournal::BuildResolvedActionEvent(Before,After,Action,Ruler,Tick++,Receipt,Error) ||
            !Store.BeginTransaction(Error)) return false;
        if (!Store.AppendWorldEvent(Receipt,Error) || !Service.Commit(Before,After,Ruler,Receipt,Error))
        { FString Ignored; Store.RollbackTransaction(Ignored); return false; }
        if (Rollback) return Store.RollbackTransaction(Error);
        if (!Store.CommitTransaction(Error)) return false;
        State=After; return true;
    }
};
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCombatVitalityRestartTest,
    "OfflineGame.Combat.Persistence.ActualHealthSurvivesRestartAndVersionProjection",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCombatVitalityRestartTest::RunTest(const FString&)
{
    FVitalityFixture F; if (!TestTrue(TEXT("Seed real isolated canonical entities and opening"),F.Open()) ||
        !TestTrue(TEXT("Commit actual HP with the same receipt transaction"),F.ApplyHp(25))) return false;
    F.Store.Close(); if (!TestTrue(TEXT("Reopen the actual SQLite save"),F.Store.Open(F.Path,F.Error))) return false;
    auto Unit=F.State.Units[1]; Unit.CurrentHp=FOGLargeNumber::FromInt64(100);
    Unit.SkillSet.CurrentForm=FOGContentId(TEXT("test:vitality.other_version"));
    if (!TestTrue(TEXT("Project the same actual entity through another Version"),F.Service.Project(Unit,F.Error))) return false;
    TestTrue(TEXT("A Version switch does not create a fresh HP pool"),Unit.CurrentHp==FOGLargeNumber::FromInt64(25));
    bool Found=false; FName Kind; FString Metadata; int64 Revision=0;
    if (!F.Store.TryReadEntity(F.Enemy,Found,Kind,Metadata,Revision,F.Error)) return false;
    TestTrue(TEXT("Approved entity metadata remains byte-for-byte unchanged"),Found && Metadata==F.Original && Revision==0);
    FOGStoredCombatVitality Saved;
    if (!F.Service.Read(F.Enemy,Found,Saved,F.Error)) return false;
    TestTrue(TEXT("Health retains actual entity, encounter and receipt provenance"),
        Found && Saved.EntityId==F.Enemy && Saved.BattleId==F.State.BattleId && Saved.ReceiptId.IsValid());
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCombatVitalityAtomicTest,
    "OfflineGame.Combat.Persistence.HealthRollbackStaleWritesAndPersistentDefeat",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCombatVitalityAtomicTest::RunTest(const FString&)
{
    FVitalityFixture F; if (!F.Open() || !F.ApplyHp(25) || !F.ApplyHp(0,true)) return false;
    bool Found=false; FOGStoredCombatVitality Saved;
    if (!F.Service.Read(F.Enemy,Found,Saved,F.Error)) return false;
    TestTrue(TEXT("Action rollback rolls health back with its receipt"),Found && Saved.CurrentHp==FOGLargeNumber::FromInt64(25));
    TestFalse(TEXT("A stale encounter cannot overwrite newer canonical health"),F.ApplyHp(0,false,true));
    if (!F.ApplyHp(0)) return false;
    auto Restored=F.State.Units[1]; Restored.CurrentHp=Restored.Stats.MaxHp; Restored.Presence=EOGCombatPresence::Active;
    if (!F.Service.Project(Restored,F.Error)) return false;
    TestTrue(TEXT("Re-entry does not silently revive a defeated entity"),
        !Restored.IsAlive() && Restored.Presence==EOGCombatPresence::Defeated);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCombatVitalityRespawnTest,
    "OfflineGame.Combat.Persistence.OnlyCanonicalLifeEpochAuthorizesRespawn",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCombatVitalityRespawnTest::RunTest(const FString&)
{
    FVitalityFixture F; if (!F.Open() || !F.ApplyHp(0)) return false;
    const auto Life=FOGEntityId::NewId();
    const FString NewState=FString::Printf(TEXT("{\"combat_reward_life_id\":\"%s\",\"approved_name\":\"Preserved fixture\"}"),*Life.ToString());
    if (!F.Store.UpsertEntity(F.Enemy,TEXT("test_npc"),10,NewState,F.Error)) return false;
    auto Unit=F.State.Units[1]; Unit.CurrentHp=Unit.Stats.MaxHp; Unit.Presence=EOGCombatPresence::Active;
    if (!F.Service.Project(Unit,F.Error)) return false;
    TestTrue(TEXT("An actual new canonical life can use its authored opening health"),Unit.IsAlive());
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCombatVitalityEncounterAuthorityTest,
    "OfflineGame.Combat.Persistence.EqualHpDoesNotAuthorizeStaleEncounter",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCombatVitalityEncounterAuthorityTest::RunTest(const FString&)
{
    FVitalityFixture F; if (!F.Open()) return false;
    const auto Old=F.State;
    {
        FVitalityFixture Locked; if (!Locked.Open()) return false;
        const auto ReservedBattle=Locked.State.BattleId;
        auto RecoveryBattle=ReservedBattle;
        auto CurrentReceipt=FOGCombatActionJournal::EncounterOpeningReceiptId(ReservedBattle);
        int64 ReceiptTick=1;
        const auto RecoveryId=FOGCombatActionJournal::EncounterRecoveryRecordId(Locked.Ruler);
        auto Recovery=[&](const TCHAR* Status)
        {
            auto O=MakeShared<FJsonObject>();
            O->SetStringField(TEXT("schema"),TEXT("noworld.native_encounter_recovery.v1"));
            O->SetStringField(TEXT("ruler_id"),Locked.Ruler.ToString());
            O->SetStringField(TEXT("battle_id"),RecoveryBattle.ToString());
            O->SetStringField(TEXT("receipt_id"),CurrentReceipt.ToString());
            O->SetStringField(TEXT("world_tick_exact"),LexToString(ReceiptTick));
            O->SetStringField(TEXT("state"),Status);
            FString Json;
            return FJsonSerializer::Serialize(O,TJsonWriterFactory<>::Create(&Json)) &&
                Locked.Store.UpsertEntity(RecoveryId,TEXT("native_encounter_recovery"),ReceiptTick,Json,Locked.Error);
        };
        if (!Recovery(TEXT("available"))) return false;
        TestFalse(TEXT("Permanent out-of-encounter mutation cannot invalidate a recoverable participant"),
            Locked.Service.RequireOutsideCommittedEncounter(Locked.Enemy,Locked.Error));
        RecoveryBattle=FOGEntityId::NewId();
        if (!Recovery(TEXT("available"))) return false;
        TestFalse(TEXT("A different recovery battle without its own receipt cannot release a reserved participant"),
            Locked.Service.RequireOutsideCommittedEncounter(Locked.Enemy,Locked.Error));
        RecoveryBattle=ReservedBattle;
        if (!Recovery(TEXT("available"))) return false;
        const auto Original=Locked.State;
        Locked.State.BattleId=FOGEntityId::NewId();
        TestFalse(TEXT("A new opening cannot replace a recoverable encounter even at equal HP"),Locked.CommitOpening());
        FOGStoredCombatVitality Reserved; bool ReservedFound=false;
        if (!Locked.Service.Read(Locked.Enemy,ReservedFound,Reserved,Locked.Error)) return false;
        TestTrue(TEXT("Failed competing admission preserves original battle binding"),
            ReservedFound && Reserved.BattleId==ReservedBattle);
        if (!Recovery(TEXT("completed"))) return false;
        TestFalse(TEXT("A bare completed marker cannot contradict the actual running receipt"),
            Locked.Service.RequireOutsideCommittedEncounter(Locked.Enemy,Locked.Error));
        // Release only after the actual committed terminal action.
        auto End=Original; End.Units[1].CurrentHp=FOGLargeNumber();
        End.Units[1].Presence=EOGCombatPresence::Defeated;
        End.Status=EOGTurnBattleStatus::Completed;
        FOGResolvedCombatAction Action; Action.ActionId=FOGEntityId::NewId(); Action.SourceUnitId=Locked.Ruler;
        Action.SkillId=FOGContentId(TEXT("test:vitality.damage")); Action.TargetUnitIds={Locked.Enemy}; Action.ActionDelay=100;
        FOGWorldEvent Terminal;
        if (!FOGCombatActionJournal::BuildResolvedActionEvent(Original,End,Action,Locked.Ruler,Locked.Tick++,Terminal,Locked.Error) ||
            !Locked.Store.BeginTransaction(Locked.Error)) return false;
        CurrentReceipt=Terminal.EventId; ReceiptTick=Terminal.WorldTick;
        if (!Locked.Store.AppendWorldEvent(Terminal,Locked.Error) ||
            !Locked.Service.Commit(Original,End,Locked.Ruler,Terminal,Locked.Error) ||
            !Recovery(TEXT("completed")) || !Locked.Store.CommitTransaction(Locked.Error))
        { FString Ignored; Locked.Store.RollbackTransaction(Ignored); return false; }
        TestTrue(TEXT("An actual settled encounter releases its participant for permanent mutations"),
            Locked.Service.RequireOutsideCommittedEncounter(Locked.Enemy,Locked.Error));
    }
    FOGTurnBattle Stale;
    if (!TestTrue(TEXT("Initialize the old encounter"),Stale.Initialize(Old,F.Error))) return false;
    F.State.BattleId=FOGEntityId::NewId();
    if (!TestTrue(TEXT("A real new opening can retain the same living HP"),F.CommitOpening())) return false;
    const auto Current=F.State;
    FOGTurnBattle Active;
    if (!TestTrue(TEXT("Initialize the currently admitted encounter"),Active.Initialize(Current,F.Error))) return false;
    bool Changed=true;
    TestTrue(TEXT("The current encounter can reconcile unchanged committed HP"),
        Active.ReconcileCommittedHealth(F.Store,F.Ruler,0,F.Tick,Changed,F.Error));
    TestFalse(TEXT("Equal HP requires no projection change"),Changed);
    TestFalse(TEXT("Equal HP cannot reconcile an encounter superseded by a real new opening"),
        Stale.ReconcileCommittedHealth(F.Store,F.Ruler,0,F.Tick,Changed,F.Error));
    TestFalse(TEXT("Rejected reconciliation changes no HP"),Changed);
    F.State=Old;
    TestFalse(TEXT("A superseded encounter cannot commit even an unchanged HP action"),F.ApplyHp(100));
    TestFalse(TEXT("A superseded encounter cannot commit damage from coincidentally equal starting HP"),F.ApplyHp(25));
    bool Found=false; FOGStoredCombatVitality Saved;
    if (!TestTrue(TEXT("Read canonical vitality after rejected transactions"),F.Service.Read(F.Enemy,Found,Saved,F.Error))) return false;
    TestTrue(TEXT("Rejected stale mutations preserve the new encounter binding and HP"),
        Found && Saved.BattleId==Current.BattleId && Saved.CurrentHp==FOGLargeNumber::FromInt64(100));
    F.State=Current;
    const auto Correct=F.State;
    auto WrongVersion=Correct;
    WrongVersion.Units[1].SkillSet.CurrentForm=FOGContentId(TEXT("test:vitality.stale_version"));
    FOGTurnBattle StaleVersion;
    if (!StaleVersion.Initialize(WrongVersion,F.Error)) return false;
    TestFalse(TEXT("Equal HP cannot conceal a stale Version"),
        StaleVersion.ReconcileCommittedHealth(F.Store,F.Ruler,0,F.Tick,Changed,F.Error));
    F.State=WrongVersion;
    TestFalse(TEXT("A stale Version cannot write damage or unchanged HP"),F.ApplyHp(100));
    auto WrongMaximum=Correct;
    WrongMaximum.Units[1].Stats.MaxHp=FOGLargeNumber::FromInt64(101);
    FOGTurnBattle StaleMaximum;
    if (!StaleMaximum.Initialize(WrongMaximum,F.Error)) return false;
    TestFalse(TEXT("Equal HP cannot conceal a stale maximum"),
        StaleMaximum.ReconcileCommittedHealth(F.Store,F.Ruler,0,F.Tick,Changed,F.Error));
    F.State=WrongMaximum;
    TestFalse(TEXT("A stale maximum cannot write damage or unchanged HP"),F.ApplyHp(99));
    F.State=Correct;
    TestTrue(TEXT("Current encounter can still commit actual damage"),F.ApplyHp(25));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCombatVitalityExactRestartTest,
    "OfflineGame.Combat.Persistence.ExactSubProjectionHpSurvivesRestart",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCombatVitalityExactRestartTest::RunTest(const FString&)
{
    FVitalityFixture F; const FOGLargeNumber Maximum(1,40);
    if (!F.Open(Maximum)) { AddError(F.Error); return false; }
    FOGLargeNumber Damaged,Lost;
    if (!FOGLargeNumber::TrySubtract(Maximum,FOGLargeNumber::FromInt64(3),Damaged)) return false;
    TestTrue(TEXT("Below display resolution remains a distinct authoritative HP"),Damaged!=Maximum &&
        Damaged.ToDebugString()==Maximum.ToDebugString());
    if (!F.ApplyExactHp(Damaged)) { AddError(F.Error); return false; }
    F.Store.Close();
    if (!F.Store.Open(F.Path,F.Error)) { AddError(F.Error); return false; }
    FOGStoredCombatVitality Saved; bool Found=false;
    if (!F.Service.Read(F.Enemy,Found,Saved,F.Error)) { AddError(F.Error); return false; }
    TestTrue(TEXT("Canonical persisted receipt retains exact HP"),Found && Saved.ReceiptSchema==2 && Saved.CurrentHp==Damaged);
    TestTrue(TEXT("Recovery preserves the accumulated three-point loss"),
        FOGLargeNumber::TrySubtract(Maximum,Saved.CurrentHp,Lost) && Lost==FOGLargeNumber::FromInt64(3));
    FOGLargeNumber Restored;
    TestTrue(TEXT("Consumable preview restores actual remaining HP, not the rounded proxy"),
        FOGCombatVitalityService::TryResolveRestoredHealth(Saved,1,Restored,F.Error) && Restored==Maximum);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCanonicalOperationTransactionTest,
    "OfflineGame.Combat.Persistence.CanonicalInjuryReceiptAndRollback",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCanonicalOperationTransactionTest::RunTest(const FString&)
{
    FVitalityFixture F;
    if (!F.Open()) { AddError(F.Error); return false; }
    FOGResolvedCombatAction Action;
    Action.ActionId=FOGEntityId::NewId(); Action.SourceUnitId=F.Ruler;
    Action.SkillId=FOGContentId(TEXT("test:injury.action")); Action.TargetUnitIds={F.Enemy};
    FOGNativeAbilityEffectOperation Op;
    Op.Id=FOGContentId(TEXT("core:operation.character_injury"));
    Op.Operation=EOGNativeEffectOperation::CanonicalOperation;
    Op.CanonicalOperationVersion=1; Op.CanonicalState=TEXT("injured");
    Op.CanonicalMagnitudeBps=1250;
    FOGEntityId Receipt;
    auto Execute=[&]()
    {
        return FOGCanonicalCombatOperations::Execute(F.Store,F.State.BattleId,Action,
            F.State.Units[0],F.State.Units[1],Op,0,F.Tick,Receipt,F.Error);
    };
    auto ReadTarget=[&](FString& Json)
    {
        bool Found=false; FName Kind; int64 Revision=0;
        return F.Store.TryReadEntity(F.Enemy,Found,Kind,Json,Revision,F.Error) && Found;
    };
    FString Before,During,After;
    if (!ReadTarget(Before)) return false;
    TestFalse(TEXT("Physical mutation without owned transaction is rejected"),Execute());
    // A prepared combat unit cannot provide an owned copy's physical
    // authority if the corresponding specialized body record is missing.
    if (!F.Store.BeginTransaction(F.Error)) return false;
    auto OrphanSource=F.State.Units[0];
    OrphanSource.UnitEntityId=FOGEntityId::NewId();
    auto OrphanAction=Action; OrphanAction.SourceUnitId=OrphanSource.UnitEntityId;
    if (!F.Store.UpsertEntity(OrphanSource.UnitEntityId,TEXT("character_manifestation"),F.Tick,TEXT("{}"),F.Error))
    { FString Ignored; F.Store.RollbackTransaction(Ignored); return false; }
    TestFalse(TEXT("Unproven Manifestation source cannot injure a valid opponent"),
        FOGCanonicalCombatOperations::Execute(F.Store,F.State.BattleId,OrphanAction,
            OrphanSource,F.State.Units[1],Op,0,F.Tick,Receipt,F.Error));
    TestFalse(TEXT("Unproven source yields no receipt"),Receipt.IsValid());
    if (!F.Store.RollbackTransaction(F.Error)) return false;
    if (!F.Store.BeginTransaction(F.Error)) return false;
    if (!Execute() || !Receipt.IsValid() || !ReadTarget(During))
    { AddError(F.Error); FString Ignored; F.Store.RollbackTransaction(Ignored); return false; }
    const auto RolledBackReceipt=Receipt;
    TSharedPtr<FJsonObject> State; double Severity=0;
    TestTrue(TEXT("Transaction-local character projection contains authored injury"),
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(During),State) && State.IsValid() &&
        State->TryGetNumberField(TEXT("injury_severity_bps"),Severity) && Severity==1250);
    FOGWorldEvent Event; bool Found=false;
    TestTrue(TEXT("Child receipt is written in the same transaction"),
        F.Store.TryReadWorldEvent(Receipt,Found,Event,F.Error) && Found &&
        Event.EventType==TEXT("combat.canonical_operation") && Event.PrimaryEntity==F.Enemy);
    if (!F.Store.RollbackTransaction(F.Error) || !ReadTarget(After)) return false;
    TestEqual(TEXT("Rollback preserves the complete original record"),After,Before);
    TestTrue(TEXT("Rollback removes the child receipt"),
        F.Store.TryReadWorldEvent(RolledBackReceipt,Found,Event,F.Error) && !Found);
    if (!F.Store.BeginTransaction(F.Error)) return false;
    if (!Execute() || !F.Store.CommitTransaction(F.Error))
    { AddError(F.Error); FString Ignored; F.Store.RollbackTransaction(Ignored); return false; }
    const auto CommittedReceipt=Receipt;
    TestTrue(TEXT("Retry after rollback retains deterministic receipt identity"),CommittedReceipt==RolledBackReceipt);
    F.Store.Close();
    if (!F.Store.Open(F.Path,F.Error) || !ReadTarget(After)) return false;
    TestEqual(TEXT("Committed physical state survives restart"),After,During);
    TestTrue(TEXT("Committed operation receipt survives restart"),
        F.Store.TryReadWorldEvent(CommittedReceipt,Found,Event,F.Error) && Found);
    if (!F.Store.BeginTransaction(F.Error)) return false;
    TestFalse(TEXT("Repeated committed operation cannot be applied twice"),Execute());
    if (!F.Store.RollbackTransaction(F.Error)) return false;
    FString Replayed;
    TestTrue(TEXT("Rejected replay retains prior canonical state"),ReadTarget(Replayed) && Replayed==After);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGTransactionFrameIdentityTest,
    "OfflineGame.Persistence.TransactionFrameSurvivesChildSavepoints",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGTransactionFrameIdentityTest::RunTest(const FString&)
{
    FVitalityFixture F;
    if (!F.Open()) { AddError(F.Error); return false; }
    FOGCanonicalTransactionFrame Root,Child,Sibling,After;
    FOGCanonicalReadStamp BeforeReads,AfterReads;
    TestFalse(TEXT("No frame outside transaction"),F.Store.TryGetActiveTransactionFrame(After));
    if (!F.Store.BeginTransaction(F.Error) || !F.Store.TryGetActiveTransactionFrame(Root) ||
        !F.Store.TryGetActiveTransactionReadStamp(BeforeReads)) return false;
    if (!F.Store.BeginTransaction(F.Error) || !F.Store.TryGetActiveTransactionFrame(Child)) return false;
    TestTrue(TEXT("Child differs from its parent"),Child!=Root && Child.Depth==2);
    if (!F.Store.CommitTransaction(F.Error) || !F.Store.TryGetActiveTransactionFrame(After) ||
        !F.Store.TryGetActiveTransactionReadStamp(AfterReads)) return false;
    TestTrue(TEXT("Closing child preserves parent identity"),After==Root);
    TestTrue(TEXT("Closing child invalidates read stamp"),BeforeReads!=AfterReads);
    if (!F.Store.BeginTransaction(F.Error) || !F.Store.TryGetActiveTransactionFrame(Sibling)) return false;
    TestTrue(TEXT("Sibling is a distinct frame"),Sibling!=Child && Sibling.Depth==Child.Depth);
    if (!F.Store.RollbackTransaction(F.Error) || !F.Store.TryGetActiveTransactionFrame(After)) return false;
    TestTrue(TEXT("Child rollback restores parent identity"),After==Root);
    if (!F.Store.RollbackTransaction(F.Error)) return false;
    TestFalse(TEXT("Rollback removes root frame"),F.Store.TryGetActiveTransactionFrame(After));
    if (!F.Store.BeginTransaction(F.Error) || !F.Store.TryGetActiveTransactionFrame(After)) return false;
    TestTrue(TEXT("New transaction cannot reuse root identity"),After!=Root);
    if (!F.Store.CommitTransaction(F.Error)) return false;
    TestFalse(TEXT("Commit removes root frame"),F.Store.TryGetActiveTransactionFrame(After));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCombatVitalityFullRestoreExactMaximumTest,
    "OfflineGame.Combat.Persistence.FullRestoreRetainsExactSparseMaximum",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCombatVitalityFullRestoreExactMaximumTest::RunTest(const FString&)
{
    FOGStoredCombatVitality Saved;
    if (!FOGLargeNumber::TryParseExactString(TEXT("bd1;9223372036854775807:400000000"),Saved.MaximumHpAtCommit)) return false;
    Saved.CurrentHp=FOGLargeNumber::FromInt64(1);
    TestTrue(TEXT("The numerical formula projection differs from admitted durable MaxHP"),
        FOGLargeNumber::ScaleByBasisPoints(Saved.MaximumHpAtCommit,10000)!=Saved.MaximumHpAtCommit);
    FString Error; FOGLargeNumber Restored;
    return TestTrue(TEXT("Full restoration quotes canonical MaxHP"),
        FOGCombatVitalityService::TryResolveRestoredHealth(Saved,10000,Restored,Error) && Restored==Saved.MaximumHpAtCommit);
}

#endif
