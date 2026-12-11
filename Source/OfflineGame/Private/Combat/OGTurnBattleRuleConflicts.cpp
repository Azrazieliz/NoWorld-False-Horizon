#include "Combat/OGTurnBattle.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool Outranks(const FOGNativeEffectDefinition& Candidate,const FOGEntityId& CandidateId,int32 CandidateRule,
    const FOGNativeEffectDefinition* Current,const FOGEntityId& CurrentId,int32 CurrentRule)
{
    if (!Current) return true;
    const int32 Priority=FOGRulePriority::Compare(Candidate.Effect.RulePriority,Current->Effect.RulePriority);
    if (Priority) return Priority>0;
    if (CandidateId!=CurrentId) return CandidateId.ToString()<CurrentId.ToString();
    return CandidateRule<CurrentRule;
}
}

bool FOGTurnBattle::ResolveNativeDamageRules(const FOGCombatUnitState& Source,const FOGCombatUnitState& Target,
    const FOGContentId& Skill,EOGBaseDamageType Type,const FOGRulePriority& Incoming,
    const FOGLargeNumber& Amount,FOGLargeNumber& Resolved,bool& ConvertsToHealing,
    FOGEntityId& RuleInstance,FString& Error,bool bAuthoredHpLoss) const
{
    Resolved=Amount; ConvertsToHealing=false; RuleInstance={};
    FOGRulePriority Attack=Incoming;
    if (!Attack.SourceRuleId.IsValid()) Attack.SourceRuleId=Skill;
    const FOGNativeEffectDefinition* Selected=nullptr; int32 SelectedRule=INDEX_NONE;
    const auto Consider=[&](const FOGNativeEffectDefinition& Definition,const FOGEntityId& InstanceId)
    {
        if (Definition.Mechanic!=EOGNativeEffectMechanic::RuleModifier ||
            FOGRulePriority::Compare(Definition.Effect.RulePriority,Attack)<0) return true;
        for (int32 Index=0;Index<Definition.Rules.Num();++Index)
        {
            const auto& Rule=Definition.Rules[Index];
            const bool MatchesDamage=Rule.DamageScope==EOGNativeRuleDamageScope::AllExplicit ||
                (bAuthoredHpLoss?Rule.DamageScope==EOGNativeRuleDamageScope::AuthoredHpLoss:
                    (Rule.DamageScope==EOGNativeRuleDamageScope::Physical && Type==EOGBaseDamageType::Physical) ||
                    (Rule.DamageScope==EOGNativeRuleDamageScope::TrueDamage && Type==EOGBaseDamageType::TrueDamage));
            if (Rule.Response==EOGNativeRuleResponse::PreventEffect ||
                (!Rule.IncomingSkills.IsEmpty() && !Rule.IncomingSkills.Contains(Skill)) ||
                !MatchesDamage) continue;
            bool Eligible=false;
            if (!EvaluateNativeMechanicalCondition(Rule.Condition,Source,Target,Eligible,Error)) return false;
            if (Eligible && Outranks(Definition,InstanceId,Index,Selected,RuleInstance,SelectedRule))
            { Selected=&Definition; SelectedRule=Index; RuleInstance=InstanceId; }
        }
        return true;
    };
    for (const auto& Instance:Target.NativeEffects)
    {
        const auto* Definition=NativeEffectDefinitions.Find(Instance.EffectId);
        if (!Definition) { Error=TEXT("An active rule effect lost its admitted definition."); return false; }
        if (!Consider(*Definition,Instance.InstanceId)) return false;
    }
    if (const auto* Contextual=DomainRuleProjections.Find(Target.UnitEntityId))
        for (const auto& Rule:*Contextual) if (!Consider(Rule.Definition,Rule.InstanceId)) return false;
    if (!Selected) return true;
    const auto& Rule=Selected->Rules[SelectedRule];
    if (Rule.Response==EOGNativeRuleResponse::PreventDamage) Resolved={};
    else
    {
        Resolved=Rule.DamageMultiplier==FOGLargeNumber::FromInt64(1)?Amount:FOGLargeNumber::Multiply(Amount,Rule.DamageMultiplier);
        ConvertsToHealing=Rule.Response==EOGNativeRuleResponse::DamageBecomesHealing;
    }
    if (!Resolved.HasValidExactEncoding() || Resolved.GetSign()<0)
    { Error=TEXT("Authored Authority response cannot produce a representable magnitude."); return false; }
    return true;
}

bool FOGTurnBattle::ApplyNativeDamageWithRules(const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Source,
    const FOGEntityId& TargetId,const FOGLargeNumber& Amount,EOGBaseDamageType Type,const FOGRulePriority& Priority,
    FString& Error,bool bPeriodic,FOGLargeNumber* ExactHpLoss,bool bAuthoredHpLoss,const FOGContentId& IncomingEffect)
{
    if (ExactHpLoss) *ExactHpLoss={};
    const auto* Target=FindUnit(TargetId);
    if (!Target || Source.UnitEntityId!=Action.SourceUnitId || !Amount.HasValidExactEncoding() || Amount.GetSign()<0)
    { Error=TEXT("A native rule consequence requires its actual source, recipient and exact nonnegative packet."); return false; }
    FOGLargeNumber Consequence; bool Healing=false; FOGEntityId RuleInstance;
    if (!ResolveNativeDamageRules(Source,*Target,Action.SkillId,Type,Priority,Amount,Consequence,Healing,RuleInstance,Error,bAuthoredHpLoss)) return false;
    if (RuleInstance.IsValid() && !RecordNativeRuleResolution(Action,TargetId,RuleInstance,IncomingEffect,Amount,Consequence,Healing,Error)) return false;
    if (Consequence.IsZero()) return true;
    return Healing?ApplyHealingMutating(Source.UnitEntityId,TargetId,Consequence,Action.SkillId,Error):
        ApplyDamageMutating(Source.UnitEntityId,TargetId,Consequence,Action.SkillId,Error,bPeriodic,ExactHpLoss);
}

