#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGCombatActionJournal.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

struct FOGCombatSequenceBoundaryFixture
{
    static void SetCursors(FOGTurnBattle& Battle,int64 Log,int64 Triggers)
    {
        Battle.Log.NextSequence=Log;
        Battle.TriggerRuntime.NextQueueSequence=Triggers;
    }
    static void SetAbilityRevision(FOGTurnBattle& Battle,int64 Revision)
    { Battle.NativeAbilityRevision=Revision; }
    static void AppendDiagnosticTail(FOGTurnBattle& Battle,int32 Count)
    {
        for (int32 I=0;I<Count;++I)
        {
            FOGCombatLogEvent Entry; Entry.Type=EOGCombatLogEventType::ActionResolved;
            Battle.Log.Append(MoveTemp(Entry));
        }
    }
    static void SetBindings(FOGTurnBattle& Battle,TArray<FOGCombatTriggerBinding> Bindings)
    { Battle.TriggerRuntime.SetBindings(MoveTemp(Bindings)); }
    static int64 TriggerCursor(const FOGTurnBattle& Battle)
    { return Battle.TriggerRuntime.NextQueueSequence; }
    static int32 QueuedCount(const FOGTurnBattle& Battle)
    { return Battle.TriggerRuntime.QueuedActions.Num(); }
};

