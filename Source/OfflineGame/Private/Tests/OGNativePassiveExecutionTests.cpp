#if WITH_DEV_AUTOMATION_TESTS
#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Misc/ScopeExit.h"
#include "Combat/OGCombatActionJournal.h"
#include "Misc/AutomationTest.h"
#include "Misc/Crc.h"
#include "Serialization/MemoryWriter.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonReader.h"
namespace
{
FOGCombatUnitState PassiveUnit(int32 Team)
{
    FOGCombatUnitState U; U.UnitEntityId=FOGEntityId::NewId();
    U.IdentityId=FOGContentId(Team?TEXT("test:passive.enemy"):TEXT("test:passive.player"));
    U.SkillSet.CurrentForm=FOGContentId(TEXT("test:passive.version")); U.TeamIndex=Team;
    U.Presence=EOGCombatPresence::Active; U.Stats.MaxHp=FOGLargeNumber::FromInt64(1000);
    U.CurrentHp=U.Stats.MaxHp; U.Stats.Attack=FOGLargeNumber::FromInt64(100); U.Stats.HitBps=10000;
    U.DefaultActionDelay=100; U.NextActionValue=Team?10000:0; return U;
}
FOGTurnBattleState PassiveState(const FOGCombatUnitState& A,const FOGCombatUnitState& B)
{
    FOGTurnBattleState S; S.BattleId=FOGEntityId::NewId(); S.Units={A,B};
    for (const auto& U:S.Units)
    { FOGTurnTeamState T; T.TeamIndex=U.TeamIndex; FOGTurnSuccessionLane L; L.LaneIndex=0; L.OrderedUnitIds={U.UnitEntityId}; T.Lanes={L}; S.Teams.Add(T); }
    return S;
}
FOGNativeAbilityDefinition PassiveDamage(const FOGContentId& Id,int64 Amount)
{
    FOGNativeAbilityDefinition D; D.SkillId=Id; D.OriginalSourceReference=TEXT("native passive integration test fixture");
    D.bNoResourceCost=true; FOGNativeAbilityPacket P; P.FlatAmount=FOGLargeNumber::FromInt64(Amount);
    P.DefenseReference=EOGNativeDefenseReference::Attack; D.Packets={P}; return D;
}
FOGNativePassiveBinding Counter(const FOGCombatUnitState& Owner,const FOGContentId& Action)
{
    FOGNativePassiveBinding B; B.OwnerUnitId=Owner.UnitEntityId; auto& S=B.Specification;
    S.PassiveSkillId=Owner.SkillSet.PassiveSkills[0]; S.OriginalSourceReference=TEXT("native passive integration test fixture");
    FOGNativePassiveTrigger R; R.Trigger.TriggerId=FOGContentId(S.PassiveSkillId.Value+TEXT(".trigger"));
    R.Trigger.EventType=TEXT("OnDamageReceived"); R.Trigger.ActionIds={Action}; R.MaximumActivationsPerRoot=1;
    R.Target=EOGNativeReactionTarget::EventSource; R.Unavailable=EOGNativeReactionUnavailable::Skip;
    FOGConditionDefinition C; C.Predicate=TEXT("owner_is_target"); R.Trigger.Conditions={C}; S.Triggers={R}; return B;
}
FOGResolvedCombatAction Strike(const FOGCombatUnitState& A,const FOGCombatUnitState& B)
{
    FOGResolvedCombatAction R; R.ActionId=FOGEntityId::NewId(); R.SourceUnitId=A.UnitEntityId;
    R.TargetUnitIds={B.UnitEntityId}; R.SkillId=A.SkillSet.ActiveSkills[0]; R.ActionDelay=A.DefaultActionDelay; return R;
}
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativePassiveCheckpointBindingTest,
    "OfflineGame.Combat.Recovery.NativePassivesRequireTheirAdmittedTriggerBinding",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativePassiveCheckpointBindingTest::RunTest(const FString&)
{
    auto A=PassiveUnit(0),B=PassiveUnit(1); A.SkillSet.ActiveSkills={FOGContentId(TEXT("test:root.strike"))};
    B.SkillSet.PassiveSkills={FOGContentId(TEXT("test:enemy.counter"))};
    const FOGContentId Child(TEXT("test:enemy.counter_action")); FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(PassiveState(A,B),{}, {},{}, {},{Counter(B,Child)},Error) ||
        !Battle.RegisterNativeAbility(PassiveDamage(A.SkillSet.ActiveSkills[0],100),Error) ||
        !Battle.RegisterNativeAbility(PassiveDamage(Child,50),Error)) return false;
    TArray<uint8> Bytes;
    if (!Battle.ExportNativeCheckpoint(Bytes,Error)) return false;
    FOGTurnBattle Restored;
    if (!TestTrue(TEXT("Consistent passive and trigger restore together"),Restored.RestoreNativeCheckpoint(Bytes,{},Error))) return false;
    const auto Before=Restored.GetState().BattleId;

