#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGTurnBattle.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
struct FRegisteredNativeCommandProvider
{
    FOGContentId Identity;
    FOGNativeBattleCommandProvider Build;
};

TMap<FOGContentId,FRegisteredNativeCommandProvider>& NativeProviders()
{
    static TMap<FOGContentId,FRegisteredNativeCommandProvider> Providers;
    return Providers;
}

bool SameKit(const FOGResolvedSkillSet& A,const FOGResolvedSkillSet& B)
{
    return FOGNativeCombatMechanisms::MatchesKit(A,B);
}
bool AppendSharedCommands(const FOGCombatUnitState& Source,FOGNativeBattleCommandSet& Out,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    TArray<FOGContentId> Skills=Source.SkillSet.ActiveSkills;
    Skills.Append(Source.SkillSet.GetUltimateSkills());
    for (int32 Index=0;Index<Skills.Num();++Index)
    {
        if (FOGNativeCombatMechanisms::FindForSkill(Source,Skills[Index])) continue;
        const auto* Ability=Library?Cast<UOGNativeCombatAbility>(Library->Resolve(TEXT("ability"),Skills[Index])):nullptr;
        if (!Ability || !Ability->ValidateInstalled(Error) ||
            !Ability->Definition.MatchesSource(Source.IdentityId,Source.SkillSet.CurrentForm))
        { if (Error.IsEmpty()) Error=TEXT("A kit command has no compatible registered skill definition."); return false; }
        FOGNativeBattleCommand C; C.Id=FName(*Skills[Index].ToString()); C.SkillId=Skills[Index];
        if (Out.Commands.ContainsByPredicate([&](const auto& Existing){return Existing.Id==C.Id;}))
        { Error=TEXT("Native and shared command identities collide."); return false; }
        C.Label=Ability->DisplayName.IsEmpty()?Skills[Index].ToString():Ability->DisplayName.ToString();
        C.Hint=Ability->Description.ToString(); C.AuthoredMotion=Ability->Definition.MotionSemantic;
        C.bSelfTarget=Ability->Definition.Targets==EOGNativeAbilityTargets::Self;
        C.ActiveSlot=Index<Source.SkillSet.ActiveSkills.Num()?Index:INDEX_NONE;
        Out.Commands.Add(MoveTemp(C));
    }
    return true;
}
}
void FOGNativeBattleCommand::BuildAction(const FOGCombatUnitState& Source,
    const TArray<FOGEntityId>& Selected,FOGResolvedCombatAction& Out) const
{
    Out=FOGResolvedCombatAction();
    Out.SourceUnitId=Source.UnitEntityId; Out.SkillId=SkillId;
    Out.ActionDelay=FMath::Max<int64>(1,Source.DefaultActionDelay);
    Out.TargetUnitIds=bSelfTarget?TArray<FOGEntityId>{Source.UnitEntityId}:Selected;
    auto Context=MakeShared<FJsonObject>();
    if (!Branch.IsNone()) Context->SetStringField(TEXT("branch"),Branch.ToString().ToLower());
    if (!Mode.IsNone()) Context->SetStringField(TEXT("mode"),Mode.ToString().ToLower());
    Out.ResolutionJson.Reset();
    FJsonSerializer::Serialize(Context,TJsonWriterFactory<>::Create(&Out.ResolutionJson));
}
FName FOGNativeBattleCommand::MotionSemantic() const
{
    if (!AuthoredMotion.IsNone()) return AuthoredMotion;
    FString Key=bFantasm?TEXT("Combat.Fantasm."):ActiveSlot==INDEX_NONE?TEXT("Combat.Ultimate."):TEXT("Combat.Skill.");
    Key+=SkillId.ToString();
    if (!Branch.IsNone()) Key+=TEXT(".")+Branch.ToString().ToLower();
    if (!Mode.IsNone()) Key+=TEXT(".")+Mode.ToString().ToLower();
    return FName(*Key);
}
FName FOGNativeBattleCommands::MotionForResolvedAction(
    const FOGCombatUnitState& Source,const FOGResolvedCombatAction& Action,
    FName UnbranchedFallback)
{
    if (Source.UnitEntityId!=Action.SourceUnitId || !Action.SkillId.IsValid())
        return NAME_None;
    TSharedPtr<FJsonObject> Context;
    // Older genuine unbranched native actions legitimately carry no extra
    // branch/mode JSON. Preserve their exact installed skill mapping, while
    // refusing malformed nonempty context and never borrowing other variants.
    if (!Action.ResolutionJson.IsEmpty() &&
        (!FJsonSerializer::Deserialize(
            TJsonReaderFactory<>::Create(Action.ResolutionJson),Context) || !Context))
        return NAME_None;
    FString Branch,Mode;
    if (Context)
    {
        Context->TryGetStringField(TEXT("branch"),Branch);
        Context->TryGetStringField(TEXT("mode"),Mode);
    }
    const FName ExactBranch(*Branch),ExactMode(*Mode);
    const bool bVariant=!ExactBranch.IsNone() || !ExactMode.IsNone();
    FOGNativeBattleCommandSet Commands; FString Error;
    if (BuildFor(Source,Commands,Error))
        for (const FOGNativeBattleCommand& Command:Commands.Commands)
            if (Command.SkillId==Action.SkillId &&
                Command.Branch==ExactBranch && Command.Mode==ExactMode)
            {
                if (!bVariant && Command.AuthoredMotion.IsNone() &&
                    !UnbranchedFallback.IsNone()) return UnbranchedFallback;
                return Command.MotionSemantic();
            }
    return bVariant ? NAME_None : UnbranchedFallback;
}
bool FOGNativeBattleCommands::RegisterNativeProvider(const FOGContentId& Identity,const FOGContentId& Version,
    FOGNativeBattleCommandProvider Provider)
{
    if (!Identity.IsValid() || !Version.IsValid() || !Provider || NativeProviders().Contains(Version)) return false;
    FRegisteredNativeCommandProvider Entry;
    Entry.Identity=Identity; Entry.Build=MoveTemp(Provider);
    NativeProviders().Add(Version,MoveTemp(Entry));
    return true;
}

