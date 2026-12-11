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
    FOGEntityId& RuleInstance,FString& Error,bool bAuthoredHpLoss,int32* RuleIndex,bool bSurvivalStage) const
{
    Resolved=Amount; ConvertsToHealing=false; RuleInstance={};
    if (RuleIndex) *RuleIndex=INDEX_NONE;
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
            if (Rule.Response==EOGNativeRuleResponse::PreventEffect || Rule.Response==EOGNativeRuleResponse::RedirectDamage ||
                (Rule.Response==EOGNativeRuleResponse::PreserveNominalHp)!=bSurvivalStage ||
                (!Rule.IncomingSkills.IsEmpty() && !Rule.IncomingSkills.Contains(Skill)) ||
                !MatchesDamage) continue;
            if (Rule.Response==EOGNativeRuleResponse::CapDamage && FOGLargeNumber::Compare(Amount,
                FOGLargeNumber::ScaleByBasisPoints(Target.Stats.MaxHp,Rule.DamageCapMaxHpBps))<=0) continue;
            if (bSurvivalStage)
            {
                FOGLargeNumber Allowed;
                if (!FOGLargeNumber::TrySubtract(Target.CurrentHp,Rule.NominalHpFloor,Allowed))
                { Error=TEXT("The authored nominal vitality floor cannot be represented."); return false; }
                if (Allowed.GetSign()<0) Allowed={};
                if (FOGLargeNumber::Compare(Amount,Allowed)<=0) continue;
            }
            FOGNativeRuleBudgetState Budget; FString BudgetKey; bool Available=false;
            if (!ReadNativeRuleBudget(Target.UnitEntityId,InstanceId,Index,Budget,BudgetKey,Available,Error)) return false;
            if (!Available) continue;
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
    if (const auto* Contextual=FieldRuleProjections.Find(Target.UnitEntityId))
        for (const auto& Rule:*Contextual) if (!Consider(Rule.Definition,Rule.InstanceId)) return false;
    if (!Selected) return true;
    if (RuleIndex) *RuleIndex=SelectedRule;
    const auto& Rule=Selected->Rules[SelectedRule];
    if (Rule.Response==EOGNativeRuleResponse::PreventDamage) Resolved={};
    else if (Rule.Response==EOGNativeRuleResponse::CapDamage)
        Resolved=FOGLargeNumber::ScaleByBasisPoints(Target.Stats.MaxHp,Rule.DamageCapMaxHpBps);
    else if (Rule.Response==EOGNativeRuleResponse::PreserveNominalHp)
    {
        if (!FOGLargeNumber::TrySubtract(Target.CurrentHp,Rule.NominalHpFloor,Resolved))
        { Error=TEXT("The exact remaining nominal HP above the protection floor cannot be represented."); return false; }
        if (Resolved.GetSign()<0) Resolved={};
    }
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
    if (Amount.IsZero()) return true;
    auto Path=NativeDamageRecipientPath; Path.Add(TargetId);
    TGuardValue<TArray<FOGEntityId>> RouteScope(NativeDamageRecipientPath,MoveTemp(Path));
    FOGLargeNumber Consequence; bool Healing=false; FOGEntityId RuleInstance; int32 RuleIndex=INDEX_NONE;
    if (!ResolveNativeDamageRules(Source,*Target,Action.SkillId,Type,Priority,Amount,Consequence,Healing,RuleInstance,Error,bAuthoredHpLoss,&RuleIndex)) return false;
    if (RuleInstance.IsValid() && (Healing || !(Amount==Consequence)) &&
        !RecordNativeRuleResolution(Action,TargetId,RuleInstance,IncomingEffect,Amount,Consequence,Healing,Error,RuleIndex)) return false;
    if (Consequence.IsZero()) return true;
    if (Healing) return ApplyHealingMutating(Source.UnitEntityId,TargetId,Consequence,Action.SkillId,Error);
    if (!ApplyNativeDamageRedirection(Action,Source,TargetId,Type,Priority,Consequence,
        EOGNativeDamageSplitStage::BeforeBarriers,bPeriodic,bAuthoredHpLoss,Error)) return false;
    if (Consequence.IsZero()) return true;
    TOptional<FNativeDamageRuleContext> Context;
    Context.Emplace(); Context->Action=Action; Context->Source=Source; Context->TargetId=TargetId;
    Context->Type=Type; Context->Priority=Priority; Context->bAuthoredHpLoss=bAuthoredHpLoss;
    TGuardValue<TOptional<FNativeDamageRuleContext>> DamageScope(NativeDamageRuleContext,MoveTemp(Context));
    return ApplyDamageMutating(Source.UnitEntityId,TargetId,Consequence,Action.SkillId,Error,bPeriodic,ExactHpLoss);
}

bool FOGTurnBattle::ResolveNativeEffectRules(const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Target,
    const FOGNativeEffectDefinition& Incoming,bool& Prevented,FOGEntityId& RuleInstance,FString& Error,int32* RuleIndex) const
{
    Prevented=false; RuleInstance={};
    if (RuleIndex) *RuleIndex=INDEX_NONE;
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
            FOGNativeRuleBudgetState Budget; FString BudgetKey; bool Available=false;
            if (!ReadNativeRuleBudget(Target.UnitEntityId,InstanceId,Index,Budget,BudgetKey,Available,Error)) return false;
            if (!Available) continue;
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
    if (const auto* Contextual=FieldRuleProjections.Find(Target.UnitEntityId))
        for (const auto& Rule:*Contextual) if (!Consider(Rule.Definition,Rule.InstanceId)) return false;
    Prevented=Selected!=nullptr;
    if (RuleIndex) *RuleIndex=SelectedRule;
    return true;
}