    // Change only the independently serialized queue binding. Keep the
    // envelope CRC consistent so validation must reach the authority check.
    constexpr char Marker[]="OnDamageReceived";
    constexpr int32 MarkerLength=sizeof(Marker)-1, EnvelopeSize=sizeof(int32)+sizeof(uint32);
    TArray<int32> Offsets;
    for (int32 I=EnvelopeSize;I<=Bytes.Num()-MarkerLength;++I)
        if (FMemory::Memcmp(Bytes.GetData()+I,Marker,MarkerLength)==0) Offsets.Add(I);
    if (!TestEqual(TEXT("Locate the admitted event and its queue binding"),Offsets.Num(),2)) return false;
    Bytes[Offsets.Last()+MarkerLength-1]='z';
    uint32 Crc=FCrc::MemCrc32(Bytes.GetData()+EnvelopeSize,Bytes.Num()-EnvelopeSize);
    FMemoryWriter Header(Bytes,true); Header.Seek(sizeof(int32)); Header<<Crc;
    TestFalse(TEXT("Reject a recovered binding with a different causal event"),
        Restored.RestoreNativeCheckpoint(Bytes,{},Error));
    TestTrue(TEXT("Rejected state does not replace the live battle"),Restored.GetState().BattleId==Before);
    TestTrue(TEXT("Original trigger remains executable"),Restored.ApplyResolvedAction(Strike(A,B),Error));
    TestTrue(TEXT("Original owned reaction still responds to damage"),
        Restored.GetState().Units[0].CurrentHp==FOGLargeNumber::FromInt64(950));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativePassiveCounterTest,
    "OfflineGame.Combat.Passives.CounterExecutesWithOwnedQueueProof",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativePassiveCounterTest::RunTest(const FString&)
{
    auto A=PassiveUnit(0),B=PassiveUnit(1); A.SkillSet.ActiveSkills={FOGContentId(TEXT("test:root.strike"))};
    B.SkillSet.PassiveSkills={FOGContentId(TEXT("test:enemy.counter"))};
    const FOGContentId Child(TEXT("test:enemy.counter_action")); FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(PassiveState(A,B),{}, {},{}, {},{Counter(B,Child)},Error)) return false;
    Battle.RequireNativeActionExecutors(true);
    if (!Battle.RegisterNativeAbility(PassiveDamage(A.SkillSet.ActiveSkills[0],100),Error) ||
        !Battle.RegisterNativeAbility(PassiveDamage(Child,50),Error)) return false;
    auto Forged=Strike(A,B); Forged.SourceUnitId=B.UnitEntityId; Forged.TargetUnitIds={A.UnitEntityId};
    Forged.SkillId=Child; Forged.InterruptPriority=999;
    TestFalse(TEXT("A command cannot forge permission to cast a passive action"),Battle.ApplyResolvedAction(Forged,Error));
    TestTrue(TEXT("Real root executes its automatic counter"),Battle.ApplyResolvedAction(Strike(A,B),Error));
    TestTrue(TEXT("Root applies actual enemy damage"),Battle.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(900));
    TestTrue(TEXT("Counter applies actual source damage"),Battle.GetState().Units[0].CurrentHp==FOGLargeNumber::FromInt64(950));
    TestEqual(TEXT("Counter does not spend its owner's ordinary turn"),Battle.GetState().Units[1].NextActionValue,int64(10000));
    TestEqual(TEXT("Counter has one accepted causal receipt"),Battle.GetLastNativeReactions().Num(),1);
    TestTrue(TEXT("Receipt is an executed reaction"),Battle.GetLastNativeReactions()[0].bExecuted);
    TestEqual(TEXT("Actual damaged subject remains attached"),Battle.GetLastNativeReactions()[0].EventTargetUnitId,B.UnitEntityId);
    // The same authored Skip rule distinguishes a missing physical capability
    // from a failed authority read. The latter is not a successful combat outcome.
    FOGTurnBattle Scoped;
    if (!Scoped.Initialize(PassiveState(A,B),{}, {},{}, {},{Counter(B,Child)},Error)) return false;
    Scoped.RequireNativeActionExecutors(true);
    int32 AuthorityMode=0;
    Scoped.BindSourceCapabilities([&](const FOGCombatUnitState&,const TArray<FName>&,bool& Allowed,FString& E)
    {
        Allowed=AuthorityMode==2;
        if (AuthorityMode==0) { E=TEXT("Canonical state cannot be read."); return false; }
        return true;
    });
    auto ScopedChild=PassiveDamage(Child,50);
    ScopedChild.RequiredSourceCapabilities={FName(TEXT("authored.counter"))};
    if (!Scoped.RegisterNativeAbility(PassiveDamage(A.SkillSet.ActiveSkills[0],100),Error) ||
        !Scoped.RegisterNativeAbility(ScopedChild,Error)) return false;
    const auto OriginalSequence=Scoped.GetLog().GetNextSequence();
    TestFalse(TEXT("Skip does not hide a canonical authority failure"),Scoped.ApplyResolvedAction(Strike(A,B),Error));
    TestEqual(TEXT("Authority error rolls back all root logs"),Scoped.GetLog().GetNextSequence(),OriginalSequence);
    TestTrue(TEXT("Authority error rolls back root damage"),Scoped.GetState().Units[1].CurrentHp==B.CurrentHp);
    AuthorityMode=1;
    if (!TestTrue(TEXT("Proven missing capability permits authored skip"),Scoped.ApplyResolvedAction(Strike(A,B),Error))) return false;
    TestTrue(TEXT("Skipped reaction leaves actual source health intact"),Scoped.GetState().Units[0].CurrentHp==A.CurrentHp);
    TestEqual(TEXT("One factual skipped reaction recorded"),Scoped.GetLastNativeReactions().Num(),1);
    if (Scoped.GetLastNativeReactions().Num()!=1) return false;
    TestFalse(TEXT("No child action was executed"),Scoped.GetLastNativeReactions()[0].bExecuted);
    AuthorityMode=2;
    if (!TestTrue(TEXT("Restored capability permits actual reaction"),Scoped.ApplyResolvedAction(Strike(A,B),Error))) return false;
    TestTrue(TEXT("Restored authority executes the child"),Scoped.GetState().Units[0].CurrentHp==FOGLargeNumber::FromInt64(950));

