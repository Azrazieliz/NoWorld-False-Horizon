#include "Combat/OGNativeTurnAgentComponent.h"

#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool PickTargets(const FOGNativeTurnRule& Rule, const FOGCombatUnitState& Source,
    const FOGTurnBattleState& State, TArray<FOGEntityId>& Out)
{
    if (Rule.Targets == EOGNativeTurnTarget::Self) { Out = { Source.UnitEntityId }; return true; }
    TArray<const FOGCombatUnitState*> Eligible;
    const bool bAllies = Rule.Targets == EOGNativeTurnTarget::LowestHealthAlly ||
        Rule.Targets == EOGNativeTurnTarget::AllActiveAllies || Rule.Targets == EOGNativeTurnTarget::DefeatedAlly;
    for (const FOGCombatUnitState& Unit : State.Units)
    {
        if ((Unit.TeamIndex == Source.TeamIndex) != bAllies ||
            (Unit.UnitEntityId == Source.UnitEntityId && !Rule.bIncludeSelf)) continue;
        if (Rule.Targets == EOGNativeTurnTarget::DefeatedAlly)
        { if (Unit.Presence != EOGCombatPresence::Defeated || Unit.IsAlive()) continue; }
        else if (!Unit.IsLivingFieldTarget()) continue;
        if (!Unit.UnitEntityId.IsValid() || Unit.Stats.MaxHp.GetSign() <= 0) continue;
        Eligible.Add(&Unit);
    }
    if (Eligible.IsEmpty()) return false;
    Eligible.Sort([](const FOGCombatUnitState& A, const FOGCombatUnitState& B)
        { return A.UnitEntityId.ToString() < B.UnitEntityId.ToString(); });
    const FOGCombatUnitState* Selected = Eligible[0];
    if (Rule.Targets == EOGNativeTurnTarget::LowestHealthAlly || Rule.Targets == EOGNativeTurnTarget::LowestHealthEnemy)
    {
        // Eligible is already ordered by GUID, so exact equality keeps the
        // earlier unit without creating a health-based ordering bias.
        for (const FOGCombatUnitState* Unit : Eligible)
        {
            int32 Order=0;
            if (!FOGLargeNumber::TryCompareProductsExact(Unit->CurrentHp,Selected->Stats.MaxHp,
                    Selected->CurrentHp,Unit->Stats.MaxHp,Order)) return false;
            if (Order<0) Selected=Unit;
        }
    }
    else if (Rule.Targets == EOGNativeTurnTarget::HighestAttackEnemy)
    {
        for (const FOGCombatUnitState* Unit : Eligible)
            if (FOGLargeNumber::Compare(Unit->Stats.Attack, Selected->Stats.Attack) > 0) Selected = Unit;
    }
    if (Rule.Targets == EOGNativeTurnTarget::AllActiveEnemies || Rule.Targets == EOGNativeTurnTarget::AllActiveAllies)
        for (const FOGCombatUnitState* Unit : Eligible) Out.Add(Unit->UnitEntityId);
    else Out.Add(Selected->UnitEntityId);
    return true;
}
}

bool UOGNativeTurnPolicy::MatchesSource(const FOGContentId& Identity,const FOGContentId& Version) const
{ return (IdentityId.IsEmpty() || IdentityId==Identity) && (VersionId.IsEmpty() || VersionId==Version); }
bool UOGNativeTurnPolicy::Validate(FString& Error) const
{
    Error.Reset();
    if ((!IdentityId.IsEmpty() && !IdentityId.IsValid()) || (!VersionId.IsEmpty() && !VersionId.IsValid()) || IdentityId.Value.StartsWith(TEXT("diagnostic:")) ||
        VersionId.Value.StartsWith(TEXT("diagnostic:")) || CanonicalIdentityField.IsNone() ||
        CanonicalVersionField.IsNone() || CanonicalLifeField.IsNone() || RequiredLifeValue.IsEmpty() ||
        CanonicalIdentityField == CanonicalVersionField || CanonicalIdentityField == CanonicalLifeField ||
        CanonicalVersionField == CanonicalLifeField || !FMath::IsFinite(DecisionDelaySeconds) ||
        DecisionDelaySeconds < 0.f || (Rules.IsEmpty() && WorldWithdrawalRules.IsEmpty()) || Rules.Num() > 256)
    { Error = TEXT("Turn policy requires exact source identity/kit, canonical identity/life fields and authored rules."); return false; }
    TSet<FName> Ids;
    for (const FOGNativeTurnRule& Rule : Rules)
    {
        TSharedPtr<FJsonObject> Resolution;
        if (Rule.RuleId.IsNone() || Ids.Contains(Rule.RuleId) || !Rule.SkillId.IsValid() ||
            !Rule.Condition.Validate(Error) ||
            static_cast<uint8>(Rule.Targets) > static_cast<uint8>(EOGNativeTurnTarget::DefeatedAlly) ||
            Rule.MinimumOwnHealthBps < 0 || Rule.MaximumOwnHealthBps > 10000 ||
            Rule.MinimumOwnHealthBps > Rule.MaximumOwnHealthBps ||
            Rule.ResolutionJson.Len() > 64 * 1024 ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Rule.ResolutionJson), Resolution) || !Resolution ||
            (!Rule.RequiredPhase.IsNone() && CanonicalPhaseField.IsNone()))
        { Error = TEXT("Invalid or duplicate authored AI rule, health window, phase or command context."); return false; }
        Ids.Add(Rule.RuleId);
    }
    for (const auto& Rule:WorldWithdrawalRules)
    {
        if (Rule.RuleId.IsNone() || Ids.Contains(Rule.RuleId) || !Rule.EncounterRuleId.IsValid() ||
            !Rule.Condition.Validate(Error) || !FMath::IsFinite(Rule.NavigationAcceptanceRadiusCentimeters) ||
            Rule.NavigationAcceptanceRadiusCentimeters<0 || (!Rule.RequiredPhase.IsNone() && CanonicalPhaseField.IsNone()))
        { if (Error.IsEmpty()) Error=TEXT("An autonomous World retreat needs a distinct exact rule, physical destination and source condition."); return false; }
        Ids.Add(Rule.RuleId);
    }
    for (const auto& Rule:WorldHeldCastRules)
    {
        if (Rule.RuleId.IsNone() || Ids.Contains(Rule.RuleId) ||
            (!Rule.HeldSkillId.IsEmpty() && !Rule.HeldSkillId.IsValid()) || Rule.MinimumCompletedSteps<0 ||
            static_cast<uint8>(Rule.ConditionTarget)>static_cast<uint8>(EOGNativeHeldCastConditionTarget::EveryAcceptedTarget) ||
            !Rule.Condition.Validate(Error) || (!Rule.RequiredPhase.IsNone() && CanonicalPhaseField.IsNone()) ||
            Rule.ReplacementRuleId.IsNone() || !Rules.ContainsByPredicate([&](const auto& Action){return Action.RuleId==Rule.ReplacementRuleId;}))
        { if (Error.IsEmpty()) Error=TEXT("A held World cast response needs its real context and an existing exact replacement action rule."); return false; }
        Ids.Add(Rule.RuleId);
    }
    return true;
}

