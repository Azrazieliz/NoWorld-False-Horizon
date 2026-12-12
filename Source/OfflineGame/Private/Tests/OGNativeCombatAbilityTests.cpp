#if WITH_DEV_AUTOMATION_TESTS
#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGNativeTurnAgentComponent.h"
#include "Combat/OGTurnBattle.h"
#include "Math/OGCheckedCombatClock.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Serialization/Archive.h"

namespace
{
FOGCombatUnitState NativeTestUnit(int32 Team,const TCHAR* Identity,int64 Hp=1000)
{
    FOGCombatUnitState U; U.UnitEntityId=FOGEntityId::NewId(); U.IdentityId=FOGContentId(Identity);
    U.SkillSet.CurrentForm=FOGContentId(TEXT("test:native.version")); U.TeamIndex=Team;
    U.Presence=EOGCombatPresence::Active; U.CurrentHp=FOGLargeNumber::FromInt64(Hp);
    U.Stats.MaxHp=FOGLargeNumber::FromInt64(1000); U.Stats.Attack=FOGLargeNumber::FromInt64(100);
    U.Stats.HitBps=10000; U.Stats.CritRateBps=0; U.Stats.Defense=FOGLargeNumber();
    U.NextActionValue=Team?10000:0; U.DefaultActionDelay=100;
    return U;
}
FOGTurnTeamState NativeTestTeam(int32 Index,const TArray<FOGEntityId>& Ids)
{
    FOGTurnTeamState T; T.TeamIndex=Index;
    for (int32 I=0;I<Ids.Num();++I) { FOGTurnSuccessionLane L; L.LaneIndex=I; L.OrderedUnitIds.Add(Ids[I]); T.Lanes.Add(L); }
    return T;
}
FOGNativeAbilityDefinition NativeStrike(const FOGCombatUnitState& Source,EOGNativeAbilityTargets Targets=EOGNativeAbilityTargets::SingleEnemy)
{
    FOGNativeAbilityDefinition D; D.IdentityId=Source.IdentityId; D.VersionId=Source.SkillSet.CurrentForm;
    D.bNoResourceCost=true;
    D.SkillId=Source.SkillSet.ActiveSkills[0]; D.OriginalSourceReference=TEXT("test-only exact authored fixture"); D.Targets=Targets;
    FOGNativeAbilityPacket P; P.DefenseReference=EOGNativeDefenseReference::Attack; P.Repeats=2;
    FOGNativeAbilityScale S; S.Stat=EOGNativeScaleStat::Attack; S.MultiplierBps=10000; P.Scaling.Add(S); D.Packets.Add(P);
    return D;
}
FOGTurnBattleState NativeInitial(const FOGCombatUnitState& Source,const TArray<FOGCombatUnitState>& Enemies)
{
    FOGTurnBattleState S; S.BattleId=FOGEntityId::NewId(); S.Units.Add(Source); S.Units.Append(Enemies);
    TArray<FOGEntityId> Ids; for (const auto& U:Enemies) Ids.Add(U.UnitEntityId);
    S.Teams={NativeTestTeam(0,{Source.UnitEntityId}),NativeTestTeam(1,Ids)}; return S;
}
FOGResolvedCombatAction NativeAction(const FOGCombatUnitState& Source,const FOGEntityId& Target)
{
    FOGResolvedCombatAction A; A.ActionId=FOGEntityId::NewId(); A.SourceUnitId=Source.UnitEntityId;
    A.SkillId=Source.SkillSet.ActiveSkills[0]; A.TargetUnitIds={Target}; A.ActionDelay=Source.DefaultActionDelay; return A;
}
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeAbilityExecutionTest,
    "OfflineGame.Combat.NativeAbility.RealDamageAndMissingExecutor",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativeAbilityExecutionTest::RunTest(const FString& Parameters)
{
    auto Source=NativeTestUnit(0,TEXT("test:native.actor"));
    Source.SkillSet.ActiveSkills.Add(FOGContentId(TEXT("test:native.strike")));
    const auto Enemy=NativeTestUnit(1,TEXT("test:native.enemy"));
    FOGTurnBattle Battle; FString Error;
    if (!TestTrue(TEXT("Initializes actual combat state"),Battle.Initialize(NativeInitial(Source,{Enemy}),Error))) return false;
    Battle.RequireNativeActionExecutors(true);
    const auto Sequence=Battle.GetLog().GetNextSequence();
    const auto Action=NativeAction(Source,Enemy.UnitEntityId);
    TestFalse(TEXT("Unimplemented ability is never accepted as an empty action"),Battle.ApplyResolvedAction(Action,Error));
    TestEqual(TEXT("Missing executor consumes no log or turn"),Battle.GetLog().GetNextSequence(),Sequence);
    TestEqual(TEXT("Missing executor preserves timeline"),Battle.GetState().CurrentActionValue,int64(0));
    auto Definition=NativeStrike(Source);
    if (!TestTrue(TEXT("Registers exact complete typed ability"),Battle.RegisterNativeAbility(Definition,Error))) return false;
    const auto Revision=Battle.GetNativeAbilityRevision();
    TestTrue(TEXT("Identical admission is idempotent"),Battle.RegisterNativeAbility(Definition,Error));
    TestEqual(TEXT("Idempotent admission preserves revision"),Battle.GetNativeAbilityRevision(),Revision);
    auto Conflict=Definition; Conflict.Packets[0].Scaling[0].MultiplierBps=20000;
    TestFalse(TEXT("Mid-encounter content cannot overwrite an admitted ability"),Battle.RegisterNativeAbility(Conflict,Error));
    if (!TestTrue(TEXT("Accepted attack resolves actual HP"),Battle.ApplyResolvedAction(Action,Error))) return false;
    TestTrue(TEXT("Two independently resolved 100-ATK hits remove 200 HP"),
        FOGLargeNumber::Compare(Battle.GetState().Units[1].CurrentHp,FOGLargeNumber::FromInt64(800))==0);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeAuthoredNegativeDefenseTest,
    "OfflineGame.Combat.NativeAbility.AuthoredNegativeDefenseAndRecovery",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativeAuthoredNegativeDefenseTest::RunTest(const FString&)
{
    auto Source=NativeTestUnit(0,TEXT("test:defense.attacker"));
    Source.SkillSet.ActiveSkills.Add(FOGContentId(TEXT("test:defense.strike")));
    auto Enemy=NativeTestUnit(1,TEXT("test:defense.defender"));
    Enemy.Stats.Defense=FOGLargeNumber::FromInt64(-100);
    FOGTurnBattle Battle;
    FString Error;
    if (!Battle.Initialize(NativeInitial(Source,{Enemy}),Error)) { AddError(Error); return false; }
    Battle.RequireNativeActionExecutors(true);
    auto Definition=NativeStrike(Source);
    auto& Packet=Definition.Packets[0];
    Packet.DefenseReference=EOGNativeDefenseReference::Fixed;
    Packet.FixedDefenseReference=FOGLargeNumber::FromInt64(50);
    Packet.NegativeDefenseBase=FOGLargeNumber(15,-1);
    auto Invalid=Definition;
    Invalid.Packets[0].NegativeDefenseBase={};
    TestFalse(TEXT("Reject a nonpositive authored base"),Battle.RegisterNativeAbility(Invalid,Error));
    Invalid=Definition;
    Invalid.Packets[0].FixedDefenseReference={};
    TestFalse(TEXT("Reject a missing fixed reference"),Battle.RegisterNativeAbility(Invalid,Error));
    if (!TestTrue(TEXT("Register the authored physical packet"),Battle.RegisterNativeAbility(Definition,Error))) return false;
    auto Changed=Definition;
    Changed.Packets[0].NegativeDefenseBase=FOGLargeNumber::FromInt64(3);
    TestFalse(TEXT("The base belongs to immutable admitted definition identity"),Battle.RegisterNativeAbility(Changed,Error));
    TArray<uint8> Bytes;
    FOGTurnBattle Restored;
    if (!Battle.ExportNativeCheckpoint(Bytes,Error) || !Restored.RestoreNativeCheckpoint(Bytes,{},Error))
    { AddError(Error); return false; }
    const auto* Readback=Restored.ReadNativeAbilityDefinition(Source,Definition.SkillId);
    if (!TestTrue(TEXT("Recovery preserves the authored base and reference"),Readback && *Readback==Definition)) return false;
    if (!Restored.ApplyResolvedAction(NativeAction(Source,Enemy.UnitEntityId),Error))
    { AddError(Error); return false; }
    TestTrue(TEXT("Each native hit multiplies 100 by 1.5^(100/50)"),
        Restored.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(550));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeAbilityAreaRollbackTest,
    "OfflineGame.Combat.NativeAbility.AllTargetsAndAtomicRollback",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativeAbilityAreaRollbackTest::RunTest(const FString& Parameters)
{
    auto Source=NativeTestUnit(0,TEXT("test:native.actor")); Source.SkillSet.ActiveSkills.Add(FOGContentId(TEXT("test:native.area")));
    const auto First=NativeTestUnit(1,TEXT("test:native.enemy_a")),Second=NativeTestUnit(1,TEXT("test:native.enemy_b"));
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(NativeInitial(Source,{First,Second}),Error)) { AddError(Error); return false; }
    Battle.RequireNativeActionExecutors(true);
    if (!Battle.RegisterNativeAbility(NativeStrike(Source,EOGNativeAbilityTargets::AllEnemies),Error)) return false;
    auto Action=NativeAction(Source,First.UnitEntityId); FOGResolvedCombatAction Expanded; bool Area=false;
    if (!TestTrue(TEXT("Field expands"),Battle.ExpandApprovedFieldTargets(Action,Expanded,Area,Error))) return false;
    TestTrue(TEXT("Manual subset cannot omit the second enemy"),Area && Expanded.TargetUnitIds.Num()==2 && Expanded.TargetUnitIds.Contains(Second.UnitEntityId));
    if (!TestTrue(TEXT("Field damages the full roster"),Battle.ApplyResolvedAction(Action,Error))) return false;
    for (int32 I=1;I<3;++I) TestTrue(TEXT("Every eligible enemy loses genuine HP"),
        FOGLargeNumber::Compare(Battle.GetState().Units[I].CurrentHp,FOGLargeNumber::FromInt64(800))==0);

    Source.RankProjection.RankId=FOGContentId(TEXT("test:rank.source"));
    auto Ranked=Second; Ranked.RankProjection.RankId=FOGContentId(TEXT("test:rank.target"));
    FOGTurnBattle Rollback; if (!Rollback.Initialize(NativeInitial(Source,{First,Ranked}),Error)) return false;
    Rollback.RequireNativeActionExecutors(true);
    if (!Rollback.RegisterNativeAbility(NativeStrike(Source,EOGNativeAbilityTargets::AllEnemies),Error)) return false;
    const auto BeforeSequence=Rollback.GetLog().GetNextSequence();
    TestFalse(TEXT("Missing real Rank resolver rejects the later packet target"),Rollback.ApplyResolvedAction(NativeAction(Source,First.UnitEntityId),Error));
    TestEqual(TEXT("Rejected multi-target action leaves no events"),Rollback.GetLog().GetNextSequence(),BeforeSequence);
    for (int32 I=1;I<3;++I) TestTrue(TEXT("Earlier target damage rolls back with the failed action"),
        FOGLargeNumber::Compare(Rollback.GetState().Units[I].CurrentHp,FOGLargeNumber::FromInt64(1000))==0);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGComposableNativeMechanismTest,
    "OfflineGame.Combat.NativeAbility.ExclusiveAndSharedSkillComposition",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGComposableNativeMechanismTest::RunTest(const FString&)
{
    auto Source=NativeTestUnit(0,TEXT("test:composition.actor"));
    Source.SkillSet.CurrentForm=FOGContentId(TEXT("test:composition.version"));
    const FOGContentId Exclusive(TEXT("test:composition.native")), Shared(TEXT("test:composition.shared"));
    Source.SkillSet.ActiveSkills={Exclusive,Shared};
    FOGResolvedSkillSet Required=Source.SkillSet; Required.ActiveSkills={Exclusive};
    auto Enemy=NativeTestUnit(1,TEXT("test:composition.enemy"));
    Enemy.SkillSet.ActiveSkills={Exclusive};
    const FName AuthorityId(TEXT("test.composable.ability.authority"));
    FOGNativeCombatAuthority Authority; Authority.Id=AuthorityId;
    Authority.Bind=[](FOGTurnBattle&,IOGWorldStore&,const FOGEntityId&,FString&){return true;};
    if (!TestTrue(TEXT("Register independent authority"),FOGNativeCombatMechanisms::RegisterAuthority(MoveTemp(Authority)))) return false;
    ON_SCOPE_EXIT { FOGNativeCombatMechanisms::UnregisterAuthority(AuthorityId); };
    FOGNativeCombatMechanism Mechanism; Mechanism.Identity=Source.IdentityId; Mechanism.Version=Source.SkillSet.CurrentForm;
    Mechanism.AuthorityId=AuthorityId;
    Mechanism.ClaimsSkill=[Exclusive](const auto& Skill){return Skill==Exclusive;};
    Mechanism.ValidateKit=[Required](const auto& Actual,FString& Error)
    {
        if (FOGNativeCombatMechanisms::ContainsKit(Actual,Required)) return true;
        Error=TEXT("Required native skill missing."); return false;
    };
    Mechanism.SupportsAction=[Exclusive](const auto&,const auto& Skill,FString&){return Skill==Exclusive;};
    Mechanism.Preflight=[](const FOGTurnBattle&,const auto& Action,const auto&,FString& Error)
    {
        if (Action.ResolutionJson==TEXT("{}")) return true;
        Error=TEXT("Native preflight rejected."); return false;
    };
    Mechanism.Execute=[](FOGTurnBattle& B,const auto& Action,auto& Unit,FString& Error)
    { return B.ApplyDamage(Unit.UnitEntityId,Action.TargetUnitIds[0],FOGLargeNumber::FromInt64(13),Action.SkillId,Error); };
    Mechanism.BeforeSchedule=[](FOGTurnBattle&,const auto&,auto&,int64& Delay){Delay+=7;};
    if (!TestTrue(TEXT("Register skill-scoped native executor"),FOGNativeCombatMechanisms::Register(MoveTemp(Mechanism)))) return false;
    ON_SCOPE_EXIT { FOGNativeCombatMechanisms::Unregister(Source.IdentityId,Source.SkillSet.CurrentForm); };
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(NativeInitial(Source,{Enemy}),Error)) return false;
    Battle.RequireNativeActionExecutors(true);
    auto Ordinary=NativeStrike(Source); Ordinary.SkillId=Shared;
    auto ExclusiveDefinition=NativeStrike(Source);
    TestFalse(TEXT("Exact exclusive skill cannot be replaced by ordinary packets"),Battle.RegisterNativeAbility(ExclusiveDefinition,Error));
    ExclusiveDefinition.IdentityId=FOGContentId(); ExclusiveDefinition.VersionId=FOGContentId();
    if (!TestTrue(TEXT("Shared skill with same ID remains available to a non-claiming owner"),
        Battle.RegisterNativeAbility(ExclusiveDefinition,Error))) return false;
    TestNull(TEXT("Claiming source cannot borrow wildcard ordinary mechanics"),Battle.ReadNativeAbilityDefinition(Source,Exclusive));
    TestNotNull(TEXT("Non-claiming source resolves its shared ability"),Battle.ReadNativeAbilityDefinition(Enemy,Exclusive));
    if (!TestTrue(TEXT("Shared ability on the same native Version is admitted"),
        Battle.RegisterNativeAbility(Ordinary,Error))) return false;
    auto Action=NativeAction(Source,Enemy.UnitEntityId); Action.SkillId=Shared; Action.ResolutionJson=TEXT("{}");
    if (!TestTrue(TEXT("Shared executor runs in the native transaction"),Battle.ApplyResolvedAction(Action,Error))) return false;
    TestTrue(TEXT("Shared skill applies actual packets"),
        FOGLargeNumber::Compare(Battle.GetState().Units[1].CurrentHp,FOGLargeNumber::FromInt64(800))==0);
    TestEqual(TEXT("Owner-wide native timing still applies to shared action"),Battle.GetState().Units[0].NextActionValue,int64(107));
    const auto Sequence=Battle.GetLog().GetNextSequence();
    Action.SkillId=Exclusive; Action.ResolutionJson=TEXT("{\"deny\":true}");
    TestFalse(TEXT("Native refusal cannot fall back to wildcard packets"),Battle.ApplyResolvedAction(Action,Error));
    TestEqual(TEXT("Rejected action leaves journal unchanged"),Battle.GetLog().GetNextSequence(),Sequence);
    Action.ResolutionJson=TEXT("{}");
    if (!TestTrue(TEXT("Exclusive native mechanism still executes"),Battle.ApplyResolvedAction(Action,Error))) return false;
    TestTrue(TEXT("Exclusive source applies only its native damage"),
        FOGLargeNumber::Compare(Battle.GetState().Units[1].CurrentHp,FOGLargeNumber::FromInt64(787))==0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeAbilityHealingTest,
    "OfflineGame.Combat.NativeAbility.HealingAndDefinitionBoundaries",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativeAbilityHealingTest::RunTest(const FString& Parameters)
{
    auto Source=NativeTestUnit(0,TEXT("test:native.healer"),100);
    Source.SkillSet.ActiveSkills.Add(FOGContentId(TEXT("test:native.restore")));
    const auto Enemy=NativeTestUnit(1,TEXT("test:native.enemy"));
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(NativeInitial(Source,{Enemy}),Error)) return false;
    Battle.RequireNativeActionExecutors(true);
    auto D=NativeStrike(Source,EOGNativeAbilityTargets::Self);
    D.Packets[0].Effect=EOGNativeAbilityEffect::Healing; D.Packets[0].DefenseReference=EOGNativeDefenseReference::Unspecified;
    D.Packets[0].Repeats=1; D.Packets[0].Scaling[0].MultiplierBps=5000;
    if (!TestTrue(TEXT("Self healing admits its actual packet"),Battle.RegisterNativeAbility(D,Error))) return false;
    auto Action=NativeAction(Source,Enemy.UnitEntityId); Action.ResolutionJson=TEXT("{\"amount\":999999}");
    TestFalse(TEXT("Command JSON cannot replace authored numbers"),Battle.ApplyResolvedAction(Action,Error));
    Action.ResolutionJson=TEXT("{}");
    if (!TestTrue(TEXT("Self target expansion ignores stale opponent focus"),Battle.ApplyResolvedAction(Action,Error))) return false;
    TestTrue(TEXT("Healing changes genuine caster HP"),
        FOGLargeNumber::Compare(Battle.GetState().Units[0].CurrentHp,FOGLargeNumber::FromInt64(150))==0);
    auto Paid=D; Paid.bNoResourceCost=false;
    TestFalse(TEXT("Missing resource executor cannot silently make a skill free"),Paid.Validate(Error));
    auto Invalid=NativeStrike(Source); Invalid.Packets[0].DefenseReference=EOGNativeDefenseReference::Unspecified;
    TestFalse(TEXT("Physical damage never gets an invented default DEF reference"),Invalid.Validate(Error));
    Invalid=D; Invalid.IdentityId=FOGContentId(TEXT("character:luminous_valentine.identity"));
    Invalid.VersionId=FOGContentId(TEXT("character:luminous_valentine.version_ln_base"));
    if (FOGNativeCombatMechanisms::Find(Invalid.IdentityId,Invalid.VersionId))
        TestFalse(TEXT("Ordinary definitions cannot overwrite an exact installed specialized executor"),Invalid.Validate(Error));
    auto* Transient=NewObject<UOGNativeCombatAbility>(); Transient->Definition=D;
    TestFalse(TEXT("Transient command objects cannot enter production admission"),Transient->ValidateInstalled(Error));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeAbilityCooldownTest,
    "OfflineGame.Combat.NativeAbility.PerSourceCooldown",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativeAbilityCooldownTest::RunTest(const FString& Parameters)
{
    auto Source=NativeTestUnit(0,TEXT("test:native.actor"));
    Source.SkillSet.ActiveSkills={FOGContentId(TEXT("test:native.primary")),FOGContentId(TEXT("test:native.other"))};
    const auto Enemy=NativeTestUnit(1,TEXT("test:native.enemy"));
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(NativeInitial(Source,{Enemy}),Error)) return false;
    Battle.RequireNativeActionExecutors(true);
    auto First=NativeStrike(Source); First.CooldownOwnerActions=1;
    auto Other=NativeStrike(Source); Other.SkillId=Source.SkillSet.ActiveSkills[1];
    if (!Battle.RegisterNativeAbility(First,Error) || !Battle.RegisterNativeAbility(Other,Error)) return false;
    auto Action=NativeAction(Source,Enemy.UnitEntityId);
    if (!TestTrue(TEXT("First ability executes"),Battle.ApplyResolvedAction(Action,Error))) return false;
    const int64 Sequence=Battle.GetLog().GetNextSequence();
    TestFalse(TEXT("One intervening own action is required"),Battle.ApplyResolvedAction(Action,Error));
    TestEqual(TEXT("Cooldown rejection consumes no turn"),Battle.GetLog().GetNextSequence(),Sequence);
    Action.SkillId=Other.SkillId;
    if (!TestTrue(TEXT("A distinct owned ability advances this source's action count"),Battle.ApplyResolvedAction(Action,Error))) return false;
    Action.SkillId=First.SkillId;
    TestTrue(TEXT("Primary is ready after the exact intervening own action"),Battle.ApplyResolvedAction(Action,Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGSharedNativeAbilityTest,
    "OfflineGame.Combat.NativeAbilities.SharedSkillConnectsDifferentSources",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGSharedNativeAbilityTest::RunTest(const FString&)
{
    auto Source=NativeTestUnit(0,TEXT("test:shared.source"));
    auto Enemy=NativeTestUnit(1,TEXT("test:shared.other"));
    const FOGContentId SharedSkill(TEXT("test:shared.skill"));
    Source.SkillSet.ActiveSkills={SharedSkill}; Enemy.SkillSet.ActiveSkills={SharedSkill};
    Enemy.SkillSet.CurrentForm=FOGContentId(TEXT("test:shared.other_version"));
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(NativeInitial(Source,{Enemy}),Error)) return false;
    Battle.RequireNativeActionExecutors(true);
    auto Definition=NativeStrike(Source); Definition.IdentityId=FOGContentId(); Definition.VersionId=FOGContentId();
    if (!TestTrue(TEXT("One global skill admission"),Battle.RegisterNativeAbility(Definition,Error))) return false;
    TestTrue(TEXT("Original source owns registered executor"),Battle.HasNativeActionExecutor(Source,SharedSkill,Error));
    TestTrue(TEXT("Different Identity/Version connects without a duplicate definition"),Battle.HasNativeActionExecutor(Enemy,SharedSkill,Error));
    auto Override=Definition; Override.IdentityId=Source.IdentityId;
    TestFalse(TEXT("Later narrower scope cannot replace admitted shared mechanics"),Battle.RegisterNativeAbility(Override,Error));
    TestTrue(TEXT("Shared ability executes real packets"),Battle.ApplyResolvedAction(NativeAction(Source,Enemy.UnitEntityId),Error));
    const auto* Actual=Battle.GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Enemy.UnitEntityId;});
    TestTrue(TEXT("Shared executor changes actual battle HP"),Actual && FOGLargeNumber::Compare(Actual->CurrentHp,Enemy.CurrentHp)<0);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeResourceCostTest,
    "OfflineGame.Combat.NativeAbilities.ResourceCostsAreAtomicAndPerUnit",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeResourceCostTest::RunTest(const FString&)
{
    auto Source=NativeTestUnit(0,TEXT("test:resource.source"));
    auto Enemy=NativeTestUnit(1,TEXT("test:resource.enemy"),10000);
    Source.SkillSet.ActiveSkills={FOGContentId(TEXT("test:resource.skill"))};
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(NativeInitial(Source,{Enemy}),Error)) return false;
    Battle.RequireNativeActionExecutors(true);
    FOGCombatResourceSpecification Resource;
    Resource.ResourceId=FOGContentId(TEXT("test:resource.meter")); Resource.DisplayName=FText::FromString(TEXT("Test meter"));
    Resource.Maximum=10; Resource.OpeningValue=3;
    if (!Battle.ConfigureNativeResource(Source.UnitEntityId,Resource,Error) ||
        !Battle.ConfigureNativeResource(Enemy.UnitEntityId,Resource,Error)) return false;
    auto Definition=NativeStrike(Source); Definition.bNoResourceCost=false;
    FOGNativeAbilityResourceAmount Cost; Cost.ResourceId=Resource.ResourceId; Cost.Amount=2;
    FOGNativeAbilityResourceAmount Gain=Cost; Gain.Amount=1;
    Definition.ResourceCosts={Cost}; Definition.ResourceChanges={Gain};
    if (!Battle.RegisterNativeAbility(Definition,Error)) return false;
    auto Action=NativeAction(Source,Enemy.UnitEntityId);
    TestTrue(TEXT("Paid skill executes"),Battle.ApplyResolvedAction(Action,Error));
    const auto Read=[&](const FOGEntityId& Id)
    { return Battle.GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Id;})->BattleResources[0].Value; };
    TestEqual(TEXT("Exact cost then gain once per skill, not once per hit"),Read(Source.UnitEntityId),int64(2));
    TestEqual(TEXT("Other unit's same named meter is independent"),Read(Enemy.UnitEntityId),int64(3));
    TestTrue(TEXT("Second paid skill executes"),Battle.ApplyResolvedAction(Action,Error));
    const auto Sequence=Battle.GetLog().GetNextSequence();
    const auto Before=Battle.GetState().Units[1].CurrentHp;
    TestFalse(TEXT("Unaffordable skill is rejected"),Battle.ApplyResolvedAction(Action,Error));
    TestEqual(TEXT("Rejected cost consumes no timeline/log step"),Battle.GetLog().GetNextSequence(),Sequence);
    TestTrue(TEXT("Rejected cost causes no damage"),Battle.GetState().Units[1].CurrentHp==Before);
    TestEqual(TEXT("Rejected cost leaves the meter unchanged"),Read(Source.UnitEntityId),int64(1));
    TestTrue(TEXT("Identical re-admission is idempotent"),Battle.ConfigureNativeResource(Source.UnitEntityId,Resource,Error));
    TestEqual(TEXT("Re-admission cannot refill a spent meter"),Read(Source.UnitEntityId),int64(1));
    TArray<uint8> Bytes;
    if (!TestTrue(TEXT("Registered meters export"),Battle.ExportNativeCheckpoint(Bytes,Error))) return false;
    FOGTurnBattle Restored;
    if (!TestTrue(TEXT("Registered meters restore"),Restored.RestoreNativeCheckpoint(Bytes,{},Error))) return false;
    const auto* RestoredOwner=Restored.GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Source.UnitEntityId;});
    if (!TestTrue(TEXT("Exact owner restored"),RestoredOwner && RestoredOwner->BattleResources.Num()==1)) return false;
    TestEqual(TEXT("Spent meter survives recovery"),RestoredOwner->BattleResources[0].Value,int64(1));
    TestTrue(TEXT("Idempotent admission after recovery"),Restored.ConfigureNativeResource(Source.UnitEntityId,Resource,Error));
    auto Changed=Resource; ++Changed.Maximum;
    TestFalse(TEXT("Admission cannot replace an authored capacity"),Restored.ConfigureNativeResource(Source.UnitEntityId,Changed,Error));
    // Deliberately corrupt a disposable test-only state to exercise fail-closed export/admission.
    FOGTurnBattle Corrupt=Restored;
    auto& CorruptState=const_cast<FOGTurnBattleState&>(Corrupt.GetState());
    auto* CorruptOwner=CorruptState.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Source.UnitEntityId;});
    if (!CorruptOwner || CorruptOwner->BattleResources.Num()!=1) return false;
    ++CorruptOwner->BattleResources[0].Maximum;
    TArray<uint8> InvalidBytes;
    TestFalse(TEXT("Mismatched capacity cannot be checkpointed"),Corrupt.ExportNativeCheckpoint(InvalidBytes,Error));
    TestFalse(TEXT("Re-admission cannot bless mismatched capacity"),Corrupt.ConfigureNativeResource(Source.UnitEntityId,Resource,Error));
    CorruptOwner->BattleResources[0].Maximum=Resource.Maximum;
    auto Meter=CorruptOwner->BattleResources[0];
    CorruptOwner->BattleResources.Add(Meter);
    TestFalse(TEXT("Duplicate meter cannot be checkpointed"),Corrupt.ExportNativeCheckpoint(InvalidBytes,Error));
    TestFalse(TEXT("Duplicate meter cannot be re-admitted"),Corrupt.ConfigureNativeResource(Source.UnitEntityId,Resource,Error));
    CorruptOwner->BattleResources.Reset();
    TestFalse(TEXT("Orphaned specification cannot be checkpointed"),Corrupt.ExportNativeCheckpoint(InvalidBytes,Error));
    TestFalse(TEXT("Missing meter is not silently refilled"),Corrupt.ConfigureNativeResource(Source.UnitEntityId,Resource,Error));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeResourceSaturationTest,
    "OfflineGame.Combat.NativeAbilities.ResourceOnlySkillSaturatesWithoutOverflow",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeResourceSaturationTest::RunTest(const FString&)
{
    auto Source=NativeTestUnit(0,TEXT("test:capacity.source"));
    const auto Enemy=NativeTestUnit(1,TEXT("test:capacity.enemy"));
    Source.SkillSet.ActiveSkills={FOGContentId(TEXT("test:capacity.skill"))};
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(NativeInitial(Source,{Enemy}),Error)) return false;
    Battle.RequireNativeActionExecutors(true);
    FOGCombatResourceSpecification Resource;
    Resource.ResourceId=FOGContentId(TEXT("test:capacity.meter")); Resource.DisplayName=FText::FromString(TEXT("Capacity"));
    Resource.Maximum=MAX_int64; Resource.OpeningValue=MAX_int64-1;
    if (!Battle.ConfigureNativeResource(Source.UnitEntityId,Resource,Error)) return false;
    auto Definition=NativeStrike(Source); Definition.Packets.Reset(); Definition.Targets=EOGNativeAbilityTargets::Self;
    FOGNativeAbilityResourceAmount Gain; Gain.ResourceId=Resource.ResourceId; Gain.Amount=MAX_int64;
    Definition.ResourceChanges={Gain};
    if (!Battle.RegisterNativeAbility(Definition,Error)) return false;
    TestTrue(TEXT("Resource-only skill resolves through the real executor"),Battle.ApplyResolvedAction(NativeAction(Source,Source.UnitEntityId),Error));
    TestEqual(TEXT("Near-int64 resource gain saturates safely"),Battle.GetState().Units[0].BattleResources[0].Value,int64(MAX_int64));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeTurnCheckpointTest,
    "OfflineGame.Combat.Recovery.ExactTurnTimelineAndNativeCooldown",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeTurnCheckpointTest::RunTest(const FString&)
{
    auto Source=NativeTestUnit(0,TEXT("test:recovery.source"));
    Source.SkillSet.ActiveSkills={FOGContentId(TEXT("test:recovery.strike"))};
    auto Enemy=NativeTestUnit(1,TEXT("test:recovery.enemy"));
    const int64 Exact=9007199254740993LL;
    Source.NextActionValue=Exact; Enemy.NextActionValue=Exact+10000;
    auto Initial=NativeInitial(Source,{Enemy}); Initial.CurrentActionValue=Exact;
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(Initial,Error)) return false;
    Battle.RequireNativeActionExecutors(true);
    auto Ability=NativeStrike(Source); Ability.CooldownOwnerActions=3;
    if (!Battle.RegisterNativeAbility(Ability,Error) || !Battle.ApplyResolvedAction(NativeAction(Source,Enemy.UnitEntityId),Error)) return false;
    TArray<uint8> Bytes; if (!Battle.ExportNativeCheckpoint(Bytes,Error)) { AddError(Error); return false; }
    FOGTurnBattle Restored; if (!Restored.RestoreNativeCheckpoint(Bytes,{},Error)) { AddError(Error); return false; }
    TestEqual(TEXT("Timeline beyond floating-point integer precision remains exact"),
        Restored.GetState().CurrentActionValue,Battle.GetState().CurrentActionValue);
    TestEqual(TEXT("Per-unit next action is restored exactly"),Restored.GetState().Units[0].NextActionValue,Battle.GetState().Units[0].NextActionValue);
    TestTrue(TEXT("Actual HP is restored without replaying damage"),Restored.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(800));
    FOGResolvedCombatAction Expanded;
    TestFalse(TEXT("Restoring does not reset the native owner-action cooldown"),
        Restored.ValidateResolvedAction(NativeAction(Source,Enemy.UnitEntityId),Expanded,Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeCallbackRecoveryTest,
    "OfflineGame.Combat.Recovery.CallbacksRebindWithoutSerializedPermission",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeCallbackRecoveryTest::RunTest(const FString&)
{
    auto Source=NativeTestUnit(0,TEXT("test:callback.identity"));
    Source.SkillSet.ActiveSkills={FOGContentId(TEXT("test:callback.strike"))};
    auto Enemy=NativeTestUnit(1,TEXT("test:callback.identity"));
    Enemy.SkillSet.CurrentForm=FOGContentId(TEXT("test:callback.alternate_version"));
    FOGIdentityExclusivityContext OriginalIdentity;
    OriginalIdentity.Override=[](const auto&,const auto&){return EOGIdentityExclusivityOverrideDecision::AllowDuplicate;};
    FOGCombatConditionEvaluator OriginalConditions=[](const auto&,const auto&,const auto&){return true;};
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(NativeInitial(Source,{Enemy}),{},OriginalConditions,OriginalIdentity,{},Error) ||
        !Battle.RegisterNativeAbility(NativeStrike(Source),Error) ||
        !Battle.ApplyResolvedAction(NativeAction(Source,Enemy.UnitEntityId),Error)) return false;
    TArray<uint8> Bytes; if (!Battle.ExportNativeCheckpoint(Bytes,Error)) {AddError(Error);return false;}
    FOGTurnBattle Restored;
    TestFalse(TEXT("A saved callback requirement cannot grant its own authority"),Restored.RestoreNativeCheckpoint(Bytes,{},Error));
    TestFalse(TEXT("Rejected callback restore publishes no partial battle"),Restored.GetState().BattleId.IsValid());
    int32 FreshCalls=0; bool Allow=false;
    auto Fresh=[&]()
    {
        FOGCombatRecoveryBindings B;
        B.Identity.Override=[&](const auto&,const auto&)
        {++FreshCalls;return Allow?EOGIdentityExclusivityOverrideDecision::AllowDuplicate:EOGIdentityExclusivityOverrideDecision::RejectDuplicate;};
        B.Conditions=[](const auto&,const auto&,const auto&){return true;}; return B;
    };
    TestFalse(TEXT("Fresh native authority can reject what the old session allowed"),
        Restored.RestoreNativeCheckpointWithBindings(Bytes,Fresh(),Error));
    TestTrue(TEXT("Restore evaluated the new native callback"),FreshCalls>0);
    Allow=true;
    if (!TestTrue(TEXT("Complete installed callback bindings restore atomically"),
        Restored.RestoreNativeCheckpointWithBindings(Bytes,Fresh(),Error))) {AddError(Error);return false;}
    TestTrue(TEXT("Restoration keeps actual already-resolved damage"),
        Restored.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(800));
    TestEqual(TEXT("Restoration does not replay the action log"),Restored.GetLog().GetNextSequence(),Battle.GetLog().GetNextSequence());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeOpponentExactHealthWindow,
    "OfflineGame.Combat.NativeOpponent.ExactAuthoredHealthWindow",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativeOpponentExactHealthWindow::RunTest(const FString&)
{
    auto Source=NativeTestUnit(0,TEXT("test:health_window.opponent"));
    Source.SkillSet.ActiveSkills={FOGContentId(TEXT("test:health_window.ability"))};
    auto State=NativeInitial(Source,{NativeTestUnit(1,TEXT("test:health_window.enemy"))});
    State.Status=EOGTurnBattleStatus::Running;
    auto* Policy=NewObject<UOGNativeTurnPolicy>();
    Policy->CanonicalIdentityField=TEXT("identity");
    Policy->CanonicalVersionField=TEXT("version");
    Policy->CanonicalLifeField=TEXT("life");
    Policy->RequiredLifeValue=TEXT("alive");
    FOGNativeTurnRule Rule; Rule.SkillId=Source.SkillSet.ActiveSkills[0];
    Rule.RuleId=TEXT("conditional"); Rule.Targets=EOGNativeTurnTarget::Self;
    Rule.bUseOwnHealthWindow=true; Rule.MaximumOwnHealthBps=3300;
    Policy->Rules={Rule};
    FOGResolvedCombatAction Action; FName Decision; FString Error;
    auto Decide=[&](int64 Hp,int64 Maximum)
    {
        return FOGLargeNumber::TryFromInt64Exact(Hp,State.Units[0].CurrentHp) &&
            FOGLargeNumber::TryFromInt64Exact(Maximum,State.Units[0].Stats.MaxHp) &&
            Policy->BuildDecision(State,Source.UnitEntityId,NAME_None,Action,Decision,Error);
    };
    TestFalse(TEXT("Rounded upper threshold cannot admit health above 33 percent"),Decide(407407404,1234567890));
    TestTrue(TEXT("Maximum includes exact equality"),Decide(132,400));
    TestTrue(TEXT("Maximum admits health below 33 percent"),Decide(407407403,1234567890));
    Policy->Rules[0].MinimumOwnHealthBps=3300;
    Policy->Rules[0].MaximumOwnHealthBps=10000;
    TestFalse(TEXT("Rounded lower threshold cannot admit health below 33 percent"),Decide(407407400,1234567880));
    TestTrue(TEXT("Minimum includes exact equality"),Decide(132,400));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativePlayerAutoRankingTest,
    "OfflineGame.Combat.PlayerAuto.LegalRankedFallback",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativePlayerAutoRankingTest::RunTest(const FString& Parameters)
{
    auto Source=NativeTestUnit(0,TEXT("test:auto.actor"));
    Source.SkillSet.ActiveSkills={FOGContentId(TEXT("test:auto.weak")),FOGContentId(TEXT("test:auto.strong")),
        FOGContentId(TEXT("test:auto.unavailable"))};
    const auto Enemy=NativeTestUnit(1,TEXT("test:auto.enemy"));
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(NativeInitial(Source,{Enemy}),Error)) { AddError(Error); return false; }
    Battle.RequireNativeActionExecutors(true);
    auto Weak=NativeStrike(Source); Weak.Packets[0].Repeats=1;
    auto Strong=Weak; Strong.SkillId=Source.SkillSet.ActiveSkills[1];
    Strong.Packets[0].Scaling[0].MultiplierBps=30000;
    if (!Battle.RegisterNativeAbility(Weak,Error) || !Battle.RegisterNativeAbility(Strong,Error))
    { AddError(Error); return false; }
    FOGNativeBattleCommandSet Set;
    for (const auto& Skill:Source.SkillSet.ActiveSkills)
    { FOGNativeBattleCommand C; C.Id=FName(*Skill.ToString()); C.SkillId=Skill; Set.Commands.Add(C); }
    const auto Sequence=Battle.GetLog().GetNextSequence();
    TArray<FOGResolvedCombatAction> Ranked;
    FOGNativeBattleCommands::RankLegalAutoActions(Battle,Source,Set,Ranked);
    if (!TestEqual(TEXT("Only real legal installed abilities"),Ranked.Num(),2)) return false;
    TestTrue(TEXT("Higher authored impact is preferred"),Ranked[0].SkillId==Strong.SkillId);
    TestTrue(TEXT("Enemy is the actual legal target"),Ranked[0].TargetUnitIds.Num()==1 &&
        Ranked[0].TargetUnitIds[0]==Enemy.UnitEntityId);
    TestEqual(TEXT("No combat log or turn mutation during selection"),Battle.GetLog().GetNextSequence(),Sequence);
    TestTrue(TEXT("No speculative damage"),Battle.GetState().Units[1].CurrentHp==Enemy.CurrentHp);
    TestFalse(TEXT("No preview receipt"),Ranked[0].ActionId.IsValid());
    FOGNativeBattleCommands::RankLegalAutoActions(Battle,Enemy,Set,Ranked);
    TestTrue(TEXT("Never chooses an out-of-turn action"),Ranked.IsEmpty());
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativePlayerAutoExactHpTest,
    "OfflineGame.Combat.PlayerAuto.ExactAuthoredHealthThreshold",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativePlayerAutoExactHpTest::RunTest(const FString&)
{
    auto Source=NativeTestUnit(0,TEXT("test:auto_exact.actor"));
    Source.SkillSet.ActiveSkills={FOGContentId(TEXT("test:auto_exact.weak")),FOGContentId(TEXT("test:auto_exact.strong"))};
    auto Enemy=NativeTestUnit(1,TEXT("test:auto_exact.enemy"));
    auto Weak=NativeStrike(Source); Weak.Packets[0].Repeats=1;
    auto Strong=Weak; Strong.SkillId=Source.SkillSet.ActiveSkills[1];
    Strong.Packets[0].Scaling[0].MultiplierBps=30000;
    FOGNativeBattleCommandSet Set;
    for (const auto& Skill:Source.SkillSet.ActiveSkills)
    { FOGNativeBattleCommand Cmd; Cmd.Id=FName(*Skill.ToString()); Cmd.SkillId=Skill; Set.Commands.Add(Cmd); }
    FOGPlayerTurnRule Rule; Rule.Skill=Weak.SkillId; Rule.Command=Set.Commands[0].Id;
    for (const bool FocusThreshold:{false,true})
    {
        Rule.MaximumOwnHpPercent=FocusThreshold?100:33;
        Rule.MaximumFocusHpPercent=FocusThreshold?33:100;
        Rule.Focus=FocusThreshold?EOGPlayerTurnFocus::Opponent:EOGPlayerTurnFocus::Any;
        for (const bool Above:{true,false})
        {
            auto Owner=Source; auto Target=Enemy; auto& Unit=FocusThreshold?Target:Owner;
            Unit.Stats.MaxHp=FOGLargeNumber(123456789,1);
            Unit.CurrentHp=FOGLargeNumber(Above?407407404:407407403,0);
            FOGTurnBattle Battle; FString Error;
            if (!Battle.Initialize(NativeInitial(Owner,{Target}),Error) || !Battle.RegisterNativeAbility(Weak,Error) ||
                !Battle.RegisterNativeAbility(Strong,Error)) return false;
            TArray<FOGResolvedCombatAction> Ranked;
            FOGNativeBattleCommands::RankLegalAutoActions(Battle,Owner,Set,Ranked,{Rule});
            if (!TestEqual(TEXT("Both approved commands remain legal"),Ranked.Num(),2)) return false;
            TestTrue(TEXT("Only the actual 33 percent threshold grants policy priority"),
                Ranked[0].SkillId==(Above?Strong.SkillId:Weak.SkillId));
        }
    }
    int32 Order=2;
    TestTrue(TEXT("Exact equality remains eligible"),
        FOGLargeNumber::TryCompareIntegerScaled(FOGLargeNumber::FromInt64(33),100,
            FOGLargeNumber::FromInt64(100),33,Order) && Order==0);
    return true;
}
namespace
{
class FIndependentMechanismState final : public FOGNativeCombatExtensionState
{
public:
    int32 Actions=0;
    TUniquePtr<FOGNativeCombatExtensionState> Clone() const override
    { return MakeUnique<FIndependentMechanismState>(*this); }
    bool SerializeCheckpoint(FArchive& Ar,int32 Version,FString& Error) override
    { if (Version!=1) return false; Ar<<Actions; return !Ar.IsError(); }
    bool Validate(const FOGTurnBattle&,FString&) const override { return Actions>=0; }
};
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGIndependentMechanismsTest,
    "OfflineGame.Combat.Mechanisms.IndependentFamiliesAndCheckpoint",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGIndependentMechanismsTest::RunTest(const FString&)
{
    auto A=NativeTestUnit(0,TEXT("test:mechanism.a"));
    auto B=NativeTestUnit(1,TEXT("test:mechanism.b"));
    A.SkillSet.CurrentForm=FOGContentId(TEXT("test:mechanism.a.version"));
    B.SkillSet.CurrentForm=FOGContentId(TEXT("test:mechanism.b.version"));
    A.SkillSet.ActiveSkills={FOGContentId(TEXT("test:mechanism.a.strike"))};
    B.SkillSet.ActiveSkills={FOGContentId(TEXT("test:mechanism.b.strike"))};
    const FName FamilyA(TEXT("test.mechanism.a")),FamilyB(TEXT("test.mechanism.b"));
    bool Reject=false;
    const auto Register=[&](const FOGCombatUnitState& Unit,FName Family)
    {
        FOGNativeCombatAuthority Authority;
        Authority.Id=Family;
        Authority.Bind=[](FOGTurnBattle&,IOGWorldStore&,const FOGEntityId&,FString&){return true;};
        Authority.CreateState=[]()->TUniquePtr<FOGNativeCombatExtensionState>
        {return MakeUnique<FIndependentMechanismState>();};
        if (!FOGNativeCombatMechanisms::RegisterAuthority(MoveTemp(Authority))) return false;
        FOGNativeCombatMechanism M;
        M.Identity=Unit.IdentityId; M.Version=Unit.SkillSet.CurrentForm; M.AuthorityId=Family;
        M.ValidateKit=[Kit=Unit.SkillSet](const FOGResolvedSkillSet& Actual,FString&)
        {return FOGNativeCombatMechanisms::MatchesKit(Actual,Kit);};
        M.SupportsAction=[Skill=Unit.SkillSet.ActiveSkills[0]](const FOGCombatUnitState&,const FOGContentId& Id,FString&)
        {return Id==Skill;};
        M.Preflight=[](const FOGTurnBattle&,const FOGResolvedCombatAction&,const FOGCombatUnitState&,FString&){return true;};
        M.Execute=[Family,&Reject](FOGTurnBattle& Battle,const FOGResolvedCombatAction& Action,FOGCombatUnitState& Source,FString& Error)
        {
            auto* State=static_cast<FIndependentMechanismState*>(Battle.FindMechanismState(Family));
            if (!State || Action.TargetUnitIds.Num()!=1) return false;
            ++State->Actions;
            if (Reject) { Error=TEXT("Intentional fixture rollback"); return false; }
            const auto SourceId=Source.UnitEntityId;
            const auto SourceAddress=reinterpret_cast<UPTRINT>(&Source);
            const auto StateAddress=reinterpret_cast<UPTRINT>(State);
            if (!Battle.ApplyDamage(SourceId,Action.TargetUnitIds[0],FOGLargeNumber::FromInt64(123),Action.SkillId,Error)) return false;
            const auto* Current=Battle.GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==SourceId;});
            if (reinterpret_cast<UPTRINT>(Current)!=SourceAddress ||
                reinterpret_cast<UPTRINT>(Battle.FindMechanismState(Family))!=StateAddress)
            { Error=TEXT("Trusted vitality call moved borrowed source or mechanism state."); return false; }
            FString NestedError;
            if (Battle.ApplyResolvedAction(Action,NestedError) ||
                !NestedError.Contains(TEXT("nested combat root")))
            { Error=TEXT("Callback did not reject a nested root replacement."); return false; }
            TArray<uint8> Partial;
            if (Battle.ExportNativeCheckpoint(Partial,NestedError) || !Partial.IsEmpty())
            { Error=TEXT("Callback exported an unfinished candidate."); return false; }
            return true;
        };
        return FOGNativeCombatMechanisms::Register(MoveTemp(M));
    };
    ON_SCOPE_EXIT
    {
        FOGNativeCombatMechanisms::Unregister(A.IdentityId,A.SkillSet.CurrentForm);
        FOGNativeCombatMechanisms::Unregister(B.IdentityId,B.SkillSet.CurrentForm);
        FOGNativeCombatMechanisms::UnregisterAuthority(FamilyA);
        FOGNativeCombatMechanisms::UnregisterAuthority(FamilyB);
    };
    if (!TestTrue(TEXT("Register unrelated exact mechanisms"),Register(B,FamilyB) && Register(A,FamilyA))) return false;
    FOGTurnBattle Battle; FString Error;
    if (!TestTrue(TEXT("Initialize with two independently authored mechanisms"),Battle.Initialize(NativeInitial(A,{B}),Error))) return false;
    Battle.RequireNativeActionExecutors(true);
    TArray<FOGNativeCombatAuthorityRequirement> Required,Decoded;
    FString Manifest;
    if (!FOGNativeCombatMechanisms::CollectAuthorities(Battle.GetState().Units,Required,Error) ||
        !FOGNativeCombatMechanisms::EncodeAuthorities(Required,Manifest,Error) ||
        !FOGNativeCombatMechanisms::DecodeAuthorities(Manifest,Decoded,Error)) return false;
    if (!TestEqual(TEXT("Both authority families retained"),Decoded.Num(),2)) return false;
    TestTrue(TEXT("Authority order independent of registration"),Decoded[0].Id==FamilyA && Decoded[1].Id==FamilyB);
    const auto Count=[](const FOGTurnBattle& Target,FName Family)
    {
        const auto* State=static_cast<const FIndependentMechanismState*>(Target.FindMechanismState(Family));
        return State?State->Actions:-1;
    };
    const int64 Sequence=Battle.GetLog().GetNextSequence();
    Reject=true;
    TestFalse(TEXT("Rejected mechanism mutation rolls back"),Battle.ApplyResolvedAction(NativeAction(A,B.UnitEntityId),Error));
    TestEqual(TEXT("Candidate state clone did not leak"),Count(Battle,FamilyA),0);
    TestEqual(TEXT("Rejected action did not publish events"),Battle.GetLog().GetNextSequence(),Sequence);
    Reject=false;
    if (!TestTrue(TEXT("Independent mechanism executes"),Battle.ApplyResolvedAction(NativeAction(A,B.UnitEntityId),Error))) return false;
    TestEqual(TEXT("Only acting family state changed"),Count(Battle,FamilyA),1);
    TestEqual(TEXT("Other family state preserved"),Count(Battle,FamilyB),0);
    TestTrue(TEXT("Actual shared HP mutation"),Battle.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(877));
    TArray<uint8> Bytes;
    if (!TestTrue(TEXT("Export versioned mechanism blocks"),Battle.ExportNativeCheckpoint(Bytes,Error))) return false;
    FOGTurnBattle Restored;
    TestFalse(TEXT("Saved data cannot grant its own authority"),Restored.RestoreNativeCheckpoint(Bytes,{},Error));
    FOGCombatRecoveryBindings Bindings;
    Bindings.RebindSpecialized=[](FOGTurnBattle&,FString&){return true;};
    if (!TestTrue(TEXT("Restore with installed binding authority"),Restored.RestoreNativeCheckpointWithBindings(Bytes,MoveTemp(Bindings),Error))) return false;
    TestEqual(TEXT("First family checkpoint retained"),Count(Restored,FamilyA),1);
    TestEqual(TEXT("Second family checkpoint retained"),Count(Restored,FamilyB),0);
    TestTrue(TEXT("HP restored without replay"),Restored.GetState().Units[1].CurrentHp==Battle.GetState().Units[1].CurrentHp);
    return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeAbilityConstitutionAuthorityTest,
    "OfflineGame.Combat.NativeAbility.CommittedConstitutionPreflightAndRecovery",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativeAbilityConstitutionAuthorityTest::RunTest(const FString&)
{
    auto Source=NativeTestUnit(0,TEXT("test:native.capability_source"));
    Source.SkillSet.ActiveSkills.Add(FOGContentId(TEXT("test:native.capability_strike")));
    const auto Enemy=NativeTestUnit(1,TEXT("test:native.capability_enemy"));
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(NativeInitial(Source,{Enemy}),Error)) return false;
    Battle.RequireNativeActionExecutors(true);
    auto Definition=NativeStrike(Source); Definition.RequiredSourceCapabilities={FName(TEXT("authored.strike"))};
    TestFalse(TEXT("Required capability cannot admit without installed authority"),Battle.RegisterNativeAbility(Definition,Error));
    bool Granted=false,Available=true;
    FOGCombatSourceCapabilityResolver Resolver=[&](const FOGCombatUnitState& Unit,const TArray<FName>& Keys,bool& Allowed,FString& Out)
    {
        Allowed=false;
        if (!Available) { Out=TEXT("fixture authority unavailable"); return false; }
        Allowed=Granted && Unit.UnitEntityId==Source.UnitEntityId && Keys==Definition.RequiredSourceCapabilities; return true;
    };
    Battle.BindSourceCapabilities(Resolver);
    auto Duplicate=Definition; Duplicate.RequiredSourceCapabilities.Add(Definition.RequiredSourceCapabilities[0]);
    TestFalse(TEXT("Ambiguous capability requirement rejected"),Duplicate.Validate(Error));
    if (!TestTrue(TEXT("Admit authored requirement"),Battle.RegisterNativeAbility(Definition,Error))) return false;
    const auto Action=NativeAction(Source,Enemy.UnitEntityId);
    const auto Sequence=Battle.GetLog().GetNextSequence();
    TestFalse(TEXT("Denied capability cannot resolve attack"),Battle.ApplyResolvedAction(Action,Error));
    Available=false;
    TestFalse(TEXT("Unavailable authority cannot resolve attack"),Battle.ApplyResolvedAction(Action,Error));
    TestEqual(TEXT("Rejected attempts preserve log"),Battle.GetLog().GetNextSequence(),Sequence);
    TestTrue(TEXT("Rejected attempts preserve health"),Battle.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(1000));
    Available=true;
    TArray<uint8> Bytes;
    if (!TestTrue(TEXT("Save exact authored capability requirement"),Battle.ExportNativeCheckpoint(Bytes,Error))) return false;
    FOGTurnBattle Reopened;
    TestFalse(TEXT("Recovery cannot omit required authority"),Reopened.RestoreNativeCheckpointWithBindings(Bytes,FOGCombatRecoveryBindings{},Error));
    FOGCombatRecoveryBindings Bindings; Bindings.SourceCapabilities=Resolver;
    if (!TestTrue(TEXT("Recover with installed constitution authority"),Reopened.RestoreNativeCheckpointWithBindings(Bytes,MoveTemp(Bindings),Error))) return false;
    TestFalse(TEXT("Recovered requirement remains denied"),Reopened.ApplyResolvedAction(Action,Error));
    Granted=true;
    if (!TestTrue(TEXT("Current canonical capability allows the same action"),Reopened.ApplyResolvedAction(Action,Error))) return false;
    TestTrue(TEXT("Shared ability resolves exact damage"),Reopened.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(800));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeClockBoundaryTest,
    "OfflineGame.Combat.NativeAbility.CheckedOwnActionAndTurnClocks",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeClockBoundaryTest::RunTest(const FString&)
{
    int64 Deadline=0;
    TestTrue(TEXT("Largest representable deadline is valid"),OGCheckedCombatClock::TryAdd<int64>(MAX_int64-2,2,Deadline));
    TestEqual(TEXT("Exact deadline"),Deadline,int64(MAX_int64));
    TestFalse(TEXT("Unrepresentable cooldown does not wrap"),OGCheckedCombatClock::TryAdd<int64>(MAX_int64-1,2,Deadline));
    TestEqual(TEXT("Failed addition preserves output"),Deadline,int64(MAX_int64));
    TestFalse(TEXT("Two remaining owner actions are not ready"),
        OGCheckedCombatClock::IsNextActionReady<int64>(MAX_int64-2,MAX_int64));
    TestTrue(TEXT("One remaining owner action is ready"),
        OGCheckedCombatClock::IsNextActionReady<int64>(MAX_int64-1,MAX_int64));
    TestTrue(TEXT("Readiness does not overflow when count is exhausted"),
        OGCheckedCombatClock::IsNextActionReady<int64>(MAX_int64,MAX_int64));

    auto Source=NativeTestUnit(0,TEXT("test:clock.source"));
    Source.SkillSet.ActiveSkills={FOGContentId(TEXT("test:clock.skill"))};
    const auto Enemy=NativeTestUnit(1,TEXT("test:clock.enemy"));
    auto State=NativeInitial(Source,{Enemy}); State.ResolvedOrdinaryTurns=MAX_int64-1;
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(State,Error)) { AddError(Error); return false; }
    Battle.RequireNativeActionExecutors(true);
    if (!Battle.RegisterNativeAbility(NativeStrike(Source),Error) ||
        !Battle.ApplyResolvedAction(NativeAction(Source,Enemy.UnitEntityId),Error)) { AddError(Error); return false; }
    TestEqual(TEXT("Last representable ordinary turn commits exactly"),Battle.GetState().ResolvedOrdinaryTurns,int64(MAX_int64));
    const auto Sequence=Battle.GetLog().GetNextSequence();
    const auto Hp=Battle.GetState().Units[1].CurrentHp;
    TestFalse(TEXT("An exhausted count cannot grant a free extra ordinary action"),
        Battle.ApplyResolvedAction(NativeAction(Source,Enemy.UnitEntityId),Error));
    TestEqual(TEXT("Rejected action appends no log"),Battle.GetLog().GetNextSequence(),Sequence);
    TestTrue(TEXT("Rejected action leaves HP unchanged"),Battle.GetState().Units[1].CurrentHp==Hp);

    auto NearEnd=NativeInitial(Source,{Enemy}); NearEnd.CurrentActionValue=MAX_int64-50;
    FOGTurnBattle Timeline;
    if (!Timeline.Initialize(NearEnd,Error)) { AddError(Error); return false; }
    Timeline.RequireNativeActionExecutors(true);
    if (!Timeline.RegisterNativeAbility(NativeStrike(Source),Error)) return false;
    const auto Before=Timeline.GetLog().GetNextSequence();
    TestFalse(TEXT("Unrepresentable ordinary scheduling rejects instead of saturating"),
        Timeline.ApplyResolvedAction(NativeAction(Source,Enemy.UnitEntityId),Error));
    TestEqual(TEXT("Rejected scheduling preserves log"),Timeline.GetLog().GetNextSequence(),Before);
    TestEqual(TEXT("Rejected scheduling preserves clock"),Timeline.GetState().CurrentActionValue,int64(MAX_int64-50));
    TestTrue(TEXT("Rejected scheduling preserves HP"),Timeline.GetState().Units[1].CurrentHp==Enemy.CurrentHp);

    int64 Scaled=0;
    TestTrue(TEXT("Full-width authored speed ratio preserves floor"),
        OGCheckedCombatClock::TryScaleDelay<int64>(MAX_int64,10000,10800,Scaled));
    TestEqual(TEXT("Exact speed projection"),Scaled,int64(8540159293384051673LL));
    TestFalse(TEXT("Unrepresentable effective delay rejects"),
        OGCheckedCombatClock::TryScaleDelay<int64>(MAX_int64,2,1,Scaled));
    TestTrue(TEXT("Earliest signed shift clamps to the actual clock"),
        OGCheckedCombatClock::TryShift<int64>(100,200,MIN_int64,Scaled));
    TestEqual(TEXT("Clamp to now, not a negative timestamp"),Scaled,int64(100));

    auto ShiftEnemy=Enemy; ShiftEnemy.NextActionValue=MAX_int64-2;
    FOGTurnBattle Shift; if (!Shift.Initialize(NativeInitial(Source,{ShiftEnemy}),Error)) return false;
    Shift.RequireNativeActionExecutors(true);
    auto ShiftDefinition=NativeStrike(Source); ShiftDefinition.TurnActionValueDelta=3;
    if (!Shift.RegisterNativeAbility(ShiftDefinition,Error)) return false;
    const auto ShiftBefore=Shift.GetLog().GetNextSequence();
    TestFalse(TEXT("Overflowing authored shift rolls back earlier damage"),
        Shift.ApplyResolvedAction(NativeAction(Source,ShiftEnemy.UnitEntityId),Error));
    TestEqual(TEXT("Shift failure preserves log"),Shift.GetLog().GetNextSequence(),ShiftBefore);
    TestEqual(TEXT("Shift failure preserves target deadline"),Shift.GetState().Units[1].NextActionValue,int64(MAX_int64-2));
    TestTrue(TEXT("Shift failure preserves HP"),Shift.GetState().Units[1].CurrentHp==ShiftEnemy.CurrentHp);

    auto Active=Enemy; Active.CurrentHp=FOGLargeNumber::FromInt64(100); Active.NextActionValue=MAX_int64-5;
    auto Reserve=NativeTestUnit(1,TEXT("test:clock.reserve"));
    Reserve.Presence=EOGCombatPresence::Reserve; Reserve.NextActionValue=MAX_int64-1;
    auto Fast=Source; Fast.DefaultActionDelay=1; Fast.NextActionValue=MAX_int64-10;
    auto Succession=NativeInitial(Fast,{Active,Reserve});
    Succession.CurrentActionValue=MAX_int64-10;
    Succession.Teams[1].Lanes.SetNum(1);
    Succession.Teams[1].Lanes[0].OrderedUnitIds.Add(Reserve.UnitEntityId);
    FOGTurnBattle Entry; if (!Entry.Initialize(Succession,Error)) { AddError(Error); return false; }
    Entry.RequireNativeActionExecutors(true);
    if (!Entry.RegisterNativeAbility(NativeStrike(Fast),Error)) return false;
    const auto EntryBefore=Entry.GetLog().GetNextSequence();
    TestFalse(TEXT("Unrepresentable successor deadline rejects the detached action"),
        Entry.ApplyResolvedAction(NativeAction(Fast,Active.UnitEntityId),Error));
    TestEqual(TEXT("Failed succession preserves journal"),Entry.GetLog().GetNextSequence(),EntryBefore);
    TestTrue(TEXT("Failed succession preserves active HP"),Entry.GetState().Units[1].CurrentHp==Active.CurrentHp);
    TestTrue(TEXT("Failed succession preserves reserve"),Entry.GetState().Units[2].Presence==EOGCombatPresence::Reserve);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGExactCombatAccumulationTest,
    "OfflineGame.Combat.Numeric.ExactHpAndContributionsBelowDisplayResolution",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGExactCombatAccumulationTest::RunTest(const FString&)
{
    auto Source=NativeTestUnit(0,TEXT("test:exact.source"));
    auto Target=NativeTestUnit(1,TEXT("test:exact.target"));
    Target.Stats.MaxHp=Target.CurrentHp=FOGLargeNumber(1,40);
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(NativeInitial(Source,{Target}),Error)) { AddError(Error); return false; }
    const auto One=FOGLargeNumber::FromInt64(1);
    const auto Skill=FOGContentId(TEXT("test:exact.damage"));
    for (int32 I=0;I<3;++I)
        if (!Battle.ApplyDamage(Source.UnitEntityId,Target.UnitEntityId,One,Skill,Error))
        { AddError(Error); return false; }
    FOGLargeNumber Lost,Decoded;
    const auto& Remaining=Battle.GetState().Units[1].CurrentHp;
    TestTrue(TEXT("Actual HP loss is retained below the display precision"),
        FOGLargeNumber::TrySubtract(Target.CurrentHp,Remaining,Lost) && Lost==FOGLargeNumber::FromInt64(3));
    TestTrue(TEXT("Exact HP round trips through its canonical decimal encoding"),
        FOGLargeNumber::TryParseExactString(Remaining.ToExactString(),Decoded) && Decoded==Remaining);
    TestTrue(TEXT("Restore one actual HP without losing the two remaining points"),
        Battle.ApplyHealing(Source.UnitEntityId,Target.UnitEntityId,One,Skill,Error));
    TestTrue(TEXT("Sub-display healing is authoritative"),
        FOGLargeNumber::TrySubtract(Target.CurrentHp,Battle.GetState().Units[1].CurrentHp,Lost) &&
        Lost==FOGLargeNumber::FromInt64(2));
    const auto Totals=Battle.GetLog().GetContribution(Source.UnitEntityId);
    TestTrue(TEXT("Damage and healing contributions retain exact committed values"),
        Totals.DirectDamage==FOGLargeNumber::FromInt64(3) && Totals.Healing==One);
    TArray<uint8> Checkpoint;
    if (!Battle.ExportNativeCheckpoint(Checkpoint,Error)) { AddError(Error); return false; }
    FOGTurnBattle Reopened;
    if (!Reopened.RestoreNativeCheckpoint(Checkpoint,{},Error)) { AddError(Error); return false; }
    TestTrue(TEXT("Checkpoint restores the exact HP remainder"),
        Reopened.GetState().Units[1].CurrentHp==Battle.GetState().Units[1].CurrentHp);
    TestTrue(TEXT("Checkpoint restores the exact contribution history"),
        Reopened.GetLog().GetContribution(Source.UnitEntityId).DirectDamage==Totals.DirectDamage &&
        Reopened.GetLog().GetContribution(Source.UnitEntityId).Healing==Totals.Healing);
    FOGLargeNumber Huge(1,MAX_int32),Gap;
    TestTrue(TEXT("Sparse borrow does not allocate the exponent gap"),
        FOGLargeNumber::TrySubtract(Huge,One,Gap) && Gap.HasExactAccumulation() &&
        FOGLargeNumber::TryAccumulate(Gap,One,Gap) && Gap==Huge);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNominalHealingSparseHeadroomTest,
    "OfflineGame.Combat.Numeric.CappedHealingUsesExactNominalHeadroom",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNominalHealingSparseHeadroomTest::RunTest(const FString&)
{
    auto Source=NativeTestUnit(0,TEXT("test:headroom.source"));
    auto Target=NativeTestUnit(1,TEXT("test:headroom.target"));
    FOGLargeNumber Heal,Expected,Uncapped;
    if (!FOGLargeNumber::TryParseExactString(TEXT("bd1;9223372036854775807:300000000"),Heal) ||
        !FOGLargeNumber::TryParseExactString(TEXT("bd1;9223372036854775807:400000000"),Target.Stats.MaxHp) ||
        !FOGLargeNumber::TryParseExactString(TEXT("bd1;9223372036854775807:100000000"),Expected)) return false;
    Target.CurrentHp=Heal;
    TestFalse(TEXT("The unclamped sum is outside exact sparse arithmetic"),FOGLargeNumber::TryAccumulate(Heal,Heal,Uncapped));
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(NativeInitial(Source,{Target}),Error) ||
        !Battle.ApplyHealing(Source.UnitEntityId,Target.UnitEntityId,Heal,FOGContentId(TEXT("test:headroom.heal")),Error))
    { AddError(Error); return false; }
    TestTrue(TEXT("Actual healing reaches exact MaxHP"),Battle.GetState().Units[1].CurrentHp==Target.Stats.MaxHp);
    TestTrue(TEXT("Credit reflects only actual restoration"),Battle.GetLog().GetContribution(Source.UnitEntityId).Healing==Expected);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGIntegerScaledHealthSparseEndpointTest,
    "OfflineGame.Combat.Numeric.ExactHpThresholdsAtSparseEndpoint",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGIntegerScaledHealthSparseEndpointTest::RunTest(const FString&)
{
    FOGLargeNumber Value,Product;
    if (!FOGLargeNumber::TryParseExactString(TEXT("bd1;9223372036854775807:300000000"),Value)) return false;
    TestFalse(TEXT("Materialized product is not an admitted persistent value"),
        FOGLargeNumber::TryMultiplyByInt64Exact(Value,100,Product));
    int32 Order=0;
    TestTrue(TEXT("Authored threshold is exactly ordered without storing either product"),
        FOGLargeNumber::TryCompareIntegerScaled(Value,100,Value,101,Order) && Order<0);
    TestTrue(TEXT("Signed equal thresholds remain equal"),
        FOGLargeNumber::TryCompareIntegerScaled(Value,MIN_int64,Value,MIN_int64,Order) && Order==0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeSingleTermExactHealTest,
    "OfflineGame.Combat.Numeric.NativeIdentityHealKeepsExactMissingHP",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeSingleTermExactHealTest::RunTest(const FString&)
{
    auto Source=NativeTestUnit(0,TEXT("test:identity_heal.source"));
    Source.SkillSet.ActiveSkills.Add(FOGContentId(TEXT("test:identity_heal.skill")));
    const auto Enemy=NativeTestUnit(1,TEXT("test:identity_heal.enemy"));
    if (!FOGLargeNumber::TryParseExactString(TEXT("bd1;9223372036854775807:400000000"),Source.Stats.MaxHp) ||
        !FOGLargeNumber::TryParseExactString(TEXT("bd1;9223372036854775807:300000000"),Source.CurrentHp))
        return false;
    auto Ability=NativeStrike(Source,EOGNativeAbilityTargets::Self);
    auto& Packet=Ability.Packets[0];
    Packet.DefenseReference=EOGNativeDefenseReference::Unspecified;
    Packet.Effect=EOGNativeAbilityEffect::Healing;
    Packet.Repeats=1;
    Packet.Scaling[0].Stat=EOGNativeScaleStat::TargetMissingNominalHp;
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(NativeInitial(Source,{Enemy}),Error) || !Battle.RegisterNativeAbility(Ability,Error) ||
        !Battle.ApplyResolvedAction(NativeAction(Source,Source.UnitEntityId),Error))
    { AddError(Error); return false; }
    return TestTrue(TEXT("100% of exact missing nominal HP reaches exact max"),
        Battle.GetState().Units[0].CurrentHp==Source.Stats.MaxHp);
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeRecipientConcurrencyTest,
    "OfflineGame.Combat.Exceptional.CrossRecipientEntryStateAndRollback",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativeRecipientConcurrencyTest::RunTest(const FString&)
{
    auto Source=NativeTestUnit(0,TEXT("test:concurrent.source"));
    Source.SkillSet.ActiveSkills={FOGContentId(TEXT("test:concurrent.skill"))};
    const auto First=NativeTestUnit(1,TEXT("test:concurrent.first"));
    const auto Second=NativeTestUnit(1,TEXT("test:concurrent.second"));
    auto Definition=NativeStrike(Source,EOGNativeAbilityTargets::AllEnemies);
    Definition.Packets.Reset();
    FOGCombatResourceSpecification Resource;
    Resource.ResourceId=FOGContentId(TEXT("test:concurrent.meter"));
    Resource.DisplayName=FText::FromString(TEXT("Test meter"));
    Resource.Maximum=10; Resource.OpeningValue=3;
    FOGNativeAbilityEffectOperation Op; Op.Operation=EOGNativeEffectOperation::ResourceConversion;
    Op.Id=Resource.ResourceId; Op.ResourceAmount=1;
    Op.DestinationResourceId=Resource.ResourceId; Op.bResourceDestinationIsSource=true;
    Op.bBeforePackets=true;
    FOGNativeConditionNode Predicate; Predicate.Kind=EOGNativeConditionKind::Resource;
    Predicate.Subject=EOGNativeConditionSubject::Source; Predicate.ContentId=Resource.ResourceId;
    Predicate.Comparison=EOGNativeConditionComparison::Equal; Predicate.IntegerAmount=3;
    Op.Condition.Nodes={Predicate};
    Definition.Effects={Op};
    FOGNativeCompositionNode Leaf; Leaf.OperationIndex=0;
    FOGNativeCompositionNode Block; Block.Kind=EOGNativeCompositionKind::ConcurrentRecipients; Block.Children={0};
    Definition.BeforeEffectProgram={Leaf,Block};
    auto Run=[&](EOGNativeCompositionKind Kind,int64 Maximum,bool ShouldApply,int64 ExpectedSource,int64 ExpectedSecond)
    {
        FString Error; FOGTurnBattle Battle;
        if (!Battle.Initialize(NativeInitial(Source,{First,Second}),Error)) { AddError(Error); return false; }
        Battle.RequireNativeActionExecutors(true); Resource.Maximum=Maximum;
        for (const auto& Id:TArray<FOGEntityId>{Source.UnitEntityId,First.UnitEntityId,Second.UnitEntityId})
            if (!Battle.ConfigureNativeResource(Id,Resource,Error)) { AddError(Error); return false; }
        auto Authored=Definition; Authored.BeforeEffectProgram.Last().Kind=Kind;
        if (!Battle.RegisterNativeAbility(Authored,Error)) { AddError(Error); return false; }
        TArray<uint8> Bytes;
        if (!Battle.ExportNativeCheckpoint(Bytes,Error)) { AddError(Error); return false; }
        FOGTurnBattle Restored;
        if (!Restored.RestoreNativeCheckpoint(Bytes,{},Error)) { AddError(Error); return false; }
        const auto Before=Restored.GetLog().GetNextSequence();
        const bool Applied=Restored.ApplyResolvedAction(NativeAction(Source,First.UnitEntityId),Error);
        TestEqual(TEXT("All admitted consequences settle or roll back"),Applied,ShouldApply);
        const auto Read=[&](const FOGEntityId& Id)
        { return Restored.GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Id;})->BattleResources[0].Value; };
        TestEqual(TEXT("Source gains the exact settled conversion"),Read(Source.UnitEntityId),ExpectedSource);
        // Authored roster order is irrelevant to the concurrent total. For
        // ordinary per-recipient concurrency just one of the two converts.
        TestEqual(TEXT("All target debits reflect the proper entry state"),Read(First.UnitEntityId)+Read(Second.UnitEntityId),ExpectedSecond);
        if (!ShouldApply)
            TestEqual(TEXT("Failed phase has no committed log"),Restored.GetLog().GetNextSequence(),Before);
        return true;
    };
    return Run(EOGNativeCompositionKind::Concurrent,10,true,4,5) &&
        Run(EOGNativeCompositionKind::ConcurrentRecipients,10,true,5,4) &&
        Run(EOGNativeCompositionKind::ConcurrentRecipients,4,false,3,6);
}
#endif