    // The actual defeat event may trigger one final authored technique
    // before succession/completion; an ordinary damage counter may not.
    auto DefeatPassive=Counter(B,Child);
    DefeatPassive.Specification.Triggers[0].Trigger.EventType=TEXT("OnDefeat");
    DefeatPassive.Specification.Triggers[0].Unavailable=EOGNativeReactionUnavailable::RejectRootAction;
    FOGTurnBattle Defeat;
    if (!Defeat.Initialize(PassiveState(A,B),{}, {},{}, {},{DefeatPassive},Error)) return false;
    Defeat.RequireNativeActionExecutors(true);
    if (!Defeat.RegisterNativeAbility(PassiveDamage(A.SkillSet.ActiveSkills[0],1000),Error) ||
        !Defeat.RegisterNativeAbility(PassiveDamage(Child,50),Error) ||
        !TestTrue(TEXT("Lethal root resolves its actual defeat passive"),Defeat.ApplyResolvedAction(Strike(A,B),Error))) return false;
    TestTrue(TEXT("Defeated body's final reaction executes before encounter completion"),
        Defeat.GetState().Units[0].CurrentHp==FOGLargeNumber::FromInt64(950) &&
        Defeat.GetState().Units[1].Presence==EOGCombatPresence::Defeated &&
        Defeat.GetLastNativeReactions().Num()==1 && Defeat.GetLastNativeReactions()[0].bExecuted);
    TestEqual(TEXT("Defeat reaction preserves the owner's ordinary timeline"),Defeat.GetState().Units[1].NextActionValue,B.NextActionValue);
    TestTrue(TEXT("Victory only resolves after defeat reaction"),Defeat.GetState().Status==EOGTurnBattleStatus::Completed);
    TestFalse(TEXT("No new command may reactivate a defeated body"),Defeat.ApplyResolvedAction(Forged,Error));

