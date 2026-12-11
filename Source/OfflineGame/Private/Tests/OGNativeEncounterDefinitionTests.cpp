#if WITH_DEV_AUTOMATION_TESTS
#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGRulerTurnCommand.h"
#include "Misc/AutomationTest.h"

namespace
{
UOGNativeEncounterDefinition* EncounterFixture(EOGCombatExecutionMode Mode)
{
    auto* D=NewObject<UOGNativeEncounterDefinition>(); D->DefinitionId=FOGContentId(TEXT("test:encounter.plan"));
    D->OriginalSourceReference=TEXT("isolated encounter fixture"); D->Mode=Mode;
    FOGEncounterRolePlan A,B; A.Role=TEXT("allies"); A.TeamIndex=2; B.Role=TEXT("opponents"); B.TeamIndex=7;
    D->Roles={A,B}; return D;
}
FOGResolvedEncounterParticipant EncounterUnit(FName Role,int32 Index)
{
    FOGResolvedEncounterParticipant P; P.Role=Role; P.FormationIndex=Index; P.Unit.UnitEntityId=FOGEntityId::NewId();
    P.Unit.IdentityId=FOGContentId(FString(TEXT("test:entity."))+FGuid::NewGuid().ToString(EGuidFormats::Digits));
    P.Unit.SkillSet.CurrentForm=FOGContentId(TEXT("test:encounter.version"));
    P.Unit.Stats.MaxHp=P.Unit.CurrentHp=FOGLargeNumber::FromInt64(100); P.Unit.DefaultActionDelay=100;
    return P;
}
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGReusableEncounterFormationTest,
    "OfflineGame.Combat.Encounters.ReusableSourceFormationWithoutCharacterDependencies",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGReusableEncounterFormationTest::RunTest(const FString&)
{
    auto* D=EncounterFixture(EOGCombatExecutionMode::Turn); TArray<FOGResolvedEncounterParticipant> Inputs;
    for (int32 I=0;I<18;++I) Inputs.Add(EncounterUnit(TEXT("allies"),I));
    Inputs.Add(EncounterUnit(TEXT("opponents"),0));
    Inputs[0].Unit.NextActionValue=999999; Inputs[0].OpeningActionValue=10;
    FOGTurnBattleState State; FString Error; const auto Id=FOGEntityId::NewId();
    if (!TestTrue(TEXT("Assemble actual supplied participants"),D->Assemble(Inputs,Id,State,Error))) return false;
    TestEqual(TEXT("Exact source plan is retained"),State.EncounterDefinitionId,D->DefinitionId);
    TestEqual(TEXT("A fresh encounter uses its authored opening timeline"),State.Units[0].NextActionValue,static_cast<int64>(10));
    TestEqual(TEXT("Six real succession lanes"),State.Teams[0].Lanes.Num(),6);
    TestEqual(TEXT("Third wave remains the actual supplied entity"),State.Teams[0].Lanes[0].OrderedUnitIds[2],Inputs[12].Unit.UnitEntityId);
    TestEqual(TEXT("Reserve is not a generated duplicate"),State.Units[6].Presence,EOGCombatPresence::Reserve);
    FOGTurnBattle Battle;
    TestTrue(TEXT("Shared turn executor admits the generic assembled formation"),Battle.Initialize(State,Error));
    Inputs.Last().Unit.UnitEntityId=Inputs[0].Unit.UnitEntityId;
    TestFalse(TEXT("The same physical unit cannot fill two encounter roles"),D->Assemble(Inputs,Id,State,Error));
    TestEqual(TEXT("Rejected assembly publishes no partial units"),State.Units.Num(),0);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGReusableWorldEncounterTest,
    "OfflineGame.Combat.Encounters.WorldPresencePreservesActualHealth",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGReusableWorldEncounterTest::RunTest(const FString&)
{
    auto* D=EncounterFixture(EOGCombatExecutionMode::World);
    auto A=EncounterUnit(TEXT("allies"),0),B=EncounterUnit(TEXT("opponents"),0),Reserve=EncounterUnit(TEXT("opponents"),0);
    A.Unit.CurrentHp=FOGLargeNumber::FromInt64(25); Reserve.bWorldActive=false;
    FOGTurnBattleState State; FString Error;
    if (!D->Assemble({A,B,Reserve},FOGEntityId::NewId(),State,Error)) return false;
    TestTrue(TEXT("Assembly never heals the actual supplied character"),State.Units[0].CurrentHp==A.Unit.CurrentHp);
    TestEqual(TEXT("World reserves remain off-field"),State.Units[2].Presence,EOGCombatPresence::Reserve);
    TestEqual(TEXT("World mode does not fabricate turn lanes"),State.Teams[0].Lanes.Num(),0);
    FOGTurnBattle Battle; return TestTrue(TEXT("Shared World executor admits the source plan"),Battle.Initialize(State,Error));
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGReusableWorldHybridFormationTest,
    "OfflineGame.Combat.Encounters.AuthoredWorldHybridRetainsTurnFormation",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGReusableWorldHybridFormationTest::RunTest(const FString&)
{
    auto* D=EncounterFixture(EOGCombatExecutionMode::World);
    auto A=EncounterUnit(TEXT("allies"),0),B=EncounterUnit(TEXT("opponents"),0),Reserve=EncounterUnit(TEXT("opponents"),6);
    B.bTeamLeader=true; Reserve.bWorldActive=false;
    FOGEncounterCombatPhaseEdge Edge;
    Edge.EdgeId=FOGContentId(TEXT("test:encounter.edge"));
    Edge.OriginalSourceReference=TEXT("isolated hybrid formation fixture");
    Edge.From=EOGCombatExecutionMode::World; Edge.To=EOGCombatExecutionMode::Turn;
    Edge.BossIdentityId=B.Unit.IdentityId; Edge.BossVersionId=B.Unit.SkillSet.CurrentForm;
    Edge.CompletedSkillId=FOGContentId(TEXT("test:encounter.phase_skill"));
    FOGDefinitionReference Command;
    Command.System=UOGRulerTurnCommand::SystemId();
    Command.Id=FOGContentId(TEXT("test:encounter.ruler_command"));
    Command.MinimumVersion=1;
    D->RulerCommands={Command};
    FOGTurnBattleState State; FString Error;
    TestFalse(TEXT("World-only plan cannot retain a Turn command"),D->ValidateDefinition(Error));
    auto WrongDirection=Edge; Swap(WrongDirection.From,WrongDirection.To);
    D->CombatPhaseEdges={WrongDirection};
    TestFalse(TEXT("An unreachable Turn-origin edge is not a Turn destination"),D->ValidateDefinition(Error));
    D->CombatPhaseEdges={Edge};
    if (!D->Assemble({A,B,Reserve},FOGEntityId::NewId(),State,Error) ||
        !TestEqual(TEXT("Turn phase retains its actual successor lane"),State.Teams[1].Lanes.Num(),1)) return false;
    if (!TestEqual(TEXT("Hybrid keeps the authored command slots"),State.RulerCommandSlots.Num(),UOGRulerTurnCommand::SlotCount)) return false;
    TestEqual(TEXT("Retains exact command definition"),State.RulerCommandSlots[0],Command.Id);
    TestEqual(TEXT("World opening cannot occupy a Turn slot"),State.Units[1].OccupiedLaneIndex,INDEX_NONE);
    TestEqual(TEXT("Turn Leader remains authored"),State.Teams[1].LeaderUnitId,B.Unit.UnitEntityId);
    TestEqual(TEXT("Named successor stays in the source formation"),State.Teams[1].Lanes[0].OrderedUnitIds.Last(),Reserve.Unit.UnitEntityId);
    FOGTurnBattle Battle;
    if (!Battle.Initialize(State,Error) ||
        !TestTrue(TEXT("Settled standalone fixture can enter its retained formation"),Battle.SetExecutionMode(EOGCombatExecutionMode::Turn,Error))) return false;
    TestEqual(TEXT("Authorized Turn phase sees its opening command loadout"),Battle.GetState().RulerCommandSlots[0],Command.Id);
    TestEqual(TEXT("Actual active unit occupies its authored lane"),Battle.GetState().Units[1].OccupiedLaneIndex,0);
    TestEqual(TEXT("World reserve does not become an active replacement"),Battle.GetState().Units[2].Presence,EOGCombatPresence::Reserve);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGEncounterRankSourceTest,
    "OfflineGame.Combat.Encounters.RankChannelsUseSourceOrderingAndIntervals",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGEncounterRankSourceTest::RunTest(const FString&)
{
    FOGEncounterRankRules R; R.OrderedRanks={FOGContentId(TEXT("test:z_lower")),FOGContentId(TEXT("test:a_higher"))};
    FOGEncounterRankBand B; B.Channel=OGRankSuppressionChannels::Damage(); B.MinimumRankGap=B.MaximumRankGap=1; B.MultiplierBps=5000;
    R.Bands={B}; FString Error; if (!R.Validate(Error)) return false;
    FOGRankSuppressionQuery Q; Q.SourceRankId=R.OrderedRanks[0]; Q.TargetRankId=R.OrderedRanks[1]; Q.ChannelId=B.Channel;
    int32 Multiplier=0;
    TestTrue(TEXT("Source order is used instead of lexical rank names"),R.Resolve(Q,Multiplier,Error));
    TestEqual(TEXT("Exact authored multiplier"),Multiplier,5000);
    Q.ChannelId=OGRankSuppressionChannels::Control();
    TestFalse(TEXT("An absent channel does not invent a multiplier"),R.Resolve(Q,Multiplier,Error));
    auto Conflict=B; Conflict.MultiplierBps=6000; R.Bands.Add(Conflict);
    TestFalse(TEXT("Contradictory original bands fail before publication"),R.Validate(Error));
    R.OrderedRanks.Add(FOGContentId(TEXT("test:highest")));
    B.SourceRankId=R.OrderedRanks[0];
    Conflict.SourceRankId=R.OrderedRanks[1];
    R.Bands={B,Conflict};
    TestTrue(TEXT("Distinct ordinal positions can author the same gap independently"),R.Validate(Error));
    Q.ChannelId=B.Channel;
    TestTrue(TEXT("Lower pair resolves"),R.Resolve(Q,Multiplier,Error));
    TestEqual(TEXT("Lower-pair coefficient"),Multiplier,5000);
    Q.SourceRankId=R.OrderedRanks[1]; Q.TargetRankId=R.OrderedRanks[2];
    TestTrue(TEXT("Upper pair resolves"),R.Resolve(Q,Multiplier,Error));
    TestEqual(TEXT("Upper-pair coefficient"),Multiplier,6000);
    auto CrossScope=B; CrossScope.SourceRankId={}; CrossScope.TargetRankId=R.OrderedRanks[2];
    R.Bands={B,CrossScope,Conflict};
    TestFalse(TEXT("Partially specified pair overlaps when the real gap permits"),R.Validate(Error));
    R.Bands={B,CrossScope}; CrossScope.TargetRankId=FOGContentId(TEXT("test:unknown"));
    R.Bands.Add(CrossScope);
    TestFalse(TEXT("Selectors must refer to the installed Rank ordering"),R.Validate(Error));
    return true;
}
#endif
