#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGTurnBattle.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGBattleOutcomeProjectionTest,
    "OfflineGame.Combat.Journal.WorldReserveCannotContradictCompletion",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGBattleOutcomeProjectionTest::RunTest(const FString&)
{
    auto Unit=[](const TCHAR* Identity,int32 Team,EOGCombatPresence Presence)
    {
        FOGCombatUnitState U;
        U.UnitEntityId=FOGEntityId::NewId(); U.IdentityId=FOGContentId(Identity);
        U.TeamIndex=Team; U.Presence=Presence; U.DefaultActionDelay=100;
        U.Stats.MaxHp=U.CurrentHp=FOGLargeNumber::FromInt64(100);
        return U;
    };
    const auto Player=Unit(TEXT("test:outcome.player"),0,EOGCombatPresence::Active);
    const auto Enemy=Unit(TEXT("test:outcome.enemy"),1,EOGCombatPresence::Active);
    const auto Reserve=Unit(TEXT("test:outcome.reserve"),1,EOGCombatPresence::Reserve);
    FOGTurnBattleState Initial; Initial.BattleId=FOGEntityId::NewId();
    Initial.ExecutionMode=EOGCombatExecutionMode::World; Initial.Units={Player,Enemy,Reserve};
    FOGTurnTeamState PlayerTeam,EnemyTeam; PlayerTeam.TeamIndex=0; EnemyTeam.TeamIndex=1;
    FOGTurnSuccessionLane PlayerLane,EnemyLane; PlayerLane.LaneIndex=EnemyLane.LaneIndex=0;
    PlayerLane.OrderedUnitIds={Player.UnitEntityId}; EnemyLane.OrderedUnitIds={Enemy.UnitEntityId,Reserve.UnitEntityId};
    PlayerTeam.Lanes={PlayerLane}; EnemyTeam.Lanes={EnemyLane}; Initial.Teams={PlayerTeam,EnemyTeam};

    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(Initial,Error)) return false;
    const auto Before=Battle.GetState();
    if (!Battle.ApplyDamage(Player.UnitEntityId,Enemy.UnitEntityId,FOGLargeNumber::FromInt64(100),
            FOGContentId(TEXT("test:outcome.strike")),Error) || !Battle.ResolvePendingReplacements(Error)) return false;
    const auto& After=Battle.GetState();
    TestTrue(TEXT("Real World battle completes while the opposing reserve survives"),
        After.Status==EOGTurnBattleStatus::Completed && After.Units[2].IsAlive());

    FOGWorldEvent Event;
    if (!FOGCombatActionJournal::BuildWorldRuntimeEvent(Before,After,{},Player.UnitEntityId,1,
            TEXT("combat.world_clock_advanced"),nullptr,INDEX_NONE,{},Event,Error)) return false;
    TSharedPtr<FJsonObject> Payload; const TArray<TSharedPtr<FJsonValue>>* Teams=nullptr;
    TestTrue(TEXT("Completed receipt only projects the still-contending World team"),
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) && Payload &&
        Payload->TryGetArrayField(TEXT("living_team_indices_after"),Teams) && Teams && Teams->Num()==1 &&
        (*Teams)[0]->AsNumber()==0);
    auto Turn=After; Turn.ExecutionMode=EOGCombatExecutionMode::Turn;
    TestTrue(TEXT("Living reserves retain their existing strategic Turn responsibility"),
        Turn.KeepsTeamInContention(Turn.Units[2]));
    return true;
}
#endif