    FOGTurnBattle OrdinaryAfterDefeat;
    if (!OrdinaryAfterDefeat.Initialize(PassiveState(A,B),{}, {},{}, {},{Counter(B,Child)},Error)) return false;
    OrdinaryAfterDefeat.RequireNativeActionExecutors(true);
    if (!OrdinaryAfterDefeat.RegisterNativeAbility(PassiveDamage(A.SkillSet.ActiveSkills[0],1000),Error) ||
        !OrdinaryAfterDefeat.RegisterNativeAbility(PassiveDamage(Child,50),Error) ||
        !TestTrue(TEXT("Ordinary counter is skipped when owner was defeated"),OrdinaryAfterDefeat.ApplyResolvedAction(Strike(A,B),Error))) return false;
    TestTrue(TEXT("Ordinary counter cannot borrow defeat authority"),
        OrdinaryAfterDefeat.GetState().Units[0].CurrentHp==A.CurrentHp &&
        OrdinaryAfterDefeat.GetLastNativeReactions().Num()==1 && !OrdinaryAfterDefeat.GetLastNativeReactions()[0].bExecuted);

    // The same shared causal scheduler composes a specialized executor
    // without replacing its mechanics or accepting caller-selected interrupts.
    const FName MechanismAuthority(TEXT("test.passive.specialized"));
    FOGNativeCombatAuthority Auth; Auth.Id=MechanismAuthority;
    Auth.Bind=[](FOGTurnBattle&,IOGWorldStore&,const FOGEntityId&,FString&){return true;};
    if (!FOGNativeCombatMechanisms::RegisterAuthority(MoveTemp(Auth))) return false;
    ON_SCOPE_EXIT { FOGNativeCombatMechanisms::UnregisterAuthority(MechanismAuthority); };
    FOGNativeCombatMechanism Native; Native.Identity=B.IdentityId; Native.Version=B.SkillSet.CurrentForm; Native.AuthorityId=MechanismAuthority;
    Native.ValidateKit=[Kit=B.SkillSet](const FOGResolvedSkillSet& Actual,FString&){return FOGNativeCombatMechanisms::MatchesKit(Actual,Kit);};
    Native.ClaimsSkill=[Child](const FOGContentId& Id){return Id==Child;};
    Native.SupportsAction=[Child](const FOGCombatUnitState&,const FOGContentId& Id,FString&){return Id==Child;};
    Native.SupportsReaction=[Child](const FOGContentId& Id){return Id==Child;};
    int32 Mode=0;
    Native.PrepareReaction=[&Mode](const FOGTurnBattle&,const FOGQueuedTriggeredAction& Q,const FOGNativePassiveTrigger& R,
        FOGResolvedCombatAction& Action,FString& E)
    {
        if (Mode==0) { E=TEXT("Fixture canonical authority failed."); return EOGSpecializedReactionAdmission::AuthorityFailure; }
        if (Mode==1) return EOGSpecializedReactionAdmission::Unavailable;
        if (R.Target!=EOGNativeReactionTarget::EventSource) return EOGSpecializedReactionAdmission::AuthorityFailure;
        Action.TargetUnitIds={Q.EventSourceUnitId}; return EOGSpecializedReactionAdmission::Ready;
    };
    Native.Preflight=[](const FOGTurnBattle&,const FOGResolvedCombatAction& Action,const FOGCombatUnitState&,FString&)
    { return Action.InterruptPriority>0 && Action.TargetUnitIds.Num()==1; };
    Native.Execute=[](FOGTurnBattle& Runtime,const FOGResolvedCombatAction& Action,FOGCombatUnitState&,FString& E)
    { return Runtime.ApplyDamage(Action.SourceUnitId,Action.TargetUnitIds[0],FOGLargeNumber::FromInt64(50),Action.SkillId,E); };
    if (!FOGNativeCombatMechanisms::Register(MoveTemp(Native))) return false;
    ON_SCOPE_EXIT { FOGNativeCombatMechanisms::Unregister(B.IdentityId,B.SkillSet.CurrentForm); };
    auto Specialized=Counter(B,Child);
    Specialized.Specification.IdentityId=B.IdentityId; Specialized.Specification.VersionId=B.SkillSet.CurrentForm;
    Specialized.Specification.Triggers[0].SpecializedActionIds={Child};
    FOGTurnBattle Mixed;
    if (!Mixed.Initialize(PassiveState(A,B),{}, {},{}, {},{Specialized},Error)) return false;
    Mixed.RequireNativeActionExecutors(true);
    if (!Mixed.RegisterNativeAbility(PassiveDamage(A.SkillSet.ActiveSkills[0],100),Error) ||
        !Mixed.ResolveNativeOpeningReactions(Error)) return false;
    TestFalse(TEXT("Specialized reaction-only action cannot be forged"),Mixed.ApplyResolvedAction(Forged,Error));
    TestFalse(TEXT("Specialized authority failure rolls back root"),Mixed.ApplyResolvedAction(Strike(A,B),Error));
    TestTrue(TEXT("Failed specialized authority preserved both HP pools"),
        Mixed.GetState().Units[0].CurrentHp==A.CurrentHp && Mixed.GetState().Units[1].CurrentHp==B.CurrentHp);
    Mode=1;
    if (!TestTrue(TEXT("Authored unavailable specialized reaction may skip"),Mixed.ApplyResolvedAction(Strike(A,B),Error))) return false;
    TestTrue(TEXT("Unavailable child does not change source HP"),Mixed.GetState().Units[0].CurrentHp==A.CurrentHp);
    Mode=2;
    if (!TestTrue(TEXT("Admitted specialized child executes in the root transaction"),Mixed.ApplyResolvedAction(Strike(A,B),Error))) return false;
    TestTrue(TEXT("Specialized child uses actual registered damage"),
        Mixed.GetState().Units[0].CurrentHp==FOGLargeNumber::FromInt64(950));
    TestTrue(TEXT("Specialized reaction retains causal receipt and does not spend the owner's turn"),
        Mixed.GetLastNativeReactions().Num()==1 && Mixed.GetLastNativeReactions()[0].bExecuted &&
        Mixed.GetState().Units[1].NextActionValue==B.NextActionValue);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativePassiveChainTest,
    "OfflineGame.Combat.Passives.MutualCountersRespectAuthoredRootLimits",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativePassiveChainTest::RunTest(const FString&)
{
    auto A=PassiveUnit(0),B=PassiveUnit(1); A.SkillSet.ActiveSkills={FOGContentId(TEXT("test:root.strike"))};
    A.SkillSet.PassiveSkills={FOGContentId(TEXT("test:a.counter"))}; B.SkillSet.PassiveSkills={FOGContentId(TEXT("test:b.counter"))};
    const FOGContentId ChildA(TEXT("test:a.counter_action")),ChildB(TEXT("test:b.counter_action"));
    FOGTurnBattle Battle; FString Error;
    auto Left=Counter(A,ChildA),Right=Counter(B,ChildB);
    Left.Specification.Triggers[0].bAllowReactionOrigin=Right.Specification.Triggers[0].bAllowReactionOrigin=true;
    if (!Battle.Initialize(PassiveState(A,B),{}, {},{}, {},{Left,Right},Error)) return false;
    Battle.RequireNativeActionExecutors(true);
    if (!Battle.RegisterNativeAbility(PassiveDamage(A.SkillSet.ActiveSkills[0],100),Error) ||
        !Battle.RegisterNativeAbility(PassiveDamage(ChildA,30),Error) || !Battle.RegisterNativeAbility(PassiveDamage(ChildB,50),Error)) return false;
    TestTrue(TEXT("Mutual counter chain terminates and commits"),Battle.ApplyResolvedAction(Strike(A,B),Error));
    TestTrue(TEXT("Player receives the one allowed enemy counter"),Battle.GetState().Units[0].CurrentHp==FOGLargeNumber::FromInt64(950));
    TestTrue(TEXT("Enemy receives the root and one return counter"),Battle.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(870));
    TestEqual(TEXT("Accepted and capped outcomes remain factual"),Battle.GetLastNativeReactions().Num(),3);
    TestFalse(TEXT("Excess activation is recorded as skipped"),Battle.GetLastNativeReactions().Last().bExecuted);
    TestEqual(TEXT("Skip reason is the source-authored root limit"),Battle.GetLastNativeReactions().Last().Outcome,FString(TEXT("authored_root_activation_limit")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativePassiveRollbackTest,
    "OfflineGame.Combat.Passives.RequiredReactionFailureRollsBackEntireRoot",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativePassiveRollbackTest::RunTest(const FString&)
{
    auto A=PassiveUnit(0),B=PassiveUnit(1); A.SkillSet.ActiveSkills={FOGContentId(TEXT("test:root.strike"))};
    B.SkillSet.PassiveSkills={FOGContentId(TEXT("test:required.counter"))};
    const FOGContentId Child(TEXT("test:required.counter_action")); auto Passive=Counter(B,Child);
    Passive.Specification.Triggers[0].Unavailable=EOGNativeReactionUnavailable::RejectRootAction;
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(PassiveState(A,B),{}, {},{}, {},{Passive},Error)) return false;
    Battle.RequireNativeActionExecutors(true);
    FOGCombatResourceSpecification Meter; Meter.ResourceId=FOGContentId(TEXT("test:empty.meter"));
    Meter.DisplayName=FText::FromString(TEXT("Test meter")); Meter.Maximum=1; Meter.OpeningValue=0;
    if (!Battle.ConfigureNativeResource(B.UnitEntityId,Meter,Error)) return false;
    auto Ability=PassiveDamage(Child,50); Ability.bNoResourceCost=false;
    FOGNativeAbilityResourceAmount Cost; Cost.ResourceId=Meter.ResourceId; Cost.Amount=1; Ability.ResourceCosts={Cost};
    if (!Battle.RegisterNativeAbility(PassiveDamage(A.SkillSet.ActiveSkills[0],100),Error) ||
        !Battle.RegisterNativeAbility(Ability,Error)) return false;
    const auto Sequence=Battle.GetLog().GetNextSequence();
    TestFalse(TEXT("Required unaffordable reaction rejects the root"),Battle.ApplyResolvedAction(Strike(A,B),Error));
    TestTrue(TEXT("Enemy HP rolls back"),Battle.GetState().Units[1].CurrentHp==B.CurrentHp);
    TestTrue(TEXT("Source HP rolls back"),Battle.GetState().Units[0].CurrentHp==A.CurrentHp);
    TestEqual(TEXT("Root timeline rolls back"),Battle.GetState().Units[0].NextActionValue,A.NextActionValue);
    TestEqual(TEXT("Root and reaction log rolls back"),Battle.GetLog().GetNextSequence(),Sequence);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativePassiveOpeningTest,
    "OfflineGame.Combat.Passives.OpeningReactionUsesAdmittedResourcesAndJournal",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativePassiveOpeningTest::RunTest(const FString&)
{
    auto A=PassiveUnit(0),B=PassiveUnit(1); A.SkillSet.PassiveSkills={FOGContentId(TEXT("test:opening.passive"))};
    const FOGContentId Child(TEXT("test:opening.resource_action")); auto Passive=Counter(A,Child);
    auto& R=Passive.Specification.Triggers[0]; R.Trigger.EventType=TEXT("OnBattleStart"); R.Trigger.Conditions.Reset();
    R.Target=EOGNativeReactionTarget::Owner; R.Unavailable=EOGNativeReactionUnavailable::RejectRootAction;
    const auto Initial=PassiveState(A,B); FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(Initial,{}, {},{}, {},{Passive},Error)) return false;
    Battle.RequireNativeActionExecutors(true);
    FOGCombatResourceSpecification Meter; Meter.ResourceId=FOGContentId(TEXT("test:opening.meter"));
    Meter.DisplayName=FText::FromString(TEXT("Opening meter")); Meter.Maximum=10; Meter.OpeningValue=0;
    if (!Battle.ConfigureNativeResource(A.UnitEntityId,Meter,Error)) return false;
    auto Ability=PassiveDamage(Child,1); Ability.Packets.Reset(); Ability.Targets=EOGNativeAbilityTargets::Self;
    FOGNativeAbilityResourceAmount Gain; Gain.ResourceId=Meter.ResourceId; Gain.Amount=2; Ability.ResourceChanges={Gain};
    if (!Battle.RegisterNativeAbility(Ability,Error)) return false;
    TestTrue(TEXT("Opening reaction resolves after library admission"),Battle.ResolveNativeOpeningReactions(Error));
    TestEqual(TEXT("Opening resource gain is real"),Battle.GetState().Units[0].BattleResources[0].Value,int64(2));
    FOGWorldEvent Event; const auto Ruler=FOGEntityId::NewId();
    TestTrue(TEXT("Opening receipt includes real reaction and state"),FOGCombatActionJournal::BuildEncounterStartedEvent(
        Initial,Battle.GetState(),Battle.GetLastNativeReactions(),Ruler,10,Event,Error));
    TestTrue(TEXT("Opening has an independent valid causal receipt ID"),Event.EventId.IsValid() && Event.EventId!=Initial.BattleId);
    TestTrue(TEXT("Receipt records the actual resource result"),Event.PayloadJson.Contains(TEXT("value_exact")) && Event.PayloadJson.Contains(Child.ToString()));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeNoRecursiveProcsTest,
    "OfflineGame.Combat.Passives.DefaultDoesNotProcFromPassiveFollowups",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeNoRecursiveProcsTest::RunTest(const FString&)
{
    auto A=PassiveUnit(0),B=PassiveUnit(1); A.SkillSet.ActiveSkills={FOGContentId(TEXT("test:root.strike"))};
    A.SkillSet.PassiveSkills={FOGContentId(TEXT("test:a.counter"))}; B.SkillSet.PassiveSkills={FOGContentId(TEXT("test:b.counter"))};
    const FOGContentId ChildA(TEXT("test:a.counter_action")),ChildB(TEXT("test:b.counter_action"));
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(PassiveState(A,B),{}, {},{}, {},{Counter(A,ChildA),Counter(B,ChildB)},Error)) return false;
    Battle.RequireNativeActionExecutors(true);
    if (!Battle.RegisterNativeAbility(PassiveDamage(A.SkillSet.ActiveSkills[0],100),Error) ||
        !Battle.RegisterNativeAbility(PassiveDamage(ChildA,30),Error) || !Battle.RegisterNativeAbility(PassiveDamage(ChildB,50),Error) ||
        !Battle.ApplyResolvedAction(Strike(A,B),Error)) return false;
    TestTrue(TEXT("Root and first counter apply real damage"),Battle.GetState().Units[0].CurrentHp==FOGLargeNumber::FromInt64(950));
    TestTrue(TEXT("A passive hit cannot activate the opposing passive by default"),Battle.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(900));
    TestEqual(TEXT("Only the real first reaction is emitted"),Battle.GetLastNativeReactions().Num(),1); return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeOwnerBoundTest,
    "OfflineGame.Combat.Passives.OwnerBoundSurvivesOtherActorsAndResetsOnOwnerAction",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeOwnerBoundTest::RunTest(const FString&)
{
    auto A=PassiveUnit(0),B=PassiveUnit(1);
    A.SkillSet.ActiveSkills={FOGContentId(TEXT("test:root.strike"))};
    B.SkillSet.ActiveSkills={FOGContentId(TEXT("test:enemy.strike"))};
    B.SkillSet.PassiveSkills={FOGContentId(TEXT("test:enemy.counter"))}; B.NextActionValue=150;
    const FOGContentId Child(TEXT("test:enemy.counter_action")); auto Passive=Counter(B,Child);
    Passive.Specification.Triggers[0].MaximumActivationsPerOwnerAction=1;
    FOGTurnBattle Battle; FString Error;
    if (!Battle.Initialize(PassiveState(A,B),{}, {},{}, {},{Passive},Error)) return false;
    Battle.RequireNativeActionExecutors(true);
    if (!Battle.RegisterNativeAbility(PassiveDamage(A.SkillSet.ActiveSkills[0],100),Error) ||
        !Battle.RegisterNativeAbility(PassiveDamage(B.SkillSet.ActiveSkills[0],1),Error) ||
        !Battle.RegisterNativeAbility(PassiveDamage(Child,50),Error) ||
        !Battle.ApplyResolvedAction(Strike(A,B),Error) || !Battle.ApplyResolvedAction(Strike(A,B),Error)) return false;
    TestTrue(TEXT("Other actors' root actions do not reset this owner's bound"),
        Battle.GetState().Units[0].CurrentHp==FOGLargeNumber::FromInt64(950));
    if (!Battle.ApplyResolvedAction(Strike(B,A),Error) || !Battle.ApplyResolvedAction(Strike(A,B),Error)) return false;
    TestTrue(TEXT("The next real owner action renews the source-authored bound"),
        Battle.GetState().Units[0].CurrentHp==FOGLargeNumber::FromInt64(899));
    return true;
}
#endif
