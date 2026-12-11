#include "Combat/OGTurnBattle.h"

bool FOGTurnBattle::ResolveNativeDamageRedirection(const FOGCombatUnitState& Source,const FOGCombatUnitState& Target,
    const FOGContentId& Skill,EOGBaseDamageType Type,const FOGRulePriority& Priority,const FOGLargeNumber& Amount,
    EOGNativeDamageSplitStage Stage,bool bAuthoredHpLoss,FNativeDamageRedirect& Out,FString& Error) const
{
    Out={}; Out.Basis=Amount; Out.Retained=Amount;
    if (Amount.IsZero()) return true;
    if (!Amount.HasValidExactEncoding() || Amount.GetSign()<0 || Stage==EOGNativeDamageSplitStage::Unspecified)
    { Error=TEXT("Damage redirection requires an exact incoming consequence and authored settlement stage."); return false; }
    FOGRulePriority Incoming=Priority;
    if (!Incoming.SourceRuleId.IsValid()) Incoming.SourceRuleId=Skill;
    const FOGNativeEffectDefinition* Selected=nullptr;
    const auto Consider=[&](const FOGNativeEffectDefinition& Definition,const FOGEntityId& InstanceId,const FOGEntityId& RecipientId)
    {
        if (Definition.Mechanic!=EOGNativeEffectMechanic::RuleModifier ||
            FOGRulePriority::Compare(Definition.Effect.RulePriority,Incoming)<0) return true;
        const auto* Recipient=FindUnit(RecipientId);
        if (!Recipient || !Recipient->IsAlive() || RecipientId==Target.UnitEntityId || NativeDamageRecipientPath.Contains(RecipientId)) return true;
        for (int32 Index=0;Index<Definition.Rules.Num();++Index)
        {
            const auto& Rule=Definition.Rules[Index];
            if (Rule.Response!=EOGNativeRuleResponse::RedirectDamage || Rule.RedirectStage!=Stage ||
                (!Rule.IncomingSkills.IsEmpty() && !Rule.IncomingSkills.Contains(Skill)) ||
                (Rule.bRedirectRequiresSameTeam && Recipient->TeamIndex!=Target.TeamIndex) ||
                (Rule.bRedirectRecipientMustAct && !Recipient->CanAct()) ||
                (!Recipient->IsLivingFieldTarget() && !(Rule.bAllowReserveRedirectRecipient && Recipient->Presence==EOGCombatPresence::Reserve))) continue;
            const bool Matches=Rule.DamageScope==EOGNativeRuleDamageScope::AllExplicit ||
                (bAuthoredHpLoss?Rule.DamageScope==EOGNativeRuleDamageScope::AuthoredHpLoss:
                    (Rule.DamageScope==EOGNativeRuleDamageScope::Physical && Type==EOGBaseDamageType::Physical) ||
                    (Rule.DamageScope==EOGNativeRuleDamageScope::TrueDamage && Type==EOGBaseDamageType::TrueDamage));
            if (!Matches) continue;
            bool Eligible=false;
            if (!EvaluateNativeMechanicalCondition(Rule.Condition,Source,Target,Eligible,Error)) return false;
            if (!Eligible) continue;
            if (!EvaluateNativeMechanicalCondition(Rule.RedirectRecipientCondition,Target,*Recipient,Eligible,Error)) return false;
            if (!Eligible) continue;
            FOGNativeRuleBudgetState Budget; FString BudgetKey;
            if (!ReadNativeRuleBudget(Target.UnitEntityId,InstanceId,Index,Budget,BudgetKey,Eligible,Error)) return false;
            if (!Eligible) continue;
            const auto Basis=Stage==EOGNativeDamageSplitStage::NominalHp && FOGLargeNumber::Compare(Amount,Target.CurrentHp)>0?
                Target.CurrentHp:Amount;
            auto Shared=Rule.RedirectBps==10000?Basis:Rule.RedirectBps>0?
                FOGLargeNumber::ScaleByBasisPoints(Basis,Rule.RedirectBps):Rule.RedirectAmount;
            if (FOGLargeNumber::Compare(Shared,Basis)>0) Shared=Basis;
            if (Shared.GetSign()<=0) continue;
            FOGLargeNumber Retained;
            if (!FOGLargeNumber::TrySubtract(Basis,Shared,Retained) || Retained.GetSign()<0)
            { Error=TEXT("The authored shared fraction and retained damage cannot be represented without creating or losing damage."); return false; }
            const int32 Order=Selected?FOGRulePriority::Compare(Definition.Effect.RulePriority,Selected->Effect.RulePriority):1;
            if (!Selected || Order>0 || (Order==0 && (InstanceId.ToString()<Out.RuleInstanceId.ToString() ||
                (InstanceId==Out.RuleInstanceId && Index<Out.RuleIndex))))
            {
                Selected=&Definition; Out.RecipientId=RecipientId; Out.RuleInstanceId=InstanceId; Out.RuleIndex=Index;
                Out.Basis=Basis; Out.Shared=MoveTemp(Shared); Out.Retained=MoveTemp(Retained);
            }
        }
        return true;
    };
    for (const auto& Instance:Target.NativeEffects)
    {
        const auto* Definition=NativeEffectDefinitions.Find(Instance.EffectId);
        if (!Definition) { Error=TEXT("A protection source lost its admitted exact effect."); return false; }
        if (!Consider(*Definition,Instance.InstanceId,Instance.SourceUnitId)) return false;
    }
    if (const auto* Contextual=DomainRuleProjections.Find(Target.UnitEntityId))
        for (const auto& Rule:*Contextual) if (!Consider(Rule.Definition,Rule.InstanceId,Rule.SourceUnitId)) return false;
    if (const auto* Contextual=FieldRuleProjections.Find(Target.UnitEntityId))
        for (const auto& Rule:*Contextual) if (!Consider(Rule.Definition,Rule.InstanceId,Rule.SourceUnitId)) return false;
    return true;
}

bool FOGTurnBattle::ApplyNativeDamageRedirection(const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Source,
    const FOGEntityId& TargetId,EOGBaseDamageType Type,const FOGRulePriority& Priority,FOGLargeNumber& Amount,
    EOGNativeDamageSplitStage Stage,bool bPeriodic,bool bAuthoredHpLoss,FString& Error)
{
    const auto* Target=FindUnit(TargetId);
    if (!Target) { Error=TEXT("Damage sharing lost its actual protected participant."); return false; }
    FNativeDamageRedirect Redirect;
    if (!ResolveNativeDamageRedirection(Source,*Target,Action.SkillId,Type,Priority,Amount,Stage,bAuthoredHpLoss,Redirect,Error)) return false;
    if (!Redirect.RecipientId.IsValid()) return true;
    if (!RecordNativeRuleResolution(Action,TargetId,Redirect.RuleInstanceId,{},Redirect.Basis,Redirect.Retained,false,
        Error,Redirect.RuleIndex,Redirect.RecipientId,Redirect.Shared,Stage)) return false;
    // The real recipient settles through the same engine, without new contact
    // rolls or an attacker-stat rewrite. The current path prevents returning
    // a packet to an earlier recipient; that packet then remains on its current
    // recipient instead of being erased by a cycle.
    if (!ApplyNativeDamageWithRules(Action,Source,Redirect.RecipientId,Redirect.Shared,Type,Priority,Error,bPeriodic,nullptr,bAuthoredHpLoss)) return false;
    Amount=MoveTemp(Redirect.Retained); return true;
}