bool FOGTurnBattle::RecordNativeRuleResolution(const FOGResolvedCombatAction& Action,const FOGEntityId& Target,
    const FOGEntityId& RuleInstance,const FOGContentId& IncomingEffect,const FOGLargeNumber& Before,
    const FOGLargeNumber& After,bool Healing,FString& Error,int32 RuleIndex,const FOGEntityId& RedirectRecipient,
    const FOGLargeNumber& Redirected,EOGNativeDamageSplitStage RedirectStage)
{
    if (!RuleInstance.IsValid() || !Log.CanAppend())
    { Error=TEXT("A resolved rule requires its actual active instance and durable sequence."); return false; }
    const auto* Holder=FindUnit(Target);
    const auto* Instance=Holder?Holder->NativeEffects.FindByPredicate([&](const auto& I){return I.InstanceId==RuleInstance;}):nullptr;
    const auto* DomainRule=FindNativeContextualRule(Target,RuleInstance);
    if (!Instance && !DomainRule) { Error=TEXT("The winning rule instance is no longer present."); return false; }
    FOGNativeRuleBudgetState Budget; FString BudgetKey; bool Available=false;
    if (!ReadNativeRuleBudget(Target,RuleInstance,RuleIndex,Budget,BudgetKey,Available,Error) || !Available ||
        !ConsumeNativeRuleBudget(Target,RuleInstance,RuleIndex,Error)) return false;
    auto Data=MakeShared<FJsonObject>();
    if (Action.ActionId.IsValid()) Data->SetStringField(TEXT("action_id"),Action.ActionId.ToString());
    Data->SetStringField(TEXT("rule_instance"),RuleInstance.ToString());
    Data->SetStringField(TEXT("rule_effect"),(Instance?Instance->EffectId:DomainRule->Definition.Effect.EffectId).ToString());
    Data->SetNumberField(TEXT("rule_index"),RuleIndex);
    Data->SetStringField(TEXT("rule_owner"),Budget.SourceId.ToString());
    Data->SetStringField(TEXT("rule_budget"),Budget.Terms.BudgetId.ToString());
    Data->SetNumberField(TEXT("rule_response"),static_cast<int32>(Budget.Terms.Response));
    if (!BudgetKey.IsEmpty())
    {
        const auto& Used=NativeRuleBudgets.FindChecked(BudgetKey);
        Data->SetStringField(TEXT("rule_encounter_uses_exact"),LexToString(Used.EncounterUses));
        Data->SetStringField(TEXT("rule_owner_epoch_exact"),LexToString(Used.Epoch));
        Data->SetStringField(TEXT("rule_epoch_uses_exact"),LexToString(Used.EpochUses));
    }
    if (DomainRule && DomainRule->SourceFieldInstanceId.IsValid())
    {
        Data->SetStringField(TEXT("field_instance_id"),DomainRule->SourceFieldInstanceId.ToString());
        Data->SetStringField(TEXT("field_id"),DomainRule->SourcePowerId.ToString());
    }
    else if (DomainRule)
    {
        Data->SetStringField(TEXT("domain_core_id"),DomainRule->SourceCoreId.ToString());
        Data->SetStringField(TEXT("domain_power_id"),DomainRule->SourcePowerId.ToString());
    }
    Data->SetStringField(TEXT("incoming_effect"),IncomingEffect.ToString());
    Data->SetStringField(TEXT("before_exact"),Before.ToExactString());
    Data->SetStringField(TEXT("after_exact"),After.ToExactString());
    Data->SetBoolField(TEXT("damage_became_healing"),Healing);
    if (RedirectRecipient.IsValid())
    {
        Data->SetStringField(TEXT("redirect_recipient"),RedirectRecipient.ToString());
        Data->SetStringField(TEXT("redirected_amount_exact"),Redirected.ToExactString());
        Data->SetNumberField(TEXT("redirect_stage"),static_cast<int32>(RedirectStage));
    }
    FOGCombatLogEvent Event; Event.Type=EOGCombatLogEventType::RuleResolved;
    Event.SourceUnitId=Action.SourceUnitId; Event.TargetUnitId=Target; Event.SkillId=Action.SkillId;
    if (!FJsonSerializer::Serialize(Data,TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    { Error=TEXT("Cannot retain the actual Authority conflict result."); return false; }
    const int64 Sequence=Log.GetNextSequence(); Log.Append(MoveTemp(Event));
    QueueTriggerEvent(TEXT("OnRuleResolved"),Action.SourceUnitId,Target,Action.SkillId,Sequence);
    if (RedirectRecipient.IsValid() && Redirected.GetSign()>0)
        QueueTriggerEvent(TEXT("OnDamageRedirected"),Action.SourceUnitId,Target,Action.SkillId,Sequence);
    return true;
}
