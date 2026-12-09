#if WITH_DEV_AUTOMATION_TESTS
#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Combat/OGApprovedLuminousSourceKit.h"
#include "Combat/OGLuminousAlterV1Projection.h"
#include "Combat/OGTurnBattle.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/AutomationTest.h"

namespace
{
FOGTurnTeamState CommandTeam(int32 Index,const FOGEntityId& Unit)
{
    FOGTurnTeamState Team; Team.TeamIndex=Index;
    FOGTurnSuccessionLane Lane; Lane.LaneIndex=0; Lane.OrderedUnitIds.Add(Unit);
    Team.Lanes.Add(Lane); return Team;
}
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeBattleCommandModesTest,
    "OfflineGame.Combat.NativeCommands.AuthoredBranchesAndPreparation",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativeBattleCommandModesTest::RunTest(const FString& Parameters)
{
    FOGApprovedLuminousSourceKitView Base; FString Error;
    if (!TestTrue(TEXT("Verified Base source loads"),FOGApprovedLuminousSourceKit::LoadBaseV6(Base,Error))) return false;
    FOGCombatUnitState Source; Source.UnitEntityId=FOGEntityId::NewId();
    Source.IdentityId=Base.IdentityId; Source.SkillSet=Base.CoreSkills; Source.DefaultActionDelay=173;
    FOGNativeBattleCommandSet Set;
    if (!TestTrue(TEXT("Exact source kit exposes native commands"),FOGNativeBattleCommands::BuildFor(Source,Set,Error))) return false;
    TestEqual(TEXT("Base has three actives, covenant, three ultimate choices and Fantasm"),Set.Commands.Num(),8);
    const FOGEntityId Ally=FOGEntityId::NewId();
    const auto* Preparation=Set.Commands.FindByPredicate([](const FOGNativeBattleCommand& C){return C.Id==TEXT("revival_prepare");});
    if (!TestNotNull(TEXT("Day preparation is reachable"),Preparation)) return false;
    TestTrue(TEXT("Preparation ranking is provided by the native adapter"),Preparation->bPreparation);
    FOGNativeBattleCommand CaseVariant=*Preparation;
    CaseVariant.Branch=TEXT("DAY"); CaseVariant.Mode=TEXT("REVIVAL_PREPARE");
    FOGResolvedCombatAction Action; CaseVariant.BuildAction(Source,{Ally},Action);
    TSharedPtr<FJsonObject> Context;
    if (!TestTrue(TEXT("Command generates valid JSON"),FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Action.ResolutionJson),Context))) return false;
    TestEqual(TEXT("Prepared revival uses Day"),Context->GetStringField(TEXT("branch")),FString(TEXT("day")));
    TestEqual(TEXT("Exact preparation mode reaches existing executor"),Context->GetStringField(TEXT("mode")),FString(TEXT("revival_prepare")));
    TestTrue(TEXT("Preview does not mint a journal action identity"),!Action.ActionId.IsValid());
    TestEqual(TEXT("Actual source action delay is retained"),Action.ActionDelay,int64(173));
    const auto* Covenant=Set.Commands.FindByPredicate([](const FOGNativeBattleCommand& C){return C.Id==TEXT("covenant");});
    if (!TestNotNull(TEXT("Covenant is reachable"),Covenant)) return false;
    Covenant->BuildAction(Source,{Ally},Action);
    TestEqual(TEXT("Covenant uses the genuine A3 ID"),Action.SkillId,Base.CoreSkills.ActiveSkills[2]);
    TestTrue(TEXT("Covenant retains the selected living ally"),Action.TargetUnitIds.Num()==1 && Action.TargetUnitIds[0]==Ally);
    const auto* Field=Set.Commands.FindByPredicate([](const FOGNativeBattleCommand& C){return C.bFantasm;});
    if (!TestNotNull(TEXT("Genuine World Fantasm is reachable"),Field)) return false;
    Field->BuildAction(Source,{Ally},Action);
    TestEqual(TEXT("Fantasm uses its separate source ID"),Action.SkillId,Base.WorldFantasmId);
    TestTrue(TEXT("Field activation does not borrow a stale target"),Action.TargetUnitIds.Num()==1 && Action.TargetUnitIds[0]==Source.UnitEntityId);
    Source.SkillSet.PassiveSkills.Pop();
    TestFalse(TEXT("An incomplete kit cannot borrow these commands"),FOGNativeBattleCommands::BuildFor(Source,Set,Error));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeBattleAlterSelfTargetTest,
    "OfflineGame.Combat.NativeCommands.AlterSelfTargetAndBranch",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativeBattleAlterSelfTargetTest::RunTest(const FString& Parameters)
{
    FOGLuminousAlterV1Projection Kit; FString Error;
    if (!TestTrue(TEXT("Verified Alter source loads"),FOGLuminousAlterV1Projection::LoadApprovedV1(Kit,Error))) return false;
    FOGCombatUnitState Source; Source.UnitEntityId=FOGEntityId::NewId();
    Source.IdentityId=FOGContentId(TEXT("character:luminous_valentine.identity")); Source.SkillSet=Kit.Skills;
    FOGNativeBattleCommandSet Set;
    if (!TestTrue(TEXT("Exact Alter kit exposes native commands"),FOGNativeBattleCommands::BuildFor(Source,Set,Error))) return false;
    TestEqual(TEXT("Alter has three actives, two branches and Fantasm"),Set.Commands.Num(),6);
    const auto* Self=Set.Commands.FindByPredicate([](const FOGNativeBattleCommand& C){return C.Id==TEXT("active_3");});
    if (!TestNotNull(TEXT("Actual self skill exists"),Self)) return false;
    FOGResolvedCombatAction Action; Self->BuildAction(Source,{FOGEntityId::NewId()},Action);
    TestTrue(TEXT("Self skill cannot accidentally target the selected opponent"),
        Action.TargetUnitIds.Num()==1 && Action.TargetUnitIds[0]==Source.UnitEntityId);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeBattleReadinessTest,
    "OfflineGame.Combat.NativeCommands.ReadinessDoesNotConsumeTurnOrResources",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativeBattleReadinessTest::RunTest(const FString& Parameters)
{
    FOGApprovedLuminousSourceKitView Kit; FString Error;
    if (!FOGApprovedLuminousSourceKit::LoadBaseV6(Kit,Error)) { AddError(Error); return false; }
    FOGCombatUnitState Source; Source.UnitEntityId=FOGEntityId::NewId(); Source.IdentityId=Kit.IdentityId;
    Source.SkillSet=Kit.CoreSkills; Source.Stats=Kit.RankOneHeroStats; Source.CurrentHp=Source.Stats.MaxHp;
    Source.TeamIndex=0; Source.Presence=EOGCombatPresence::Active; Source.NextActionValue=0;
    FOGCombatUnitState Enemy; Enemy.UnitEntityId=FOGEntityId::NewId(); Enemy.IdentityId=FOGContentId(TEXT("test:commands.enemy"));
    Enemy.Stats.MaxHp=FOGLargeNumber::FromInt64(100000); Enemy.CurrentHp=Enemy.Stats.MaxHp;
    Enemy.TeamIndex=1; Enemy.Presence=EOGCombatPresence::Active; Enemy.NextActionValue=100;
    FOGTurnBattleState Initial; Initial.BattleId=FOGEntityId::NewId();
    Initial.Units={Source,Enemy}; Initial.Teams={CommandTeam(0,Source.UnitEntityId),CommandTeam(1,Enemy.UnitEntityId)};
    FOGTurnBattle Battle;
    if (!TestTrue(TEXT("Native battle initializes"),Battle.Initialize(Initial,Error))) return false;
    FOGNativeBattleCommandSet Set; if (!FOGNativeBattleCommands::BuildFor(Source,Set,Error)) return false;
    const auto* Basic=Set.Commands.FindByPredicate([](const FOGNativeBattleCommand& C){return C.Id==TEXT("active_1");});
    FOGResolvedCombatAction Proposal,Expanded; Basic->BuildAction(Source,{Enemy.UnitEntityId},Proposal);
    const int64 Sequence=Battle.GetLog().GetNextSequence(),Timeline=Battle.GetState().CurrentActionValue;
    int32 Reserve=0,Charge=0,Actions=0; Battle.ReadLuminousCommandResources(Source.UnitEntityId,Reserve,Charge,Actions);
    for (int32 I=0;I<3;++I) TestTrue(TEXT("Readiness accepts the legal next action"),Battle.ValidateResolvedAction(Proposal,Expanded,Error));
    int32 After=0,AfterCharge=0,AfterActions=0; Battle.ReadLuminousCommandResources(Source.UnitEntityId,After,AfterCharge,AfterActions);
    TestEqual(TEXT("Readiness does not append combat events"),Battle.GetLog().GetNextSequence(),Sequence);
    TestEqual(TEXT("Readiness does not advance timeline"),Battle.GetState().CurrentActionValue,Timeline);
    TestEqual(TEXT("Readiness does not spend Reserve"),After,Reserve);
    TestEqual(TEXT("Readiness does not advance owner actions"),AfterActions,Actions);
    Proposal.SourceUnitId=Enemy.UnitEntityId;
    TestFalse(TEXT("Readiness rejects out-of-turn commands"),Battle.ValidateResolvedAction(Proposal,Expanded,Error));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGRegisteredNativeBattleCommandProviderTest,
    "OfflineGame.Combat.NativeCommands.IndependentRegisteredProvider",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGRegisteredNativeBattleCommandProviderTest::RunTest(const FString& Parameters)
{
    const FOGContentId Identity(TEXT("test:independent.identity"));
    const FOGContentId Version(TEXT("test:independent.version"));
    const FOGContentId Skill(TEXT("test:independent.skill"));
    FOGCombatUnitState Source; Source.UnitEntityId=FOGEntityId::NewId();
    Source.IdentityId=Identity; Source.SkillSet.CurrentForm=Version;
    Source.SkillSet.ActiveSkills.Add(Skill);
    const auto Kit=Source.SkillSet;
    auto Provider=[Kit,Skill](const FOGCombatUnitState&,FOGNativeBattleCommandSet& Set,FString&)
    {
        Set.ApprovedSkills=Kit;
        FOGNativeBattleCommand Command; Command.Id=TEXT("independent"); Command.SkillId=Skill;
        Command.Label=TEXT("Independent native command"); Command.ActiveSlot=0; Set.Commands.Add(Command);
        return true;
    };
    if (!TestTrue(TEXT("Independent native provider registers"),FOGNativeBattleCommands::RegisterNativeProvider(Identity,Version,Provider)))
        return false;
    FString Error; FOGNativeBattleCommandSet Set;
    TestFalse(TEXT("Duplicate Version cannot replace its owner"),FOGNativeBattleCommands::RegisterNativeProvider(Identity,Version,Provider));
    TestTrue(TEXT("Independent kit exposes its registered command"),FOGNativeBattleCommands::BuildFor(Source,Set,Error));
    TestEqual(TEXT("One genuine provider command"),Set.Commands.Num(),1);
    FOGResolvedCombatAction Motion;
    if (!Set.Commands.IsEmpty())
    {
        Set.Commands[0].BuildAction(Source,{},Motion);
        const FName ExactFallback(TEXT("Combat.Independent.Unbranched"));
        TestEqual(TEXT("Unbranched authored source keeps its own motion"),
            FOGNativeBattleCommands::MotionForResolvedAction(Source,Motion,ExactFallback),ExactFallback);
        Motion.ResolutionJson=TEXT("{\"branch\":\"different\"}");
        TestTrue(TEXT("A different branch cannot borrow the unbranched motion"),
            FOGNativeBattleCommands::MotionForResolvedAction(Source,Motion,ExactFallback).IsNone());
        Motion.ResolutionJson=TEXT("{}");
        Motion.SourceUnitId=FOGEntityId::NewId();
        TestTrue(TEXT("A different participant cannot borrow this native motion"),
            FOGNativeBattleCommands::MotionForResolvedAction(Source,Motion,ExactFallback).IsNone());
    }
    Source.IdentityId=FOGContentId(TEXT("test:unrelated.identity"));
    TestFalse(TEXT("A different Identity cannot borrow a provider"),FOGNativeBattleCommands::BuildFor(Source,Set,Error));
    TestTrue(TEXT("Failed resolution exposes no commands"),Set.Commands.IsEmpty());
    TestFalse(TEXT("A different Identity cannot unregister the provider"),FOGNativeBattleCommands::UnregisterNativeProvider(Source.IdentityId,Version));
    Source.IdentityId=Identity; Source.SkillSet.ActiveSkills.Reset();
    TestFalse(TEXT("A partial kit cannot borrow provider commands"),FOGNativeBattleCommands::BuildFor(Source,Set,Error));
    TestTrue(TEXT("Provider can be unloaded"),FOGNativeBattleCommands::UnregisterNativeProvider(Identity,Version));
    Source.SkillSet=Kit;
    TestFalse(TEXT("Uninstalled provider cannot resolve absent declarative content"),FOGNativeBattleCommands::BuildFor(Source,Set,Error));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGIndependentNativeKitSourceTest,
    "OfflineGame.Characters.IndependentNativeKitSource",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGIndependentNativeKitSourceTest::RunTest(const FString& Parameters)
{
    const FOGContentId Identity(TEXT("test:kit.independent.identity"));
    const FOGContentId Version(TEXT("test:kit.independent.version"));
    FOGResolvedSkillSet Kit; Kit.CurrentForm=Version;
    Kit.ActiveSkills.Add(FOGContentId(TEXT("test:kit.independent.ability")));
    auto Provider=[Kit](FOGResolvedSkillSet& Out,FString&) { Out=Kit; return true; };
    if (!TestTrue(TEXT("Independent definition source registers"),
        UOGCharacterGameplayDefinition::RegisterNativeKitProvider(Identity,Version,Provider))) return false;
    FOGResolvedSkillSet Out; FString Error;
    TestTrue(TEXT("Exact installed kit resolves without unrelated content"),
        UOGCharacterGameplayDefinition::ResolveInstalledKit(Identity,Version,Out,Error));
    TestTrue(TEXT("Exact authored skill retained"),Out.ActiveSkills==Kit.ActiveSkills);
    TestFalse(TEXT("Unrelated Identity cannot acquire kit"),
        UOGCharacterGameplayDefinition::ResolveInstalledKit(FOGContentId(TEXT("test:kit.other.identity")),Version,Out,Error));
    TestTrue(TEXT("Failed resolution cannot leak skills"),Out.ActiveSkills.IsEmpty());
    TestTrue(TEXT("Native kit provider can be removed"),
        UOGCharacterGameplayDefinition::UnregisterNativeKitProvider(Identity,Version));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeCommandAuthorityRevalidationTest,
    "OfflineGame.Combat.NativeCommands.ExclusiveProviderRevalidatesAuthority",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativeCommandAuthorityRevalidationTest::RunTest(const FString& Parameters)
{
    const FOGContentId Identity(TEXT("test:command.revalidation.identity"));
    const FOGContentId Version(TEXT("test:command.revalidation.version"));
    const FOGContentId Skill(TEXT("test:command.revalidation.skill"));
    const FName AuthorityId(TEXT("test.command.revalidation"));
    FOGCombatUnitState Source; Source.UnitEntityId=FOGEntityId::NewId();
    Source.IdentityId=Identity; Source.SkillSet.CurrentForm=Version;
    Source.SkillSet.ActiveSkills.Add(Skill);
    const auto Kit=Source.SkillSet;
    bool bSourceAdmitted=true;
    FOGNativeCombatAuthority Authority; Authority.Id=AuthorityId;
    Authority.Bind=[](FOGTurnBattle&,IOGWorldStore&,const FOGEntityId&,FString&){return true;};
    if (!TestTrue(TEXT("Independent test authority registered"),FOGNativeCombatMechanisms::RegisterAuthority(MoveTemp(Authority))))
        return false;
    FOGNativeCombatMechanism M; M.Identity=Identity; M.Version=Version; M.AuthorityId=AuthorityId;
    M.ValidateKit=[&bSourceAdmitted,Kit](const FOGResolvedSkillSet& Actual,FString& Error)
    {
        if (!bSourceAdmitted) { Error=TEXT("Authored source is no longer admitted."); return false; }
        return FOGNativeCombatMechanisms::MatchesKit(Actual,Kit);
    };
    M.SupportsAction=[Skill](const FOGCombatUnitState&,const FOGContentId& Id,FString&){return Id==Skill;};
    M.Preflight=[](const FOGTurnBattle&,const FOGResolvedCombatAction&,const FOGCombatUnitState&,FString&){return true;};
    M.Execute=[](FOGTurnBattle&,const FOGResolvedCombatAction&,FOGCombatUnitState&,FString&){return false;};
    if (!TestTrue(TEXT("Exclusive mechanism registered"),FOGNativeCombatMechanisms::Register(MoveTemp(M))))
    {
        FOGNativeCombatMechanisms::UnregisterAuthority(AuthorityId); return false;
    }
    const bool bRegistered=FOGNativeBattleCommands::RegisterNativeProvider(Identity,Version,
        [Kit,Skill](const FOGCombatUnitState&,FOGNativeBattleCommandSet& Set,FString&)
        {
            Set.ApprovedSkills=Kit;
            FOGNativeBattleCommand C; C.Id=TEXT("cached"); C.SkillId=Skill; C.ActiveSlot=0;
            Set.Commands.Add(C); return true;
        });
    if (TestTrue(TEXT("Cached presentation provider registered"),bRegistered))
    {
        FOGNativeBattleCommandSet Set; FString Error;
        TestTrue(TEXT("Admitted mechanism exposes its command"),FOGNativeBattleCommands::BuildFor(Source,Set,Error));
        TestEqual(TEXT("One command is available"),Set.Commands.Num(),1);
        bSourceAdmitted=false;
        TestFalse(TEXT("Cached command data cannot bypass failed authority"),FOGNativeBattleCommands::BuildFor(Source,Set,Error));
        TestTrue(TEXT("Failure clears commands"),Set.Commands.IsEmpty());
        TestTrue(TEXT("Authority error retained"),Error.Contains(TEXT("no longer admitted")));
        bSourceAdmitted=true;
        TestTrue(TEXT("Restored authority exposes its command"),FOGNativeBattleCommands::BuildFor(Source,Set,Error));
        FOGNativeBattleCommands::UnregisterNativeProvider(Identity,Version);
    }
    FOGNativeCombatMechanisms::Unregister(Identity,Version);
    FOGNativeCombatMechanisms::UnregisterAuthority(AuthorityId);
    return bRegistered;
}
#endif