bool FOGNativeBattleCommands::UnregisterNativeProvider(const FOGContentId& Identity,const FOGContentId& Version)
{
    const auto* Entry=NativeProviders().Find(Version);
    return Entry && Entry->Identity==Identity && NativeProviders().Remove(Version)==1;
}

bool FOGNativeBattleCommands::BuildFor(const FOGCombatUnitState& Source,FOGNativeBattleCommandSet& Out,FString& Error)
{
    Out=FOGNativeBattleCommandSet(); Error.Reset();
    if (const auto* Entry=NativeProviders().Find(Source.SkillSet.CurrentForm))
    {
        if (Entry->Identity!=Source.IdentityId)
        { Error=TEXT("Native command provider does not match this Identity/Version."); return false; }
        FOGNativeBattleCommandSet Candidate;
        const auto* Mechanism=FOGNativeCombatMechanisms::Find(Source);
        const bool bComposable=Mechanism && Mechanism->ClaimsSkill;
        // Command metadata is not execution authority. Revalidate the exact
        // installed mechanism even for legacy exclusive kits: a cached provider
        // must not expose commands after its authored source is withdrawn.
        if (!Entry->Build(Source,Candidate,Error) ||
            !(bComposable ? FOGNativeCombatMechanisms::ContainsKit(Source.SkillSet,Candidate.ApprovedSkills) :
                SameKit(Source.SkillSet,Candidate.ApprovedSkills)) ||
            (Mechanism && !Mechanism->ValidateKit(Source.SkillSet,Error)))
        {
            if (Error.IsEmpty()) Error=TEXT("The current Manifestation does not carry this approved native combat kit.");
            return false;
        }
        if (bComposable)
        {
            for (auto& Command:Candidate.Commands)
            {
                if (!Mechanism->Claims(Command.SkillId))
                { Error=TEXT("Native command provider claims a shared skill it does not own."); return false; }
                if (Command.ActiveSlot!=INDEX_NONE)
                {
                    Command.ActiveSlot=Source.SkillSet.ActiveSkills.Find(Command.SkillId);
                    if (Command.ActiveSlot==INDEX_NONE)
                    { Error=TEXT("Native active command no longer belongs to the actual kit."); return false; }
                }
            }
            Candidate.ApprovedSkills=Source.SkillSet;
            if (!AppendSharedCommands(Source,Candidate,Error)) return false;
        }
        Out=MoveTemp(Candidate); return true;
    }
    const auto* Definition=UOGCharacterGameplayDefinition::Find(Source.IdentityId,Source.SkillSet.CurrentForm,Error);
    if (!Definition || !Definition->MatchesKit(Source.SkillSet))
    { if (Error.IsEmpty()) Error=TEXT("The current character does not carry its exact registered kit."); return false; }
    if (const auto* Mechanism=FOGNativeCombatMechanisms::Find(Source))
    {
        TArray<FOGContentId> Skills=Source.SkillSet.ActiveSkills; Skills.Append(Source.SkillSet.GetUltimateSkills());
        if (Skills.ContainsByPredicate([&](const auto& Skill){return Mechanism->Claims(Skill);}))
        { Error=TEXT("An exclusive native skill requires its registered command provider."); return false; }
    }
    FOGNativeBattleCommandSet Candidate; Candidate.ApprovedSkills=Definition->Skills;
    if (!AppendSharedCommands(Source,Candidate,Error)) return false;
    Out=MoveTemp(Candidate); return true;

}

