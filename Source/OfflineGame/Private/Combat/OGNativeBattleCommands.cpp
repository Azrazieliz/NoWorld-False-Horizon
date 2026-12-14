#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGTurnBattle.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGNativeTacticalAssessment.h"
#include "Misc/SecureHash.h"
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
bool HasBoundEffectiveKitWitness(const FOGCombatUnitState& Source)
{
    TSharedPtr<FJsonObject> Proof; FString Schema,Entity,Identity,Version;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source.EffectiveKitAuthorityJson),Proof) || !Proof) return false;
    return Proof->TryGetStringField(TEXT("schema"),Schema) && Schema==TEXT("noworld.effective_kit.v1") &&
        Proof->TryGetStringField(TEXT("entity_id"),Entity) && Entity==Source.UnitEntityId.ToString() &&
        Proof->TryGetStringField(TEXT("identity_id"),Identity) && Identity==Source.IdentityId.ToString() &&
        Proof->TryGetStringField(TEXT("version_id"),Version) && Version==Source.SkillSet.CurrentForm.ToString() &&
        !Source.SkillSet.HasDuplicateSkills();
}
bool ReadInventedCommand(const FOGCombatUnitState& Source,const FOGContentId& Skill,
    FOGNativeBattleCommand& Out,FString& Error)
{
    TSharedPtr<FJsonObject> Proof; const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!HasBoundEffectiveKitWitness(Source) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source.EffectiveKitAuthorityJson),Proof) || !Proof ||
        !Proof->TryGetArrayField(TEXT("synthesis_sources"),Rows)) return false;
    bool Found=false;
    for (const auto& Value:*Rows)
    {
        const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>(); FString Id;
        if (!Row || !Row->TryGetStringField(TEXT("skill_id"),Id)) return false;
        if (FOGContentId(Id)!=Skill) continue;
        const TSharedPtr<FJsonObject>* Command=nullptr; FString Receipt,Role,Motion; FGuid Guid; double Targets=-1;
        if (Found || !Row->TryGetStringField(TEXT("receipt_id"),Receipt) || !FGuid::Parse(Receipt,Guid) || !Guid.IsValid() ||
            !Row->TryGetObjectField(TEXT("command"),Command) || !(*Command)->TryGetStringField(TEXT("role"),Role) ||
            (Role==TEXT("active")?!Source.SkillSet.ActiveSkills.Contains(Skill):
                Role==TEXT("ultimate")?!Source.SkillSet.IsUltimate(Skill):true) ||
            !(*Command)->TryGetStringField(TEXT("label"),Out.Label) || !(*Command)->TryGetStringField(TEXT("hint"),Out.Hint) ||
            !(*Command)->TryGetStringField(TEXT("motion"),Motion) || !(*Command)->TryGetNumberField(TEXT("targets"),Targets) ||
            Targets<0 || Targets>static_cast<int32>(EOGNativeAbilityTargets::AllAllies) || Targets!=static_cast<int32>(Targets))
        { Error=TEXT("Invented command metadata does not match its retained per-individual kit."); return false; }
        if (Out.Label.IsEmpty()) Out.Label=Skill.ToString();
        Out.AuthoredMotion=FName(*Motion); Out.bSelfTarget=Targets==static_cast<int32>(EOGNativeAbilityTargets::Self);
        Found=true;
    }
    // This is presentation only. Admission and every execution use the verified
    // canonical synthesis receipt and the battle's materialized typed ability.
    return Found;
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
        FOGNativeBattleCommand C; C.Id=FName(*Skills[Index].ToString()); C.SkillId=Skills[Index];
        if (Out.Commands.ContainsByPredicate([&](const auto& Existing){return Existing.Id==C.Id;}))
        { Error=TEXT("Native and shared command identities collide."); return false; }
        if (Ability)
        {
            if (!Ability->ValidateInstalled(Error) || !Ability->Definition.MatchesSource(Source.IdentityId,Source.SkillSet.CurrentForm)) return false;
            C.Label=Ability->DisplayName.IsEmpty()?Skills[Index].ToString():Ability->DisplayName.ToString();
            C.Hint=Ability->Description.ToString(); C.AuthoredMotion=Ability->Definition.MotionSemantic;
            C.bSelfTarget=Ability->Definition.Targets==EOGNativeAbilityTargets::Self;
        }
        else if (!ReadInventedCommand(Source,Skills[Index],C,Error))
        { if (Error.IsEmpty()) Error=TEXT("A kit command has no compatible installed or receipt-derived skill definition."); return false; }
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
            (bComposable && !SameKit(Source.SkillSet,Candidate.ApprovedSkills) && !HasBoundEffectiveKitWitness(Source)) ||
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
    if (!Definition || (!Definition->MatchesKit(Source.SkillSet) && !HasBoundEffectiveKitWitness(Source)))
    { if (Error.IsEmpty()) Error=TEXT("The current character does not carry its exact registered kit."); return false; }
    if (const auto* Mechanism=FOGNativeCombatMechanisms::Find(Source))
    {
        TArray<FOGContentId> Skills=Source.SkillSet.ActiveSkills; Skills.Append(Source.SkillSet.GetUltimateSkills());
        if (Skills.ContainsByPredicate([&](const auto& Skill){return Mechanism->Claims(Skill);}))
        { Error=TEXT("An exclusive native skill requires its registered command provider."); return false; }
    }
    FOGNativeBattleCommandSet Candidate; Candidate.ApprovedSkills=Source.SkillSet;
    if (!AppendSharedCommands(Source,Candidate,Error)) return false;
    Out=MoveTemp(Candidate); return true;

}

