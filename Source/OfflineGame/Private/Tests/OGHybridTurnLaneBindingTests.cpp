#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Combat/OGTurnBattle.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGHybridTurnLaneBindingTest,
    "OfflineGame.Combat.Hybrid.WorldOriginBindsAuthoredTurnLanes",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGHybridTurnLaneBindingTest::RunTest(const FString&)
{
    auto Unit=[](const TCHAR* Identity,int32 Team,EOGCombatPresence Presence)
    {
        FOGCombatUnitState U;
        U.UnitEntityId=FOGEntityId::NewId(); U.IdentityId=FOGContentId(Identity);
        U.TeamIndex=Team; U.Presence=Presence; U.DefaultActionDelay=100;
        U.Stats.MaxHp=U.CurrentHp=FOGLargeNumber::FromInt64(100);
        return U;
    };
    const auto Player=Unit(TEXT("test:hybrid.player"),0,EOGCombatPresence::Active);
    const auto Enemy=Unit(TEXT("test:hybrid.enemy"),1,EOGCombatPresence::Active);
    const auto Reserve=Unit(TEXT("test:hybrid.reserve"),1,EOGCombatPresence::Reserve);
    FOGTurnBattleState Initial; Initial.BattleId=FOGEntityId::NewId();
    Initial.ExecutionMode=EOGCombatExecutionMode::World; Initial.Units={Player,Enemy,Reserve};
    FOGTurnTeamState PlayerTeam,EnemyTeam; PlayerTeam.TeamIndex=0; EnemyTeam.TeamIndex=1;
    FOGTurnSuccessionLane PlayerLane,EnemyLane; PlayerLane.LaneIndex=3; EnemyLane.LaneIndex=4;
    PlayerLane.OrderedUnitIds={Player.UnitEntityId}; EnemyLane.OrderedUnitIds={Enemy.UnitEntityId,Reserve.UnitEntityId};
    PlayerTeam.Lanes={PlayerLane}; EnemyTeam.Lanes={EnemyLane}; Initial.Teams={PlayerTeam,EnemyTeam};

    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(Initial,Error) || !Battle.SetExecutionMode(EOGCombatExecutionMode::Turn,Error)) return false;
    const auto& Turn=Battle.GetState();
    TestTrue(TEXT("World-origin actives occupy their authored Turn lanes without promoting reserves"),
        Turn.Units[0].OccupiedLaneIndex==3 && Turn.Units[1].OccupiedLaneIndex==4 &&
        Turn.Units[2].OccupiedLaneIndex==INDEX_NONE && Turn.Units[2].Presence==EOGCombatPresence::Reserve);
    TArray<uint8> Bytes;
    FOGTurnBattle Recovered;
    if (!TestTrue(TEXT("Switched World-origin formation is checkpointable"),
        Battle.ExportNativeCheckpoint(Bytes,Error) && Recovered.RestoreNativeCheckpoint(Bytes,{},Error)))
        return false;
    if (!Recovered.ApplyDamage(Player.UnitEntityId,Enemy.UnitEntityId,FOGLargeNumber::FromInt64(100),
            FOGContentId(TEXT("test:hybrid.strike")),Error) || !Recovered.ResolvePendingReplacements(Error)) return false;
    TestTrue(TEXT("Normal strategic succession uses the preserved authored lane"),
        Recovered.GetState().Units[2].Presence==EOGCombatPresence::Active &&
        Recovered.GetState().Units[2].OccupiedLaneIndex==4);
    return true;
}
#endif