namespace
{
// Tactical desirability only: these ratios are never submitted as damage,
// healing, costs, caps or other game rules. No preview consumes combat RNG.
double AutoHealthRatio(const FOGLargeNumber& Value,const FOGLargeNumber& Max)
{
    if (Value.GetSign()<=0 || Max.GetSign()<=0) return 0.;
    if (FOGLargeNumber::Compare(Value,Max)>=0) return 1.;
    const int64 Difference=static_cast<int64>(Value.Exponent10)-Max.Exponent10;
    if (Difference < -38) return 0.;
    return FMath::Clamp(static_cast<double>(Value.Significand)/Max.Significand*
        FMath::Pow(10.,static_cast<double>(Difference)),0.,1.);
}

FOGLargeNumber AutoPacketMagnitude(const FOGNativeAbilityPacket& Packet,const FOGCombatStats& Stats)
{
    FOGLargeNumber Value=Packet.FlatAmount;
    for (const auto& Term:Packet.Scaling)
    {
        const auto& Stat=Term.Stat==EOGNativeScaleStat::MaxHp?Stats.MaxHp:
            Term.Stat==EOGNativeScaleStat::Defense?Stats.Defense:Stats.Attack;
        Value=FOGLargeNumber::Add(Value,FOGLargeNumber::ScaleByBasisPoints(Stat,Term.MultiplierBps));
    }
    return FOGLargeNumber::Multiply(Value,FOGLargeNumber::FromInt64(Packet.Repeats));
}

double AutoActionUtility(const FOGTurnBattle& Battle,const FOGCombatUnitState& Source,
    const FOGNativeBattleCommand& Command, const FOGResolvedCombatAction& Action,
    EOGPlayerTurnPreset Preset)
{
    const double DamageBias = Preset == EOGPlayerTurnPreset::Pressure ? 2. : 1.;
    const double RecoveryBias = Preset == EOGPlayerTurnPreset::Recovery ? 2. : 1.;
    const auto* Definition=Battle.ReadNativeAbilityDefinition(Source,Command.SkillId);
    const auto Stats=Battle.GetNativeEffectiveStats(Source.UnitEntityId);
    double Score=0.;
    if (Definition)
    {
        FOGLargeNumber Damage,Healing;
        for (const auto& Packet:Definition->Packets)
        {
            const auto Magnitude=AutoPacketMagnitude(Packet,Stats);
            auto& Total=Packet.Effect==EOGNativeAbilityEffect::Healing?Healing:Damage;
            Total=FOGLargeNumber::Add(Total,Magnitude);
        }
        for (const auto& Id:Action.TargetUnitIds)
        {
            const auto* Target=Battle.GetState().Units.FindByPredicate(
                [&Id](const auto& Unit){return Unit.UnitEntityId==Id;});
            if (!Target) continue;
            const auto TargetStats=Battle.GetNativeEffectiveStats(Id);
            const double Hp=AutoHealthRatio(Target->CurrentHp,TargetStats.MaxHp);
            if (Target->TeamIndex==Source.TeamIndex)
                Score += FMath::Min(1.-Hp,AutoHealthRatio(Healing,TargetStats.MaxHp)) * (2.-Hp) * RecoveryBias;
            else
            {
                const double Potential=AutoHealthRatio(Damage,TargetStats.MaxHp);
                Score += FMath::Min(Hp, Potential) * DamageBias;
                if (Hp > 0. && Potential >= Hp) Score += .5 * DamageBias;
            }
        }
        // An authored non-packet support effect remains selectable; it never
        // becomes a made-up damage or heal packet in the fallback planner.
        if (!Definition->Effects.IsEmpty()) Score+=.01;
        return Score;
    }
    // Existing special kit executors do not expose generic packet metadata.
    // Rank their already validated command roles without copying their
    // old numerical payloads into a second combat engine.
    if (Command.bFantasm) return 2.;
    const bool Preparation=Command.bPreparation;
    for (const auto& Id:Action.TargetUnitIds)
    {
        const auto* Target=Battle.GetState().Units.FindByPredicate(
            [&Id](const auto& Unit){return Unit.UnitEntityId==Id;});
        if (!Target) continue;
        const double Hp=AutoHealthRatio(Target->CurrentHp,Battle.GetNativeEffectiveStats(Id).MaxHp);
        if (Target->TeamIndex==Source.TeamIndex)
        {
            if (!Target->IsAlive()) Score += 2. * RecoveryBias;
            else if (Preparation) Score += .05 * (1.-Hp) * RecoveryBias;
            else if (Command.bSelfTarget) Score += .05;
            else Score += (1.-Hp) * (2.-Hp) * (Command.ActiveSlot==INDEX_NONE?1.5:1.) * RecoveryBias;
        }
        else Score += (1.+(1.-Hp)*.5) * (Command.ActiveSlot==INDEX_NONE?1.5:Command.ActiveSlot==0?.5:1.) * DamageBias;
    }
    return Score;
}

bool MatchesAutoFocus(EOGPlayerTurnFocus Focus, const FOGCombatUnitState& Source,
    const FOGCombatUnitState& Target)
{
    switch (Focus)
    {
    case EOGPlayerTurnFocus::Any: return true;
    case EOGPlayerTurnFocus::Self: return Target.UnitEntityId == Source.UnitEntityId;
    case EOGPlayerTurnFocus::Ally:
        return Target.TeamIndex == Source.TeamIndex && Target.UnitEntityId != Source.UnitEntityId && Target.IsAlive();
    case EOGPlayerTurnFocus::Opponent: return Target.TeamIndex != Source.TeamIndex && Target.IsAlive();
    case EOGPlayerTurnFocus::DefeatedAlly:
        return Target.TeamIndex == Source.TeamIndex && Target.Presence == EOGCombatPresence::Defeated && !Target.IsAlive();
    }
    return false;
}

bool WithinAutoHealth(const FOGLargeNumber& Current, const FOGLargeNumber& Maximum, int32 Percent)
{
    if (Percent==100) return true; // Existing unrestricted policy sentinel.
    if (Maximum.GetSign()<=0) return false;
    // Cross-multiply without projecting the authored boundary to nine
    // significant digits. Equality remains eligible.
    int32 Order=0;
    return FOGLargeNumber::TryCompareIntegerScaled(Current,100,Maximum,Percent,Order) && Order<=0;
}
}