namespace
{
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
    TArray<FOGResolvedCombatAction>& Out, const TArray<FOGPlayerTurnRule>& Rules, EOGPlayerTurnPreset Preset,
    int32* FirstUnprioritized)
{
    Out.Reset();
    if (FirstUnprioritized) *FirstUnprioritized=0;
    const auto& State=Battle.GetState();
    const bool World=State.ExecutionMode==EOGCombatExecutionMode::World;
    const int32 Next=World?INDEX_NONE:Battle.SelectNextActingUnitIndex();
    if (State.Status!=EOGTurnBattleStatus::Running || !Source.IsAlive() ||
        (!World && (!State.Units.IsValidIndex(Next) || State.Units[Next].UnitEntityId!=Source.UnitEntityId)) ||
        (World && Battle.GetUnitWorldCast(Source.UnitEntityId).IsValid())) return;
    struct FCandidate { FOGResolvedCombatAction Action; int32 RuleIndex; FOGNativeTacticalAssessment Assessment; FString Key; };
    TArray<FCandidate> Ranked;
    const auto MaxHp = Battle.GetNativeEffectiveStats(Source.UnitEntityId).MaxHp;
    for (const auto& Command:Set.Commands)
    {
        FString Error;
        if (!Battle.HasNativeActionExecutor(Source,Command.SkillId,Error)) continue;
        for (const auto& Focus:State.Units)
        {
            if (Command.bSelfTarget && Focus.UnitEntityId!=Source.UnitEntityId) continue;
            if (!Focus.IsLivingFieldTarget() && !(World && Focus.UnitEntityId==Source.UnitEntityId && Focus.IsAlive()) &&
                !(Focus.TeamIndex==Source.TeamIndex && Focus.Presence==EOGCombatPresence::Defeated && !Focus.IsAlive())) continue;
            FOGResolvedCombatAction Proposed,Expanded;
            Command.BuildAction(Source,{Focus.UnitEntityId},Proposed);
            const FString Key=Command.Id.ToString()+TEXT("|")+Focus.UnitEntityId.ToString();
            const FString Witness=State.BattleId.ToString()+TEXT("|tactical|")+Source.UnitEntityId.ToString()+TEXT("|")+Key+
                TEXT("|")+LexToString(Battle.GetLog().GetNextSequence());
            FGuid Guid; FGuid::ParseExact(FMD5::HashAnsiString(*Witness),EGuidFormats::Digits,Guid);
            Proposed.ActionId=FOGEntityId(Guid);
            if (World)
            {
                // Physical range, residency, contacts and movement remain the
                // native World receiver's authority after this legal choice.
                if (!Battle.CanBeginWorldAbility(Proposed,Error)) continue;
                Expanded=Proposed;
            }
            else if (!Battle.ValidateResolvedAction(Proposed,Expanded,Error)) continue;
            const int32 Match = Rules.IndexOfByPredicate([&](const FOGPlayerTurnRule& Rule)
            {
                if (!Rule.Matches(Command) ||
                    !WithinAutoHealth(Source.CurrentHp, MaxHp, Rule.MaximumOwnHpPercent)) return false;
                if (!(Rule.Focus==EOGPlayerTurnFocus::Any && Rule.MaximumFocusHpPercent==100 && Rule.Condition.Nodes.IsEmpty()) &&
                    (!Expanded.TargetUnitIds.Contains(Focus.UnitEntityId) || !MatchesAutoFocus(Rule.Focus,Source,Focus) ||
                     !WithinAutoHealth(Focus.CurrentHp,Battle.GetNativeEffectiveStats(Focus.UnitEntityId).MaxHp,Rule.MaximumFocusHpPercent))) return false;
                bool Eligible=false;
                // A missing conditional witness earns no preference. It
                // cannot disqualify an independently preflighted command
                // from the ordinary legal fallback or a later valid rule.
                FString ConditionError;
                if (!Battle.EvaluateNativeTacticalRuleConditions(Rule,Source,Focus,Eligible,ConditionError)) return false;
                return Eligible;
            });
            const int32 Priority = Match == INDEX_NONE ? MAX_int32 : Match;
            FOGNativeTacticalAssessment Assessment;
            if (!Battle.AssessNativeTacticalAction(Expanded,Assessment,Error)) continue;
            Ranked.Add({MoveTemp(Expanded),Priority,MoveTemp(Assessment),Key});
        }
    }
    Ranked.Sort([Preset](const FCandidate& A,const FCandidate& B)
    {
        if (A.RuleIndex != B.RuleIndex) return A.RuleIndex < B.RuleIndex;
        const int32 Order=FOGNativeTacticalAssessment::Compare(A.Assessment,B.Assessment,Preset);
        return Order==0?A.Key<B.Key:Order>0;
    });
    for (auto& Candidate:Ranked)
    {
        if (FirstUnprioritized && Candidate.RuleIndex!=MAX_int32) ++*FirstUnprioritized;
        Out.Add(MoveTemp(Candidate.Action));
    }
}
