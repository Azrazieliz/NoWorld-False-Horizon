#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGTurnBattle.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGApprovedLuminousSourceKit.h"
#include "Combat/OGLuminousAlterV1Projection.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool ReadNames(const FString& Text, bool Base, TArray<FString>& Actives, FString& Ultimate, FString& Field, FString& Error)
{
    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Root) || !Root)
    { Error=TEXT("Approved combat labels are unavailable."); return false; }
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Root->TryGetArrayField(Base?TEXT("core_skills"):TEXT("actives"),Rows)) return false;
    for (const auto& Value:*Rows)
    {
        const auto Row=Value.IsValid()?Value->AsObject():nullptr; FString Name,Slot;
        if (!Row || !Row->TryGetStringField(TEXT("name"),Name) || Name.IsEmpty()) return false;
        if (Base && (!Row->TryGetStringField(TEXT("slot_type"),Slot) || Slot!=TEXT("active"))) continue;
        Actives.Add(Name);
    }
    const TSharedPtr<FJsonObject>* U=nullptr; const TSharedPtr<FJsonObject>* F=nullptr;
    if (Actives.Num()!=3 || !Root->TryGetObjectField(TEXT("ultimate"),U) ||
        !Root->TryGetObjectField(TEXT("world_fantasm"),F) ||
        !(*U)->TryGetStringField(TEXT("name"),Ultimate) ||
        !(*F)->TryGetStringField(TEXT("name"),Field)) return false;
    return true;
}
bool SameKit(const FOGResolvedSkillSet& A,const FOGResolvedSkillSet& B)
{
    if (A.CurrentForm!=B.CurrentForm || A.ActiveSkills.Num()!=B.ActiveSkills.Num() ||
        A.PassiveSkills.Num()!=B.PassiveSkills.Num() || !A.HasSameUltimates(B) ||
        A.HasDuplicateSkills()) return false;
    for (const auto& Id:B.ActiveSkills) if (!A.ActiveSkills.Contains(Id)) return false;
    for (const auto& Id:B.PassiveSkills) if (!A.PassiveSkills.Contains(Id)) return false;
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
bool FOGNativeBattleCommands::BuildFor(const FOGCombatUnitState& Source,FOGNativeBattleCommandSet& Out,FString& Error)
{
    Out=FOGNativeBattleCommandSet(); Error.Reset();
    if (Source.IdentityId!=FOGContentId(TEXT("character:luminous_valentine.identity")))
    {
        const auto* Definition=UOGCharacterGameplayDefinition::Find(Source.IdentityId,Source.SkillSet.CurrentForm,Error);
        if (!Definition || !Definition->MatchesKit(Source.SkillSet))
        { if (Error.IsEmpty()) Error=TEXT("The current character does not carry its exact registered kit."); return false; }
        auto* Library=UOGDefinitionLibrary::Get();
        Out.ApprovedSkills=Definition->Skills;
        TArray<FOGContentId> Skills=Source.SkillSet.ActiveSkills;
        Skills.Append(Source.SkillSet.GetUltimateSkills());
        for (int32 Index=0;Index<Skills.Num();++Index)
        {
            const auto* Ability=Cast<UOGNativeCombatAbility>(Library->Resolve(TEXT("ability"),Skills[Index]));
            if (!Ability || !Ability->ValidateInstalled(Error) ||
                !Ability->Definition.MatchesSource(Source.IdentityId,Source.SkillSet.CurrentForm))
            { if (Error.IsEmpty()) Error=TEXT("A kit command has no compatible registered skill definition."); Out=FOGNativeBattleCommandSet(); return false; }
            FOGNativeBattleCommand C; C.Id=FName(*Skills[Index].ToString()); C.SkillId=Skills[Index];
            C.Label=Ability->DisplayName.IsEmpty()?Skills[Index].ToString():Ability->DisplayName.ToString();
            C.Hint=Ability->Description.ToString(); C.AuthoredMotion=Ability->Definition.MotionSemantic;
            C.bSelfTarget=Ability->Definition.Targets==EOGNativeAbilityTargets::Self;
            C.ActiveSlot=Index<Source.SkillSet.ActiveSkills.Num()?Index:INDEX_NONE;
            Out.Commands.Add(MoveTemp(C));
        }
        return true;
    }
    const FString Form=Source.SkillSet.CurrentForm.ToString();
    const bool Base=Form==TEXT("character:luminous_valentine.version_ln_base");
    const bool Alter=Form==TEXT("character:luminous_valentine.version_alter_v1");
    if (!Base && !Alter)
    { Error=TEXT("This form's exact native combat executor is not yet admitted."); return false; }
    static TMap<FOGContentId,FOGNativeBattleCommandSet> Cached;
    if (!Cached.Contains(Source.SkillSet.CurrentForm))
    {
        FOGNativeBattleCommandSet Set; FOGContentId Field; FString Original;
        if (Base)
        {
            FOGApprovedLuminousSourceKitView Kit;
            if (!FOGApprovedLuminousSourceKit::LoadBaseV6(Kit,Error)) return false;
            Set.ApprovedSkills=Kit.CoreSkills; Field=Kit.WorldFantasmId;
            Set.ResourceLabel=TEXT("Scarlet Reserve"); Set.ResourceCap=Kit.ScarletReserveMax;
            Set.ChargeCap=Kit.UltimateChargeCapPercent; Original=MoveTemp(Kit.AuthoritativeSourceJson);
        }
        else
        {
            FOGLuminousAlterV1Projection Kit;
            if (!FOGLuminousAlterV1Projection::LoadApprovedV1(Kit,Error)) return false;
            Set.ApprovedSkills=Kit.Skills; Field=Kit.WorldFantasmId;
            Set.ResourceLabel=TEXT("Red Tithe"); Set.ResourceCap=Kit.RedTitheMaximum;
            Set.ChargeCap=Kit.UltimateChargeCapPercent; Original=MoveTemp(Kit.AuthoritativeSourceJson);
        }
        TArray<FString> Names; FString Ultimate,Fantasm;
        if (!ReadNames(Original,Base,Names,Ultimate,Fantasm,Error))
        { if (Error.IsEmpty()) Error=TEXT("Exact approved ability names are unavailable."); return false; }
        auto Add=[&Set](FName Id,const FString& Label,const FString& Hint,int32 Slot,
            FOGContentId Skill,FName Branch=NAME_None,FName Mode=NAME_None,bool Field=false,bool Self=false)
        {
            FOGNativeBattleCommand C; C.Id=Id; C.Label=Label; C.Hint=Hint;
            C.ActiveSlot=Slot; C.SkillId=Skill; C.Branch=Branch; C.Mode=Mode;
            C.bFantasm=Field; C.bSelfTarget=Self; Set.Commands.Add(MoveTemp(C));
        };
        for (int32 I=0;I<3;++I)
            Add(FName(*FString::Printf(TEXT("active_%d"),I+1)),Names[I],
                Alter&&I==2?TEXT("Applies to this Manifestation."):TEXT("Select a primary target; field-wide effects expand automatically."),
                I,Set.ApprovedSkills.ActiveSkills[I],NAME_None,NAME_None,false,Alter&&I==2);
        if (Base)
        {
            Add(TEXT("covenant"),Names[2]+TEXT(" / Covenant"),TEXT("Prepare the approved covenant on one living ally."),
                2,Set.ApprovedSkills.ActiveSkills[2],NAME_None,TEXT("covenant"));
            Add(TEXT("ultimate_day"),Ultimate+TEXT(" / Day"),TEXT("The approved allied field restoration."),
                INDEX_NONE,Set.ApprovedSkills.UltimateSkill,TEXT("day"));
            Add(TEXT("revival_prepare"),Ultimate+TEXT(" / Prepare Revival"),TEXT("Prepare revival on one living ally before defeat."),
                INDEX_NONE,Set.ApprovedSkills.UltimateSkill,TEXT("day"),TEXT("revival_prepare"));
            Add(TEXT("ultimate_night"),Ultimate+TEXT(" / Night"),TEXT("The approved hostile field branch."),
                INDEX_NONE,Set.ApprovedSkills.UltimateSkill,TEXT("night"));
        }
        else
        {
            Add(TEXT("ultimate_ruin"),Ultimate+TEXT(" / Ruin"),TEXT("The approved hostile field branch."),
                INDEX_NONE,Set.ApprovedSkills.UltimateSkill,TEXT("ruin"));
            Add(TEXT("ultimate_harvest"),Ultimate+TEXT(" / Hollow Crown"),TEXT("Select one living enemy."),
                INDEX_NONE,Set.ApprovedSkills.UltimateSkill,TEXT("harvest"));
        }
        Add(TEXT("fantasm"),Fantasm,TEXT("Activate the authored World field with its actual resource and Authority requirements."),
            INDEX_NONE,Field,NAME_None,NAME_None,true,true);
        Cached.Add(Source.SkillSet.CurrentForm,MoveTemp(Set));
    }
    const auto& Set=Cached[Source.SkillSet.CurrentForm];
    if (!SameKit(Source.SkillSet,Set.ApprovedSkills))
    { Error=TEXT("The current Manifestation does not carry this exact approved combat kit."); return false; }
    Out=Set; return true;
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
    const bool Preparation=Command.Mode==TEXT("covenant") || Command.Mode==TEXT("revival_prepare");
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
    return Percent == 100 || (Maximum.GetSign() > 0 &&
        FOGLargeNumber::Compare(Current, FOGLargeNumber::ScaleByBasisPoints(Maximum, Percent * 100)) <= 0);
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