void FOGNativeBattleCommands::RankLegalAutoActions(const FOGTurnBattle& Battle,
    const FOGCombatUnitState& Source,const FOGNativeBattleCommandSet& Set,
    TArray<FOGResolvedCombatAction>& Out, const TArray<FOGPlayerTurnRule>& Rules, EOGPlayerTurnPreset Preset)
{
    Out.Reset();
    const auto& State=Battle.GetState();
    const int32 Next=Battle.SelectNextActingUnitIndex();
    if (State.Status!=EOGTurnBattleStatus::Running || State.ExecutionMode!=EOGCombatExecutionMode::Turn ||
        !State.Units.IsValidIndex(Next) || State.Units[Next].UnitEntityId!=Source.UnitEntityId) return;
    struct FCandidate { FOGResolvedCombatAction Action; int32 RuleIndex; double Score; FString Key; };
    TArray<FCandidate> Ranked;
    const auto MaxHp = Battle.GetNativeEffectiveStats(Source.UnitEntityId).MaxHp;
    for (const auto& Command:Set.Commands)
    {
        FString Error;
        if (!Battle.HasNativeActionExecutor(Source,Command.SkillId,Error)) continue;
        for (const auto& Focus:State.Units)
        {
            if (Command.bSelfTarget && Focus.UnitEntityId!=Source.UnitEntityId) continue;
            if (!Focus.IsLivingFieldTarget() &&
                !(Focus.TeamIndex==Source.TeamIndex && Focus.Presence==EOGCombatPresence::Defeated && !Focus.IsAlive())) continue;
            FOGResolvedCombatAction Proposed,Expanded;
            Command.BuildAction(Source,{Focus.UnitEntityId},Proposed);
            if (!Battle.ValidateResolvedAction(Proposed,Expanded,Error)) continue;
            const int32 Match = Rules.IndexOfByPredicate([&](const FOGPlayerTurnRule& Rule)
            {
                if (!Rule.Matches(Command) ||
                    !WithinAutoHealth(Source.CurrentHp, MaxHp, Rule.MaximumOwnHpPercent)) return false;
                if (Rule.Focus == EOGPlayerTurnFocus::Any && Rule.MaximumFocusHpPercent == 100) return true;
                return Expanded.TargetUnitIds.Contains(Focus.UnitEntityId) &&
                    MatchesAutoFocus(Rule.Focus, Source, Focus) &&
                    WithinAutoHealth(Focus.CurrentHp, Battle.GetNativeEffectiveStats(Focus.UnitEntityId).MaxHp,
                        Rule.MaximumFocusHpPercent);
            });
            const int32 Priority = Match == INDEX_NONE ? MAX_int32 : Match;
            const double Score = AutoActionUtility(Battle, Source, Command, Expanded, Preset);
            Ranked.Add({MoveTemp(Expanded), Priority, Score, Command.Id.ToString()+TEXT("|")+Focus.UnitEntityId.ToString()});
        }
    }
    Ranked.Sort([](const FCandidate& A,const FCandidate& B)
    {
        if (A.RuleIndex != B.RuleIndex) return A.RuleIndex < B.RuleIndex;
        return A.Score==B.Score?A.Key<B.Key:A.Score>B.Score;
    });
    for (auto& Candidate:Ranked) Out.Add(MoveTemp(Candidate.Action));
}
