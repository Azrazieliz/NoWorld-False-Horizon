#include "Combat/OGNativeCombatPassive.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Effects/OGNativeCombatEffect.h"
#include "Combat/OGNativeCombatField.h"
#include "Combat/OGNativeFieldEventEvidence.h"
#include "Combat/OGCombatResourceDefinition.h"

bool OGNativePassivePredicates::IsSupported(FName Name)
{
    return OGNativeFieldEventEvidence::IsPredicate(Name) || Name==TEXT("owner_is_source") || Name==TEXT("owner_is_target") ||
        Name==TEXT("source_is_enemy") || Name==TEXT("target_is_enemy") ||
        Name==TEXT("source_is_ally") || Name==TEXT("target_is_ally") ||
        Name==TEXT("owner_hp_at_most_bps") || Name==TEXT("owner_hp_at_least_bps") ||
        Name==TEXT("skill_is") || Name==TEXT("owner_in_reserve") ||
        Name==TEXT("owner_has_effect") || Name==TEXT("owner_has_effect_family") ||
        Name==TEXT("source_has_effect") || Name==TEXT("target_has_effect") ||
        Name==TEXT("team_identity_count_at_least") ||
        Name==TEXT("rule_owner_is_owner") || Name==TEXT("redirect_recipient_is_owner") ||
        Name==TEXT("rule_effect_is") || Name==TEXT("rule_budget_is") ||
        Name==TEXT("event_magnitude_at_least") || Name==TEXT("event_magnitude_at_most") ||
        Name==TEXT("event_magnitude_at_least_owner_max_hp_bps") || Name==TEXT("event_magnitude_at_most_owner_max_hp_bps") ||
        Name==TEXT("owner_resource_at_least") || Name==TEXT("owner_resource_at_most");
}
bool FOGNativePassiveSpecification::MatchesSource(const FOGCombatUnitState& Unit) const
{
    return (IdentityId.IsEmpty() || IdentityId==Unit.IdentityId) &&
        (VersionId.IsEmpty() || VersionId==Unit.SkillSet.CurrentForm) &&
        Unit.SkillSet.PassiveSkills.Contains(PassiveSkillId) && !Unit.SkillSet.HasDuplicateSkills();
}
bool FOGNativePassiveSpecification::Validate(FString& Error) const
{
    Error.Reset();
    if (!PassiveSkillId.IsValid() || (!IdentityId.IsEmpty() && !IdentityId.IsValid()) ||
        (!VersionId.IsEmpty() && !VersionId.IsValid()) || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        Triggers.IsEmpty() || PassiveSkillId.Value.StartsWith(TEXT("diagnostic:")) ||
        IdentityId.Value.StartsWith(TEXT("diagnostic:")) || VersionId.Value.StartsWith(TEXT("diagnostic:")))
    { Error=TEXT("Passive requires sourced mechanics and a valid shared skill/scope."); return false; }
    TSet<FOGContentId> Ids;
    for (const auto& Rule:Triggers)
    {
        const auto& T=Rule.Trigger;
        const bool Event=T.EventType==TEXT("OnBattleStart") || T.EventType==TEXT("OnDefeat") ||
            T.EventType==TEXT("OnEntry") || T.EventType==TEXT("OnEnterReserve") ||
            T.EventType==TEXT("OnDamageDealt") || T.EventType==TEXT("OnDamageReceived") ||
            T.EventType==TEXT("OnBarrierAbsorbed") || T.EventType==TEXT("OnOverhealBarrierGranted") ||
            T.EventType==TEXT("OnHealingApplied") || T.EventType==TEXT("OnActionResolved") || T.EventType==TEXT("OnOwnerActionEnd") ||
            T.EventType==TEXT("OnEffectApplied") || T.EventType==TEXT("OnEffectRemoved") ||
            T.EventType==TEXT("OnEffectTicked") || T.EventType==TEXT("OnEffectResisted") ||
            T.EventType==TEXT("OnResourceChanged") || T.EventType==TEXT("OnRuleResolved") || T.EventType==TEXT("OnDamageRedirected") ||
            OGNativeFieldEventEvidence::IsEvent(T.EventType);
        const bool FieldTarget=Rule.Target==EOGNativeReactionTarget::FieldOwner ||
            Rule.Target==EOGNativeReactionTarget::FieldParticipant || Rule.Target==EOGNativeReactionTarget::FieldAnchor;
        if (!T.TriggerId.IsValid() || T.TriggerId.Value.StartsWith(TEXT("diagnostic:")) || Ids.Contains(T.TriggerId) || !Event || T.ActionIds.IsEmpty() ||
            Rule.MaximumActivationsPerRoot<1 || Rule.MaximumActivationsPerOwnerAction<0 || Rule.Priority<1 ||
            static_cast<uint8>(Rule.Target)>static_cast<uint8>(EOGNativeReactionTarget::FieldAnchor) ||
            (Rule.Target==EOGNativeReactionTarget::RedirectRecipient && T.EventType!=TEXT("OnDamageRedirected")) ||
            (FieldTarget && !OGNativeFieldEventEvidence::IsEvent(T.EventType)) ||
            Rule.Unavailable==EOGNativeReactionUnavailable::Unspecified ||
            static_cast<uint8>(Rule.Unavailable)>static_cast<uint8>(EOGNativeReactionUnavailable::RejectRootAction))
        { Error=TEXT("Passive trigger requires a supported event, distinct ID, actions, explicit finite activation limit and unavailable policy."); return false; }
        Ids.Add(T.TriggerId); TSet<FOGContentId> Actions;
        for (const auto& Id:T.ActionIds)
        {
            if (!Id.IsValid() || Id.Value.StartsWith(TEXT("diagnostic:")) || Actions.Contains(Id)) { Error=TEXT("Passive actions must have distinct registered ability IDs."); return false; }
            Actions.Add(Id);
        }
        TSet<FOGContentId> Specialized;
        for (const auto& Id:Rule.SpecializedActionIds)
        {
            if (!IdentityId.IsValid() || !VersionId.IsValid() || !Actions.Contains(Id) || Specialized.Contains(Id))
            { Error=TEXT("Specialized passive actions require exact source scope and a unique declared trigger action."); return false; }
            Specialized.Add(Id);
        }
        for (const auto& C:T.Conditions)
        {
            if (OGNativeFieldEventEvidence::IsPredicate(C.Predicate))
            {
                if (!OGNativeFieldEventEvidence::ValidateCondition(C,T.EventType,Error)) return false;
                continue;
            }
            const bool Hp=C.Predicate==TEXT("owner_hp_at_most_bps") || C.Predicate==TEXT("owner_hp_at_least_bps");
            const bool Effect=C.Predicate==TEXT("owner_has_effect") || C.Predicate==TEXT("owner_has_effect_family") ||
                C.Predicate==TEXT("source_has_effect") || C.Predicate==TEXT("target_has_effect");
            const bool Composition = C.Predicate == TEXT("team_identity_count_at_least");
            const bool Resource=C.Predicate==TEXT("owner_resource_at_least") || C.Predicate==TEXT("owner_resource_at_most");
            const bool Receipt=C.Predicate==TEXT("event_magnitude_at_least") || C.Predicate==TEXT("event_magnitude_at_most") ||
                C.Predicate==TEXT("event_magnitude_at_least_owner_max_hp_bps") || C.Predicate==TEXT("event_magnitude_at_most_owner_max_hp_bps");
            EOGNativeReactionMagnitude Magnitude=EOGNativeReactionMagnitude::Unspecified;
            const bool Content=Effect || C.Predicate==TEXT("skill_is") || Composition || Resource ||
                C.Predicate==TEXT("rule_effect_is") || C.Predicate==TEXT("rule_budget_is");
            const bool OwnerOnly=C.Predicate==TEXT("owner_has_effect") || C.Predicate==TEXT("owner_has_effect_family");
            if (!OGNativePassivePredicates::IsSupported(C.Predicate) || (Receipt?
                    (!OGNativeReactionEvidence::FromName(C.NameOperand,Magnitude) ||
                     !OGNativeReactionEvidence::Supports(Magnitude,T.EventType) || C.IntegerOperand<0):!C.NameOperand.IsNone()) ||
                (!Hp && !Composition && !Resource && !Receipt && C.IntegerOperand!=0) || (!Content && !C.ContentOperand.IsEmpty()) ||
                (Resource && C.IntegerOperand<0) ||
                (Hp && (C.IntegerOperand<0 || C.IntegerOperand>10000)) ||
                (Composition && (C.IntegerOperand < 1 || C.IntegerOperand > FOGTurnTeamState::MaxRosterSize)) ||
                (Content && !C.ContentOperand.IsValid()) ||
                (T.EventType==TEXT("OnBattleStart") && !Hp && !OwnerOnly && !Composition && !Resource && C.Predicate!=TEXT("owner_in_reserve")))
            { Error=TEXT("Passive condition is unsupported, invalid or requires context absent from BattleStart."); return false; }
        }
    }
    return true;
}
UOGNativeCombatPassive::UOGNativeCombatPassive() { System=TEXT("passive"); }
bool UOGNativeCombatPassive::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("passive") || DefinitionId!=Specification.PassiveSkillId)
    { Error=TEXT("Passive definition key mismatch."); return false; }
    return Specification.Validate(Error);
}
void UOGNativeCombatPassive::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    Specification.CollectRequiredDefinitions(Out);
}
void FOGNativePassiveSpecification::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    for (const auto& Rule:Triggers) for (const auto& Condition:Rule.Trigger.Conditions)
    {
        FName System;
        if (Condition.Predicate==TEXT("event_field_is")) System=UOGNativeCombatFieldDefinition::SystemId();
        else if (Condition.Predicate==TEXT("owner_has_effect") || Condition.Predicate==TEXT("source_has_effect") ||
            Condition.Predicate==TEXT("target_has_effect") || Condition.Predicate==TEXT("rule_effect_is")) System=TEXT("effect");
        else if (Condition.Predicate==TEXT("owner_resource_at_least") || Condition.Predicate==TEXT("owner_resource_at_most")) System=TEXT("combat_resource");
        if (!System.IsNone())
        {
            FOGDefinitionReference Ref; Ref.System=System; Ref.Id=Condition.ContentOperand;
            if (!Out.ContainsByPredicate([&](const auto& Existing){return Existing.System==Ref.System && Existing.Id==Ref.Id;})) Out.Add(Ref);
        }
        // Family IDs, skill-history IDs, team Identity selectors and budget
        // keys are observations, not fabricated executable asset references.
    }
    for (const auto& Rule:Triggers) for (const auto& Action:Rule.Trigger.ActionIds)
    {
        // A character depends on its passive. A specialized compiled adapter
        // is not a reverse data-asset dependency on that same character.
        if (Rule.SpecializedActionIds.Contains(Action)) continue;
        FOGDefinitionReference Ref; Ref.System=TEXT("ability"); Ref.Id=Action;
        if (!Out.ContainsByPredicate([&](const auto& R){return R.System==Ref.System && R.Id==Ref.Id;}))
            Out.Add(Ref);
    }
}
bool UOGNativeCombatPassive::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    return Specification.ValidateResolvedReferences(Resolve,Error);
}
bool FOGNativePassiveSpecification::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error,
    const FOGNativePassiveAbilityResolver& ResolveAbility) const
{
    TArray<FOGDefinitionReference> Required; CollectRequiredDefinitions(Required);
    for (const auto& Ref:Required)
    {
        if (Ref.System==UOGNativeCombatFieldDefinition::SystemId())
        {
            const auto* Field=Cast<UOGNativeCombatFieldDefinition>(Resolve(Ref.System,Ref.Id));
            if (!Field || !Field->ValidateDefinition(Error) || Field->Specification.FieldId!=Ref.Id)
            { if (Error.IsEmpty()) Error=TEXT("A field-event predicate requires its exact installed field definition."); return false; }
        }
        else if (Ref.System==TEXT("effect"))
        {
            const auto* Effect=Cast<UOGNativeCombatEffect>(Resolve(Ref.System,Ref.Id));
            if (!Effect || !Effect->ValidateDefinition(Error) || Effect->Specification.Effect.EffectId!=Ref.Id)
            { if (Error.IsEmpty()) Error=TEXT("A passive effect predicate requires its exact installed mechanical definition."); return false; }
        }
        else if (Ref.System==TEXT("combat_resource"))
        {
            const auto* Resource=Cast<UOGCombatResourceDefinition>(Resolve(Ref.System,Ref.Id));
            if (!Resource || !Resource->ValidateDefinition(Error) || Resource->Specification.ResourceId!=Ref.Id)
            { if (Error.IsEmpty()) Error=TEXT("A passive resource predicate requires its exact installed meter definition."); return false; }
        }
    }
    for (const auto& Rule:Triggers) for (const auto& Id:Rule.Trigger.ActionIds)
    {
        if (Rule.SpecializedActionIds.Contains(Id))
        {
            const auto* M=FOGNativeCombatMechanisms::FindForSkill(IdentityId,VersionId,Id);
            if (!M || !M->AdmitsReaction(Id) || M->Claims(PassiveSkillId))
            { Error=TEXT("A specialized reaction requires its exact installed character kit and admitted native adapter."); return false; }
        }
        else
        {
            const auto* Ability=ResolveAbility?ResolveAbility(Id):nullptr;
            if (!Ability)
            {
                const auto* Asset=Cast<UOGNativeCombatAbility>(Resolve(TEXT("ability"),Id));
                if (!Asset || !Asset->ValidateInstalled(Error))
                { if (Error.IsEmpty()) Error=TEXT("Every shared passive action requires an installed or canonically derived native ability."); return false; }
                Ability=&Asset->Definition;
            }
            if (Ability->SkillId!=Id || !Ability->Validate(Error)) return false;
            for (const auto& Packet:Ability->Packets) for (const auto& Scale:Packet.Scaling)
                if (Scale.IsReactionScale() && !OGNativeReactionEvidence::Supports(Scale.ReactionMagnitude,Rule.Trigger.EventType))
                { Error=TEXT("A shared reaction packet requires a quantity absent from its authored trigger event."); return false; }
            for (const auto& Operation:Ability->Effects)
            {
                if (!Operation.IsEffectApplication() || (Operation.IsComposedApplication() &&
                    Operation.MagnitudeInheritance==EOGNativeEffectMagnitudeInheritance::SourceSnapshot)) continue;
                const auto* Effect=Cast<UOGNativeCombatEffect>(Resolve(TEXT("effect"),Operation.Id));
                if (!Effect)
                { Error=TEXT("A shared reaction effect requires its actual installed mechanical definition."); return false; }
                if (Effect->Specification.ReactionScalingBps>0 &&
                    !OGNativeReactionEvidence::Supports(Effect->Specification.ReactionMagnitude,Rule.Trigger.EventType))
                { Error=TEXT("A shared reaction effect requires a quantity absent from its authored trigger event."); return false; }
            }
        }
    }
    return true;
}