bool UOGNativeTurnPolicy::BuildDecision(const FOGTurnBattleState& State, const FOGEntityId& SourceId,
    FName Phase, FOGResolvedCombatAction& Out, FName& OutRule, FString& Error, const TSet<FName>* ExcludedRules,FName RequiredRule) const
{
    Out = FOGResolvedCombatAction(); OutRule = NAME_None;
    if (!Validate(Error)) return false;
    const FOGCombatUnitState* Source = State.Units.FindByPredicate(
        [&SourceId](const FOGCombatUnitState& U) { return U.UnitEntityId == SourceId; });
    if (State.Status != EOGTurnBattleStatus::Running || !State.BattleId.IsValid() || !Source || !Source->CanAct() ||
        !MatchesSource(Source->IdentityId,Source->SkillSet.CurrentForm) || Source->DefaultActionDelay <= 0 ||
        Source->Stats.MaxHp.GetSign() <= 0)
    { Error = TEXT("No matching active real source unit/kit is available to this AI policy."); return false; }
    const FOGNativeTurnRule* Best = nullptr;
    TArray<FOGEntityId> BestTargets;
    for (const FOGNativeTurnRule& Rule : Rules)
    {
        if (!RequiredRule.IsNone() && Rule.RuleId!=RequiredRule) continue;
        if (ExcludedRules && ExcludedRules->Contains(Rule.RuleId)) continue;
        if ((!Rule.RequiredPhase.IsNone() && Rule.RequiredPhase != Phase) ||
            (!Source->SkillSet.ActiveSkills.Contains(Rule.SkillId) && !Source->SkillSet.IsUltimate(Rule.SkillId))) continue;
        if (Rule.bUseOwnHealthWindow)
        {
            int32 MinimumOrder=0, MaximumOrder=0;
            if (!FOGLargeNumber::TryCompareIntegerScaled(Source->CurrentHp,10000,
                    Source->Stats.MaxHp,Rule.MinimumOwnHealthBps,MinimumOrder) ||
                !FOGLargeNumber::TryCompareIntegerScaled(Source->CurrentHp,10000,
                    Source->Stats.MaxHp,Rule.MaximumOwnHealthBps,MaximumOrder) ||
                MinimumOrder<0 || MaximumOrder>0) continue;
        }
        TArray<FOGEntityId> Targets;
        if (!PickTargets(Rule, *Source, State, Targets)) continue;
        if (!Best || Rule.Priority > Best->Priority ||
            (Rule.Priority == Best->Priority && Rule.RuleId.LexicalLess(Best->RuleId)))
        { Best = &Rule; BestTargets = MoveTemp(Targets); }
    }
    if (!Best) { Error = TEXT("No authored legal decision applies; no substitute attack was generated."); return false; }
    Out.ActionId = FOGEntityId::NewId();
    Out.SourceUnitId = SourceId;
    Out.SkillId = Best->SkillId;
    Out.TargetUnitIds = MoveTemp(BestTargets);
    Out.ActionDelay = Source->DefaultActionDelay;
    Out.ResolutionJson = Best->ResolutionJson;
    OutRule = Best->RuleId;
    return true;
}