bool FOGTurnBattle::ResolveNativeEffectRules(const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Target,
    const FOGNativeEffectDefinition& Incoming,bool& Prevented,FOGEntityId& RuleInstance,FString& Error) const
{
    Prevented=false; RuleInstance={};
    const auto* Source=FindUnit(Action.SourceUnitId);
    if (!Source) { Error=TEXT("Rule conflict has no actual incoming source."); return false; }
    const FOGNativeEffectDefinition* Selected=nullptr; int32 SelectedRule=INDEX_NONE;
    const auto Consider=[&](const FOGNativeEffectDefinition& Definition,const FOGEntityId& InstanceId)
    {
        if (Definition.Mechanic!=EOGNativeEffectMechanic::RuleModifier ||
            FOGRulePriority::Compare(Definition.Effect.RulePriority,Incoming.Effect.RulePriority)<0) return true;
        for (int32 Index=0;Index<Definition.Rules.Num();++Index)
        {
            const auto& Rule=Definition.Rules[Index];
            if (Rule.Response!=EOGNativeRuleResponse::PreventEffect || (Rule.bHarmfulEffectsOnly && Incoming.bBeneficial) ||
                (!Rule.IncomingSkills.IsEmpty() && !Rule.IncomingSkills.Contains(Action.SkillId)) ||
                (!Rule.IncomingEffects.IsEmpty() && !Rule.IncomingEffects.Contains(Incoming.Effect.EffectId)) ||
                (!Rule.IncomingEffectFamilies.IsEmpty() && !Rule.IncomingEffectFamilies.ContainsByPredicate(
                    [&](const auto& Family){return Incoming.MatchesSynergyFamily(Family);}))) continue;
            bool Eligible=false;
            if (!EvaluateNativeMechanicalCondition(Rule.Condition,*Source,Target,Eligible,Error)) return false;
            if (Eligible && Outranks(Definition,InstanceId,Index,Selected,RuleInstance,SelectedRule))
            { Selected=&Definition; SelectedRule=Index; RuleInstance=InstanceId; }
        }
        return true;
    };
    for (const auto& Instance:Target.NativeEffects)
    {
        const auto* Definition=NativeEffectDefinitions.Find(Instance.EffectId);
        if (!Definition) { Error=TEXT("An effect immunity lost its admitted authority."); return false; }
        if (!Consider(*Definition,Instance.InstanceId)) return false;
    }
    if (const auto* Contextual=DomainRuleProjections.Find(Target.UnitEntityId))
        for (const auto& Rule:*Contextual) if (!Consider(Rule.Definition,Rule.InstanceId)) return false;
    Prevented=Selected!=nullptr; return true;
}

bool FOGTurnBattle::RecordNativeRuleResolution(const FOGResolvedCombatAction& Action,const FOGEntityId& Target,
    const FOGEntityId& RuleInstance,const FOGContentId& IncomingEffect,const FOGLargeNumber& Before,
    const FOGLargeNumber& After,bool Healing,FString& Error)
{
    if (!RuleInstance.IsValid() || !Log.CanAppend())
    { Error=TEXT("A resolved rule requires its actual active instance and durable sequence."); return false; }
    const auto* Holder=FindUnit(Target);
    const auto* Instance=Holder?Holder->NativeEffects.FindByPredicate([&](const auto& I){return I.InstanceId==RuleInstance;}):nullptr;
    const auto* Contextual=DomainRuleProjections.Find(Target);
    const auto* DomainRule=Contextual?Contextual->FindByPredicate([&](const auto& I){return I.InstanceId==RuleInstance;}):nullptr;
    if (!Instance && !DomainRule) { Error=TEXT("The winning rule instance is no longer present."); return false; }
    auto Data=MakeShared<FJsonObject>();
    if (Action.ActionId.IsValid()) Data->SetStringField(TEXT("action_id"),Action.ActionId.ToString());
    Data->SetStringField(TEXT("rule_instance"),RuleInstance.ToString());
    Data->SetStringField(TEXT("rule_effect"),(Instance?Instance->EffectId:DomainRule->Definition.Effect.EffectId).ToString());
    if (DomainRule)
    {
        Data->SetStringField(TEXT("domain_core_id"),DomainRule->SourceCoreId.ToString());
        Data->SetStringField(TEXT("domain_power_id"),DomainRule->SourcePowerId.ToString());
    }
    Data->SetStringField(TEXT("incoming_effect"),IncomingEffect.ToString());
    Data->SetStringField(TEXT("before_exact"),Before.ToExactString());
    Data->SetStringField(TEXT("after_exact"),After.ToExactString());
    Data->SetBoolField(TEXT("damage_became_healing"),Healing);
    FOGCombatLogEvent Event; Event.Type=EOGCombatLogEventType::RuleResolved;
    Event.SourceUnitId=Action.SourceUnitId; Event.TargetUnitId=Target; Event.SkillId=Action.SkillId;
    if (!FJsonSerializer::Serialize(Data,TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    { Error=TEXT("Cannot retain the actual Authority conflict result."); return false; }
    const int64 Sequence=Log.GetNextSequence(); Log.Append(MoveTemp(Event));
    QueueTriggerEvent(TEXT("OnRuleResolved"),Action.SourceUnitId,Target,Action.SkillId,Sequence);
    return true;
}