namespace
{
FOGContentId EffectTestId(const TCHAR* S) { return FOGContentId(FString(TEXT("test:effects."))+S); }
struct FEffectFixture
{
    FOGTurnBattle Battle;
    FOGEntityId A=FOGEntityId::NewId(),B=FOGEntityId::NewId();
    FString Error;
    bool Initialize(bool EnemyActs=false)
    {
        FOGCombatUnitState One,Two; One.UnitEntityId=A; Two.UnitEntityId=B;
        One.IdentityId=EffectTestId(TEXT("identity_a")); Two.IdentityId=EffectTestId(TEXT("identity_b"));
        One.SkillSet.CurrentForm=Two.SkillSet.CurrentForm=EffectTestId(TEXT("version"));
        for (const TCHAR* Skill:{TEXT("basic"),TEXT("effect"),TEXT("dispel")}) One.SkillSet.ActiveSkills.Add(EffectTestId(Skill));
        Two.SkillSet.ActiveSkills={EffectTestId(TEXT("basic"))};
        One.TeamIndex=0; Two.TeamIndex=1; One.Presence=Two.Presence=EOGCombatPresence::Active;
        One.Stats.MaxHp=Two.Stats.MaxHp=FOGLargeNumber::FromInt64(1000);
        One.CurrentHp=Two.CurrentHp=One.Stats.MaxHp;
        One.Stats.Attack=Two.Stats.Attack=FOGLargeNumber::FromInt64(100);
        One.Stats.Speed=Two.Stats.Speed=100; One.Stats.HitBps=Two.Stats.HitBps=10000;
        One.DefaultActionDelay=Two.DefaultActionDelay=100;
        Two.NextActionValue=EnemyActs?1:10000;
        FOGTurnBattleState State; State.BattleId=FOGEntityId::NewId(); State.Units={One,Two};
        for (const auto& Unit:State.Units)
        {
            FOGTurnTeamState Team; Team.TeamIndex=Unit.TeamIndex;
            FOGTurnSuccessionLane Lane; Lane.LaneIndex=0; Lane.OrderedUnitIds={Unit.UnitEntityId};
            Team.Lanes={Lane}; State.Teams.Add(Team);
        }
        if (!Battle.Initialize(State,Error)) return false;
        Battle.RequireNativeActionExecutors(true);
        FOGNativeAbilityDefinition Basic; Basic.SkillId=EffectTestId(TEXT("basic")); Basic.bNoResourceCost=true;
        Basic.OriginalSourceReference=TEXT("native shared-effect integration fixture");
        FOGNativeAbilityPacket Packet; Packet.DefenseReference=EOGNativeDefenseReference::Attack;
        FOGNativeAbilityScale Scale; Scale.Stat=EOGNativeScaleStat::Attack; Scale.MultiplierBps=10000;
        Packet.Scaling={Scale}; Basic.Packets={Packet};
        return Battle.RegisterNativeAbility(Basic,Error);
    }
    FOGNativeEffectDefinition Effect(EOGNativeEffectMechanic Mechanic,int64 Turns=2)
    {
        FOGNativeEffectDefinition D; D.Effect.EffectId=EffectTestId(TEXT("definition")); D.Effect.FamilyId=EffectTestId(TEXT("family"));
        D.Effect.MechanicKind=TEXT("test_native_effect"); D.Effect.RulePriority.SourceRuleId=EffectTestId(TEXT("rule"));
        D.Effect.Lifetime.Kind=EOGEffectLifetimeKind::Turns; D.Effect.Lifetime.Magnitude=Turns;
        D.OriginalSourceReference=TEXT("source-independent native effect fixture"); D.Mechanic=Mechanic;
        if (Mechanic==EOGNativeEffectMechanic::StatModifier)
        { FOGNativeEffectModifier Modifier; Modifier.Stat=EOGNativeEffectStat::Attack; Modifier.AdditiveMultiplierBps=10000; D.Modifiers={Modifier}; }
        else D.FlatMagnitude=FOGLargeNumber::FromInt64(25);
        return D;
    }
    bool Install(const FOGNativeEffectDefinition& D,bool Self=false,int32 Stacks=1)
    {
        if (!Battle.RegisterNativeEffect(D,Error)) return false;
        FOGNativeAbilityDefinition Ability; Ability.SkillId=EffectTestId(TEXT("effect")); Ability.bNoResourceCost=true;
        Ability.Targets=Self?EOGNativeAbilityTargets::Self:EOGNativeAbilityTargets::SingleEnemy;
        Ability.OriginalSourceReference=TEXT("native effect-only ability fixture");
        FOGNativeAbilityEffectOperation Op; Op.Id=D.Effect.EffectId; Op.Stacks=Stacks; Ability.Effects={Op};
        return Battle.RegisterNativeAbility(Ability,Error);
    }
    bool Act(const FOGEntityId& Source,const FOGEntityId& Target,const TCHAR* Skill)
    {
        FOGResolvedCombatAction Action; Action.ActionId=FOGEntityId::NewId(); Action.SourceUnitId=Source;
        Action.TargetUnitIds={Target}; Action.SkillId=EffectTestId(Skill); Action.ActionDelay=100;
        return Battle.ApplyResolvedAction(Action,Error);
    }
};
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeEffectModifierExpiryTest,
    "OfflineGame.Combat.SharedEffects.ModifiersExpireWithoutChangingBaseStats",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeEffectModifierExpiryTest::RunTest(const FString&)
{
    FEffectFixture F; if (!TestTrue(TEXT("Initialize"),F.Initialize())) return false;
    auto D=F.Effect(EOGNativeEffectMechanic::StatModifier); D.bBeneficial=true;
    if (!TestTrue(TEXT("Admit shared modifier and effect-only ability"),F.Install(D,true))) return false;
    if (!TestTrue(TEXT("Apply source-owned effect"),F.Act(F.A,F.A,TEXT("effect")))) return false;
    TestTrue(TEXT("Effective attack doubles"),F.Battle.GetNativeEffectiveStats(F.A).Attack==FOGLargeNumber::FromInt64(200));
    TestTrue(TEXT("Base stat stays unchanged"),F.Battle.GetState().Units[0].Stats.Attack==FOGLargeNumber::FromInt64(100));
    TestTrue(TEXT("Applying action did not consume duration"),F.Battle.GetState().Units[0].NativeEffects[0].RemainingActions==2);
    if (!TestTrue(TEXT("First beneficiary action"),F.Act(F.A,F.B,TEXT("basic")))) return false;
    if (!TestTrue(TEXT("Second beneficiary action"),F.Act(F.A,F.B,TEXT("basic")))) return false;
    TestFalse(TEXT("Expired instance removed"),F.Battle.HasNativeEffect(F.A,D.Effect.EffectId));
    if (!TestTrue(TEXT("Unmodified action"),F.Act(F.A,F.B,TEXT("basic")))) return false;
    TestTrue(TEXT("Actual damage uses modified then original stats"),F.Battle.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(500));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeEffectApplicationEvidenceTest,
    "OfflineGame.Combat.SharedEffects.ApplicationEvidenceKeepsOriginalCause",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeEffectApplicationEvidenceTest::RunTest(const FString&)
{
    FEffectFixture F; if (!F.Initialize()) return false;
    auto D=F.Effect(EOGNativeEffectMechanic::StatModifier,5);
    D.Stacking=EOGNativeEffectStacking::AddAndRefresh; D.bPerSource=false;
    D.bBeneficial=true; D.Effect.MaxStacks=3;
    if (!F.Install(D,true,2)) return false;
    FOGEntityId Instance;
    for (int32 I=0;I<3;++I)
    {
        FOGResolvedCombatAction Action;
        Action.ActionId=FOGEntityId::NewId(); Action.SourceUnitId=F.A;
        Action.TargetUnitIds={F.A}; Action.SkillId=EffectTestId(TEXT("effect")); Action.ActionDelay=100;
        const int64 First=F.Battle.GetLog().GetNextSequence();
        if (!F.Battle.ApplyResolvedAction(Action,F.Error)) return false;
        const auto* Applied=F.Battle.GetLog().GetEvents().FindByPredicate([First](const auto& Entry)
        { return Entry.Sequence>=First && Entry.Type==EOGCombatLogEventType::EffectApplied; });
        TSharedPtr<FJsonObject> Evidence;
        if (!Applied || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Applied->PayloadJson),Evidence) || !Evidence)
            return false;
        TestEqual(TEXT("Application evidence points to the immutable actual action"),
            Evidence->GetStringField(TEXT("application_action_id")),Action.ActionId.ToString());
        TestEqual(TEXT("Application preserves authored requested stack count"),
            Evidence->GetNumberField(TEXT("requested_stacks")),2.0);
        TestEqual(TEXT("Capped refresh does not claim to add requested stacks"),
            Evidence->GetNumberField(TEXT("net_stack_delta")),I==0?2.0:(I==1?1.0:0.0));
        TestEqual(TEXT("Effect operation index precedes its causal log payload"),
            Evidence->GetNumberField(TEXT("operation_index")),0.0);
        const auto Actual=F.Battle.GetState().Units[0].NativeEffects[0].InstanceId;
        if (I==0) Instance=Actual;
        TestTrue(TEXT("Recording provenance does not change merge identity"),Instance==Actual);
    }
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeEffectExactSpeedTimelineTest,
    "OfflineGame.Combat.SharedEffects.TurnTimelineUsesWideEffectiveSpeed",
    EAutomationTestFlags::ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGNativeEffectExactSpeedTimelineTest::RunTest(const FString&)
{
    FEffectFixture F; if (!F.Initialize()) return false;
    auto D=F.Effect(EOGNativeEffectMechanic::StatModifier,5); D.bBeneficial=true;
    D.Effect.MaxStacks=2;
    D.Modifiers[0].Stat=EOGNativeEffectStat::Speed;
    D.Modifiers[0].Flat=MAX_int32; D.Modifiers[0].AdditiveMultiplierBps=0;
    if (!F.Install(D,true,2) || !F.Act(F.A,F.A,TEXT("effect"))) return false;
    const auto Before=F.Battle.GetState().Units[0].NextActionValue;
    TestEqual(TEXT("Existing reflected speed is still its int32 projection"),
        F.Battle.GetNativeEffectiveStats(F.A).Speed,MAX_int32);

    FOGResolvedCombatAction Next; Next.ActionId=FOGEntityId::NewId(); Next.SourceUnitId=F.A;
    Next.TargetUnitIds={F.B}; Next.SkillId=EffectTestId(TEXT("basic"));
    Next.ActionDelay=9007199254740993LL;
    if (!F.Battle.ApplyResolvedAction(Next,F.Error)) return false;
    const auto Expected=Before+Next.ActionDelay*100/(2LL*MAX_int32+100);
    TestEqual(TEXT("Turn authoritative deadline uses the uncapped exact transient divisor"),
        F.Battle.GetState().Units[0].NextActionValue,Expected);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeEffectWideModifierTest,
    "OfflineGame.Combat.SharedEffects.StackedModifierDoesNotNarrowBeforeApplying",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeEffectWideModifierTest::RunTest(const FString&)
{
    FEffectFixture F; if (!F.Initialize()) return false;
    auto D=F.Effect(EOGNativeEffectMechanic::StatModifier); D.bBeneficial=true;
    D.Effect.MaxStacks=3000;
    D.Modifiers[0].AdditiveMultiplierBps=1000000;
    auto Speed=D.Modifiers[0]; Speed.Stat=EOGNativeEffectStat::Speed;
    D.Modifiers.Add(Speed);
    if (!F.Install(D,true,3000) || !F.Act(F.A,F.A,TEXT("effect"))) return false;
    const auto Stats=F.Battle.GetNativeEffectiveStats(F.A);
    TestTrue(TEXT("Magnitude uses the full admitted multiplier"),Stats.Attack==FOGLargeNumber::FromInt64(30000100));
    TestEqual(TEXT("Rate output fits even when its multiplier does not fit int32"),Stats.Speed,30000100);
    TestEqual(TEXT("Original speed remains unchanged"),F.Battle.GetState().Units[0].Stats.Speed,100);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeCombatRevisionBoundaryTest,
    "OfflineGame.Combat.Recovery.AbilityRevisionLastCommitRemainsReadable",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeCombatRevisionBoundaryTest::RunTest(const FString&)
{
    FEffectFixture F; if (!F.Initialize()) return false;
    auto D=F.Effect(EOGNativeEffectMechanic::StatModifier,5); D.bBeneficial=true;
    if (!F.Install(D,true)) return false;
    FOGCombatSequenceBoundaryFixture::SetAbilityRevision(F.Battle,MAX_int64-1);
    if (!TestTrue(TEXT("Last representable revision can commit an effect"),F.Act(F.A,F.A,TEXT("effect"))))
        return false;
    TestEqual(TEXT("Last revision is exact"),F.Battle.GetNativeAbilityRevision(),MAX_int64);
    TArray<uint8> Encoded;
    FOGTurnBattle Recovered;
    if (!TestTrue(TEXT("Last revision can round-trip through checkpoint"),
        F.Battle.ExportNativeCheckpoint(Encoded,F.Error) && Recovered.RestoreNativeCheckpoint(Encoded,{},F.Error)))
        return false;
    TestTrue(TEXT("Idempotent admission does not require the next revision"),Recovered.RegisterNativeEffect(D,F.Error));
    auto Other=D; Other.Effect.EffectId=EffectTestId(TEXT("other_definition"));
    TestFalse(TEXT("New definition cannot wrap exhausted revision"),Recovered.RegisterNativeEffect(Other,F.Error));
    const auto BeforeLog=Recovered.GetLog().GetNextSequence();
    const auto BeforeTimeline=Recovered.GetState().CurrentActionValue;
    FOGResolvedCombatAction Action;
    Action.ActionId=FOGEntityId::NewId(); Action.SourceUnitId=F.A;
    Action.TargetUnitIds={F.A}; Action.SkillId=EffectTestId(TEXT("effect")); Action.ActionDelay=100;
    TestFalse(TEXT("Effect refresh fails closed when no next revision exists"),Recovered.ApplyResolvedAction(Action,F.Error));
    TestEqual(TEXT("Rejected refresh publishes no log"),Recovered.GetLog().GetNextSequence(),BeforeLog);
    TestEqual(TEXT("Rejected refresh publishes no timing"),Recovered.GetState().CurrentActionValue,BeforeTimeline);
    TestEqual(TEXT("Rejected refresh preserves exact revision"),Recovered.GetNativeAbilityRevision(),MAX_int64);
    FOGCombatSequenceBoundaryFixture::SetAbilityRevision(Recovered,-1);
    TestFalse(TEXT("Negative ability revision cannot export"),Recovered.ExportNativeCheckpoint(Encoded,F.Error));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeEffectCheckpointInstanceBoundTest,
    "OfflineGame.Combat.SharedEffects.CheckpointCannotBypassLiveInstanceCapacity",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeEffectCheckpointInstanceBoundTest::RunTest(const FString&)
{
    FEffectFixture F; if (!F.Initialize()) return false;
    auto D=F.Effect(EOGNativeEffectMechanic::StatModifier); D.bBeneficial=true;
    if (!F.Install(D,true) || !F.Act(F.A,F.A,TEXT("effect"))) return false;
    // Simulate malformed persisted state without weakening live admission.
    auto& Effects=const_cast<FOGTurnBattleState&>(F.Battle.GetState()).Units[0].NativeEffects;
    auto Copy=Effects[0];
    while (Effects.Num()<4097)
    {
        Copy.InstanceId=FOGEntityId::NewId();
        Effects.Add(Copy);
    }
    TArray<uint8> Encoded;
    TestFalse(TEXT("Shared checkpoint validator rejects unreachable instance count"),F.Battle.ExportNativeCheckpoint(Encoded,F.Error));
    TestTrue(TEXT("No checkpoint bytes produced for invalid count"),Encoded.IsEmpty());
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeEffectCheckpointCauseTest,
    "OfflineGame.Combat.Recovery.ActiveEffectApplicationAuthority",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeEffectCheckpointCauseTest::RunTest(const FString&)
{
    FEffectFixture F; if (!F.Initialize()) return false;
    auto D=F.Effect(EOGNativeEffectMechanic::StatModifier,5); D.bBeneficial=true;
    if (!F.Install(D,true) || !F.Act(F.A,F.A,TEXT("effect"))) return false;
    FOGNativeAbilityDefinition Alternate;
    Alternate.SkillId=EffectTestId(TEXT("dispel")); Alternate.bNoResourceCost=true;
    Alternate.Targets=EOGNativeAbilityTargets::Self;
    Alternate.OriginalSourceReference=TEXT("both installed skills may apply this status");
    FOGNativeAbilityEffectOperation Op; Op.Id=D.Effect.EffectId; Alternate.Effects={Op};
    if (!F.Battle.RegisterNativeAbility(Alternate,F.Error)) return false;
    auto& Effect=const_cast<FOGTurnBattleState&>(F.Battle.GetState()).Units[0].NativeEffects[0];
    const auto Original=Effect;
    TArray<uint8> Bytes;
    Effect.SourceSkillId=EffectTestId(TEXT("basic"));
    TestFalse(TEXT("An admitted unrelated ability cannot become the saved source"),
        F.Battle.ExportNativeCheckpoint(Bytes,F.Error));
    Effect.SourceSkillId=Alternate.SkillId;
    TestFalse(TEXT("Another valid applying skill cannot overwrite the retained actual cause"),
        F.Battle.ExportNativeCheckpoint(Bytes,F.Error));
    Effect=Original;
    FOGCombatSequenceBoundaryFixture::AppendDiagnosticTail(F.Battle,2049);
    FOGTurnBattle Recovered;
    TestTrue(TEXT("A valid active effect outlives its trimmed diagnostic witness"),
        F.Battle.ExportNativeCheckpoint(Bytes,F.Error) && Recovered.RestoreNativeCheckpoint(Bytes,{},F.Error));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeEffectCheckpointClockAuthorityTest,
    "OfflineGame.Combat.SharedEffects.CheckpointRequiresExactClockAuthority",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeEffectCheckpointClockAuthorityTest::RunTest(const FString&)
{
    FEffectFixture F; if (!F.Initialize()) return false;
    auto D=F.Effect(EOGNativeEffectMechanic::StatModifier); D.bBeneficial=true;
    if (!F.Install(D,true) || !F.Act(F.A,F.A,TEXT("effect"))) return false;
    TArray<uint8> Encoded;
    if (!TestTrue(TEXT("Valid active Turn effect survives checkpoint"),F.Battle.ExportNativeCheckpoint(Encoded,F.Error))) return false;
    FOGTurnBattle Recovered;
    TestTrue(TEXT("Checkpoint restores the scheduled effect"),Recovered.RestoreNativeCheckpoint(Encoded,{},F.Error));
    auto& Effect=const_cast<FOGTurnBattleState&>(F.Battle.GetState()).Units[0].NativeEffects[0];
    const auto Original=Effect;
    Effect.ClockUnitId=F.B;
    TestFalse(TEXT("Wrong durable clock owner rejected"),F.Battle.ExportNativeCheckpoint(Encoded,F.Error));
    Effect=Original; Effect.RemainingActions=3;
    TestFalse(TEXT("Duration longer than the authored lifetime rejected"),F.Battle.ExportNativeCheckpoint(Encoded,F.Error));
    Effect=Original; Effect.NextWorldTickMilliseconds=1;
    TestFalse(TEXT("World tick in Turn mode rejected"),F.Battle.ExportNativeCheckpoint(Encoded,F.Error));
    Effect=Original; Effect.AppliedAtOwnerAction=MAX_int64;
    TestFalse(TEXT("Impossible future application index rejected"),F.Battle.ExportNativeCheckpoint(Encoded,F.Error));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeBarrierDepletionCausalityTest,
    "OfflineGame.Combat.SharedEffects.DepletionFollowsActualBarrierConsumption",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeBarrierDepletionCausalityTest::RunTest(const FString&)
{
    FEffectFixture F; if (!F.Initialize(true)) return false;
    FOGNativeAbilityDefinition Ability;
    Ability.SkillId=EffectTestId(TEXT("effect")); Ability.bNoResourceCost=true;
    Ability.Targets=EOGNativeAbilityTargets::Self;
    Ability.OriginalSourceReference=TEXT("authored causal barrier fixture");
    for (int32 Index=0;Index<3;++Index)
    {
        auto D=F.Effect(EOGNativeEffectMechanic::Barrier);
        D.bBeneficial=true;
        const FString Suffix=FString::Printf(TEXT("shield_%d"),Index);
        D.Effect.EffectId=EffectTestId(*Suffix);
        D.Effect.RulePriority.Authority=3-Index;
        if (!F.Battle.RegisterNativeEffect(D,F.Error)) return false;
        FOGNativeAbilityEffectOperation Op; Op.Id=D.Effect.EffectId; Ability.Effects.Add(Op);
    }
    if (!F.Battle.RegisterNativeAbility(Ability,F.Error) || !F.Act(F.A,F.A,TEXT("effect"))) return false;
    auto& Layers=const_cast<FOGTurnBattleState&>(F.Battle.GetState()).Units[0].NativeEffects;
    if (Layers.Num()!=3) return false;
    // The third instance pre-exists without capacity. It did not absorb this hit.
    Layers[2].BarrierRemaining=FOGLargeNumber();
    const int64 First=F.Battle.GetLog().GetNextSequence();
    if (!F.Act(F.B,F.A,TEXT("basic"))) return false;
    TArray<FString> Removed;
    for (const auto& Entry:F.Battle.GetLog().GetEvents())
        if (Entry.Sequence>=First && Entry.Type==EOGCombatLogEventType::EffectRemoved &&
            Entry.PayloadJson.Contains(TEXT("depleted"))) Removed.Add(Entry.PayloadJson);
    TestTrue(TEXT("Only touched barriers deplete, in authored absorption order"),
        Removed.Num()==2 && Removed[0].Contains(TEXT("test:effects.shield_0")) &&
        Removed[1].Contains(TEXT("test:effects.shield_1")));
    TestTrue(TEXT("An unrelated empty barrier does not emit a depletion"),
        F.Battle.HasNativeEffect(F.A,EffectTestId(TEXT("shield_2"))));
    TestTrue(TEXT("HP loss still excludes the exact amount absorbed"),
        F.Battle.GetState().Units[0].CurrentHp==FOGLargeNumber::FromInt64(950));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeEffectBarrierTest,
    "OfflineGame.Combat.SharedEffects.BarriersAbsorbActualDamageAndReleaseTheirSlot",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeEffectBarrierTest::RunTest(const FString&)
{
    FEffectFixture F; if (!F.Initialize(true)) return false;
    auto D=F.Effect(EOGNativeEffectMechanic::Barrier); D.bBeneficial=true; D.FlatMagnitude=FOGLargeNumber::FromInt64(30);
    if (!F.Install(D,true) || !F.Act(F.A,F.A,TEXT("effect")) || !F.Act(F.B,F.A,TEXT("basic"))) return false;
    TestTrue(TEXT("Barrier absorbs 30 of 100"),F.Battle.GetState().Units[0].CurrentHp==FOGLargeNumber::FromInt64(930));
    TestTrue(TEXT("Effective HP damage excludes absorbed damage"),F.Battle.GetLastEffectiveHpDamage(F.A)==FOGLargeNumber::FromInt64(70));
    TestFalse(TEXT("Depleted barrier removes concrete instance"),F.Battle.HasNativeEffect(F.A,D.Effect.EffectId));
    for (const auto Kind:{EOGNativeEffectMechanic::OverflowHp,EOGNativeEffectMechanic::OverhealBarrier})
    {
        FEffectFixture X;
        if (!X.Initialize(true)) return false;
        auto Exception=X.Effect(Kind); Exception.bBeneficial=true;
        Exception.FlatMagnitude=FOGLargeNumber::FromInt64(30);
        FOGNativeAbilityDefinition Heal; Heal.SkillId=EffectTestId(TEXT("effect")); Heal.bNoResourceCost=true;
        Heal.Targets=EOGNativeAbilityTargets::Self; Heal.OriginalSourceReference=TEXT("authored exceptional HP fixture");
        FOGNativeAbilityEffectOperation Apply; Apply.Id=Exception.Effect.EffectId; Apply.bBeforePackets=true; Heal.Effects={Apply};
        FOGNativeAbilityPacket Packet; Packet.Effect=EOGNativeAbilityEffect::Healing;
        Packet.FlatAmount=FOGLargeNumber::FromInt64(50); Heal.Packets={Packet};
        if (!X.Battle.RegisterNativeEffect(Exception,X.Error) || !X.Battle.RegisterNativeAbility(Heal,X.Error) ||
            !X.Act(X.A,X.A,TEXT("effect"))) return false;
        const auto& Before=X.Battle.GetState().Units[0];
        TestTrue(TEXT("Ordinary maximum remains nominal while exception receives only 30 of excess"),
            Before.CurrentHp==FOGLargeNumber::FromInt64(1000) && Before.Stats.MaxHp==Before.CurrentHp &&
            Before.NativeEffects.Num()==1 && Before.NativeEffects[0].BarrierRemaining==FOGLargeNumber::FromInt64(30));
        if (!X.Act(X.B,X.A,TEXT("basic"))) return false;
        const auto& After=X.Battle.GetState().Units[0];
        TestTrue(TEXT("Exceptional layer is consumed before nominal HP"),After.CurrentHp==FOGLargeNumber::FromInt64(930));
        TestTrue(TEXT("Overflow is actual HP loss, while overheal barrier is not"),
            X.Battle.GetLastEffectiveHpDamage(X.A)==FOGLargeNumber::FromInt64(Kind==EOGNativeEffectMechanic::OverflowHp?100:70));
        TestTrue(TEXT("Depleted exceptional rule remains available only through its authored lifetime"),
            After.NativeEffects.Num()==1 && After.NativeEffects[0].BarrierRemaining.IsZero());
    }
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativePeriodicEffectTest,
    "OfflineGame.Combat.SharedEffects.PeriodicDamageTicksOnItsDeclaredClock",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativePeriodicEffectTest::RunTest(const FString&)
{
    FEffectFixture F; if (!F.Initialize(true)) return false;
    auto D=F.Effect(EOGNativeEffectMechanic::PeriodicDamage,1);
    if (!F.Install(D) || !F.Act(F.A,F.B,TEXT("effect"))) return false;
    TestTrue(TEXT("Application does not invent an initial tick"),F.Battle.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(1000));
    if (!F.Act(F.B,F.A,TEXT("basic"))) return false;
    TestTrue(TEXT("Actual periodic HP loss"),F.Battle.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(975));
    TestFalse(TEXT("Final tick expires effect"),F.Battle.HasNativeEffect(F.B,D.Effect.EffectId));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeEffectDispelAndReceiptTest,
    "OfflineGame.Combat.SharedEffects.DispelRespectsPriorityAndReceiptsIncludeStatusOnlyChanges",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeEffectDispelAndReceiptTest::RunTest(const FString&)
{
    FEffectFixture F; if (!F.Initialize()) return false;
    auto D=F.Effect(EOGNativeEffectMechanic::StatModifier); D.Effect.RulePriority.Authority=2;
    if (!F.Install(D)) return false;
    FOGNativeAbilityDefinition Dispel; Dispel.SkillId=EffectTestId(TEXT("dispel")); Dispel.bNoResourceCost=true;
    Dispel.OriginalSourceReference=TEXT("native priority-qualified dispel fixture");
    FOGNativeAbilityEffectOperation Op; Op.Operation=EOGNativeEffectOperation::DispelFamily; Op.Id=D.Effect.FamilyId;
    Op.RemovalPriority.SourceRuleId=EffectTestId(TEXT("remover")); Op.RemovalPriority.Authority=1;
    Dispel.Effects={Op}; if (!F.Battle.RegisterNativeAbility(Dispel,F.Error)) return false;
    const auto Before=F.Battle.GetState();
    FOGResolvedCombatAction Action; Action.ActionId=FOGEntityId::NewId(); Action.SourceUnitId=F.A;
    Action.SkillId=EffectTestId(TEXT("effect")); Action.TargetUnitIds={F.B}; Action.ActionDelay=100;
    if (!F.Battle.ApplyResolvedAction(Action,F.Error)) return false;
    FOGWorldEvent Receipt;
    if (!TestTrue(TEXT("Status-only action has a durable receipt"),FOGCombatActionJournal::BuildResolvedActionEvent(
        Before,F.Battle.GetState(),Action,FOGEntityId::NewId(),0,Receipt,F.Error))) return false;
    TestTrue(TEXT("Receipt retains exact effect provenance"),Receipt.PayloadJson.Contains(TEXT("effects_after")) && Receipt.PayloadJson.Contains(D.Effect.EffectId.ToString()));
    if (!F.Act(F.A,F.B,TEXT("dispel"))) return false;
    TestTrue(TEXT("Lower authority cannot erase effect"),F.Battle.HasNativeEffect(F.B,D.Effect.EffectId));
    D.Effect.RulePriority.Authority=0;
    TestFalse(TEXT("An admitted effect cannot change to weaken dispel protection"),F.Battle.RegisterNativeEffect(D,F.Error));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGNativeEffectDispelChanceTest,
    "OfflineGame.Combat.SharedEffects.DispelHonorsAuthoredApplicationChance",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGNativeEffectDispelChanceTest::RunTest(const FString&)
{
    for (const auto Operation:{EOGNativeEffectOperation::DispelEffect,EOGNativeEffectOperation::DispelFamily})
    {
        for (const int32 Chance:{0,10000})
        {
            FEffectFixture F; if (!F.Initialize()) return false;
            const auto Definition=F.Effect(EOGNativeEffectMechanic::StatModifier);
            if (!F.Install(Definition) || !F.Act(F.A,F.B,TEXT("effect"))) return false;
            FOGNativeAbilityDefinition Dispel; Dispel.SkillId=EffectTestId(TEXT("dispel")); Dispel.bNoResourceCost=true;
            Dispel.OriginalSourceReference=TEXT("native authored dispel chance fixture");
            FOGNativeAbilityEffectOperation Op; Op.Operation=Operation;
            Op.Id=Operation==EOGNativeEffectOperation::DispelEffect?Definition.Effect.EffectId:Definition.Effect.FamilyId;
            Op.RemovalPriority.SourceRuleId=EffectTestId(TEXT("remover")); Op.RemovalPriority.Authority=1;
            Op.ApplicationChanceBps=Chance; Dispel.Effects={Op};
            if (!F.Battle.RegisterNativeAbility(Dispel,F.Error) || !F.Act(F.A,F.B,TEXT("dispel"))) return false;
            TestEqual(TEXT("An admitted source-defined probability controls the eligible dispel"),
                F.Battle.HasNativeEffect(F.B,Definition.Effect.EffectId),Chance==0);
        }
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGCombatSequenceMutationTest,
    "OfflineGame.Combat.Recovery.SequenceExhaustionRollsBackBattleMutations",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGCombatSequenceMutationTest::RunTest(const FString&)
{
    FEffectFixture F; if (!F.Initialize()) return false;
    const auto Amount=FOGLargeNumber::FromInt64(10);
    const auto Action=EffectTestId(TEXT("basic"));
    FOGCombatSequenceBoundaryFixture::SetCursors(F.Battle,MAX_int64-1,0);
    TestFalse(TEXT("Insufficient journal ordinals reject the entire Turn root"),F.Act(F.A,F.B,TEXT("basic")));
    TestTrue(TEXT("Turn failure leaves exact HP"),F.Battle.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(1000));
    TestEqual(TEXT("Turn failure leaves the last available journal cursor"),F.Battle.GetLog().GetNextSequence(),int64(MAX_int64-1));
    if (!TestTrue(TEXT("One affordable damage receipt can still commit"),
        F.Battle.ApplyDamage(F.A,F.B,Amount,Action,F.Error))) return false;
    TestEqual(TEXT("Final journalable ordinal has a valid checkpoint cursor"),F.Battle.GetLog().GetNextSequence(),int64(MAX_int64));
    TArray<uint8> Bytes;
    if (!TestTrue(TEXT("Endpoint checkpoint is valid"),F.Battle.ExportNativeCheckpoint(Bytes,F.Error))) return false;
    FOGTurnBattle Recovered;
    if (!TestTrue(TEXT("Endpoint checkpoint restores without rollover"),Recovered.RestoreNativeCheckpoint(Bytes,{},F.Error))) return false;
    TestFalse(TEXT("Direct healing cannot change HP without its receipt"),Recovered.ApplyHealing(F.A,F.B,Amount,Action,F.Error));
    TestFalse(TEXT("Direct damage cannot change HP without its receipt"),Recovered.ApplyDamage(F.A,F.B,Amount,Action,F.Error));
    TestFalse(TEXT("Direct presence cannot change without its receipt"),Recovered.ChangePresence(F.B,EOGCombatPresence::Reserve,F.Error));
    TestTrue(TEXT("Exact HP unchanged on direct rejections"),Recovered.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(990));
    TestTrue(TEXT("Presence unchanged on direct rejection"),Recovered.GetState().Units[1].Presence==EOGCombatPresence::Active);
    TestEqual(TEXT("Endpoint never wraps"),Recovered.GetLog().GetNextSequence(),int64(MAX_int64));

    FEffectFixture Pending; if (!Pending.Initialize()) return false;
    FOGCombatSequenceBoundaryFixture::SetCursors(Pending.Battle,10,MAX_int64-1);
    FOGCombatTriggerBinding Binding; Binding.OwnerUnitId=Pending.B;
    Binding.Trigger.TriggerId=EffectTestId(TEXT("boundary_trigger")); Binding.Trigger.EventType=TEXT("OnDamageReceived");
    Binding.Trigger.ActionIds={EffectTestId(TEXT("reaction_a")),EffectTestId(TEXT("reaction_b"))};
    FOGCombatSequenceBoundaryFixture::SetBindings(Pending.Battle,{Binding});
    TestFalse(TEXT("An unjournalable causal queue rolls back direct damage"),
        Pending.Battle.ApplyDamage(Pending.A,Pending.B,Amount,Action,Pending.Error));
    TestTrue(TEXT("Failed queue reservation does not publish HP or journal"),
        Pending.Battle.GetState().Units[1].CurrentHp==FOGLargeNumber::FromInt64(1000) && Pending.Battle.GetLog().GetNextSequence()==10);
    TestEqual(TEXT("Failed queue does not consume any ordinal"),
        FOGCombatSequenceBoundaryFixture::TriggerCursor(Pending.Battle),int64(MAX_int64-1));
    TestEqual(TEXT("Failed queue does not expose a partial batch"),FOGCombatSequenceBoundaryFixture::QueuedCount(Pending.Battle),0);
    Binding.Trigger.ActionIds.SetNum(1);
    FOGCombatSequenceBoundaryFixture::SetBindings(Pending.Battle,{Binding});
    TestTrue(TEXT("A subsequent event can still consume the available exact ordinal"),
        Pending.Battle.ApplyDamage(Pending.A,Pending.B,Amount,Action,Pending.Error));
    TestEqual(TEXT("Queue cursor reaches but does not wrap at the endpoint"),
        FOGCombatSequenceBoundaryFixture::TriggerCursor(Pending.Battle),int64(MAX_int64));
    TestEqual(TEXT("Exactly one successful causal trigger remains queued"),FOGCombatSequenceBoundaryFixture::QueuedCount(Pending.Battle),1);
    return true;
}

#endif
