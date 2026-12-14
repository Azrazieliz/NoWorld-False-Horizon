#include "Combat/OGNativeKitAdmission.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Progression/OGCharacterVersionTransitionDefinition.h"
#include "UObject/Class.h"
#include "UObject/SoftObjectPath.h"

namespace
{
bool SameKitSnapshot(const FOGResolvedSkillSet& A,const FOGResolvedSkillSet& B)
{ return FOGResolvedSkillSet::StaticStruct()->CompareScriptStruct(&A,&B,0); }
bool ValidEarnedKit(const FOGResolvedSkillSet& Skills)
{
    if (!Skills.CurrentForm.IsValid() || Skills.HasDuplicateSkills()) return false;
    for (const auto* List:{&Skills.ActiveSkills,&Skills.PassiveSkills})
        for (const auto& Id:*List) if (!Id.IsValid()) return false;
    return true;
}
}

bool FOGTurnBattle::CanApplyEarnedKitAdmission(const FOGEntityId& Owner,FString& Error) const
{
    Error.Reset();
    if (!CanBeginRootCombatMutation(Error) || !ValidateCombatSequenceAdmission(Error)) return false;
    const auto* Unit=FindUnit(Owner);
    if (State.Status!=EOGTurnBattleStatus::Running || !Unit || Unit->Presence==EOGCombatPresence::Removed)
    { Error=TEXT("An earned kit requires its actual participant in a running encounter."); return false; }
    if (NativeReactionProof.IsSet() || WorldExecutionProof.IsSet() || NativeRootActivationBudget ||
        NativeDamageRuleContext.IsSet() || !NativeDamageRecipientPath.IsEmpty() || bRefreshingNativeFields ||
        !PendingTriggeredActions.IsEmpty() || !OutstandingTriggeredActionSequences.IsEmpty() ||
        !PendingDefeatedUnitIds.IsEmpty() || TriggerRuntime.HasQueuedActions())
    { Error=TEXT("Earned skills wait until the current action, reactions and succession have settled."); return false; }
    if (GetUnitWorldCast(Owner).IsValid())
    { Error=TEXT("An accepted World cast retains its original kit until that cast ends."); return false; }
    return true;
}

bool FOGTurnBattle::IsNativePassiveCurrentlyOwned(const FOGEntityId& Owner,const FOGContentId& Passive) const
{
    const auto* Unit=FindUnit(Owner);
    return Unit && !Unit->SkillSet.HasDuplicateSkills() && Unit->SkillSet.PassiveSkills.Contains(Passive);
}

bool FOGTurnBattle::AppendNativePassives(const TArray<FOGNativePassiveBinding>& Passives,FString& Error)
{
    TArray<FOGCombatTriggerBinding> Added;
    for (const auto& Binding:Passives)
    {
        const auto* Owner=FindUnit(Binding.OwnerUnitId);
        if (!Owner || !Binding.Specification.Validate(Error) || !Binding.Specification.MatchesSource(*Owner) ||
            FOGNativeCombatMechanisms::FindForSkill(*Owner,Binding.Specification.PassiveSkillId))
        { if (Error.IsEmpty()) Error=TEXT("An earned passive requires its exact current participant and compatible shared source."); return false; }
        for (const auto& Rule:Binding.Specification.Triggers)
        {
            for (const auto& Action:Rule.Trigger.ActionIds)
            {
                const auto* Mechanism=FOGNativeCombatMechanisms::FindForSkill(*Owner,Action);
                if (Rule.SpecializedActionIds.Contains(Action)?(!Mechanism || !Mechanism->AdmitsReaction(Action)):Mechanism!=nullptr)
                { Error=TEXT("An earned passive conflicts with the installed specialized/shared reaction authority."); return false; }
            }
            const FString Key=NativePassiveKey(Binding.OwnerUnitId,Rule.Trigger.TriggerId);
            if (const auto* Existing=NativePassiveRules.Find(Key))
            {
                if (Existing->OwnerUnitId!=Binding.OwnerUnitId || Existing->PassiveSkillId!=Binding.Specification.PassiveSkillId ||
                    !FOGNativePassiveTrigger::StaticStruct()->CompareScriptStruct(&Existing->Rule,&Rule,0))
                { Error=TEXT("An earned passive cannot replace a historical trigger or its activation limits."); return false; }
            }
            else
            {
                FNativePassiveRule Native; Native.OwnerUnitId=Binding.OwnerUnitId;
                Native.PassiveSkillId=Binding.Specification.PassiveSkillId; Native.Rule=Rule;
                NativePassiveRules.Add(Key,MoveTemp(Native));
                if (!TryAdvanceNativeAbilityRevision())
                { Error=TEXT("Native passive admission revision exhausted."); return false; }
            }
            FOGCombatTriggerBinding Trigger; Trigger.OwnerUnitId=Binding.OwnerUnitId;
            Trigger.Trigger=Rule.Trigger; Trigger.bAllowReactionOrigin=Rule.bAllowReactionOrigin;
            Added.Add(MoveTemp(Trigger));
            for (const auto& Action:Rule.Trigger.ActionIds)
                NativePassiveActionOwners.Add(NativePassiveKey(Binding.OwnerUnitId,Action));
        }
    }
    return TriggerRuntime.AppendBindings(Added,Error);
}

bool FOGTurnBattle::ApplyEarnedKitAdmission(const FOGNativeEarnedKitAdmission& Admission,FString& Error)
{
    return ApplyPreparedKitAdmission(Admission,nullptr,Error);
}

bool FOGTurnBattle::ApplyPreparedKitAdmission(const FOGNativeEarnedKitAdmission& Admission,
    const UOGCharacterVersionTransitionDefinition* Change,FString& Error)
{
    if (!CanApplyEarnedKitAdmission(Admission.OwnerUnitId,Error)) return false;
    const auto* Before=FindUnit(Admission.OwnerUnitId);
    if (!Before || !SameKitSnapshot(Before->SkillSet,Admission.ExpectedSkills) ||
        Before->EffectiveKitAuthorityJson!=Admission.ExpectedAuthorityJson)
    { Error=TEXT("The earned-kit preparation no longer matches the exact committed source kit."); return false; }
    if (Before->EffectiveKitAuthorityJson.TrimStartAndEnd().IsEmpty())
    { Error=TEXT("A legacy kit without retained admission proof cannot fabricate historical grant authority."); return false; }
    if (!ValidEarnedKit(Admission.Skills) || (!Change && Admission.Skills.CurrentForm!=Before->SkillSet.CurrentForm) ||
        Admission.AuthorityJson.TrimStartAndEnd().IsEmpty())
    { Error=TEXT("Earned admission requires canonical grant evidence for the same existing Identity and Version."); return false; }
    if (Change)
    {
        if (!Change->ValidateDefinition(Error) || Before->IdentityId!=Change->IdentityId ||
            Before->SkillSet.CurrentForm!=Change->FromVersionId || Admission.Skills.CurrentForm!=Change->ToVersionId ||
            !Change->SettledEncounterTerms.ContainsByPredicate([&](const auto& Terms){return Terms.Mode==State.ExecutionMode;}))
        { Error=TEXT("The prepared Version grant lost its exact acquired transition and mode."); return false; }
        const auto* Prior=FOGNativeCombatMechanisms::Find(*Before);
        const auto* Next=FOGNativeCombatMechanisms::Find(Before->IdentityId,Admission.Skills.CurrentForm);
        if ((Prior?Prior->AuthorityId:NAME_None)!=(Next?Next->AuthorityId:NAME_None))
        { Error=TEXT("This change needs an explicit conversion for the retained specialist encounter state."); return false; }
    }
    if (const auto* Mechanism=FOGNativeCombatMechanisms::Find(Before->IdentityId,Admission.Skills.CurrentForm))
        if (!Mechanism->ValidateKit(Admission.Skills,Error)) return false;

    FOGTurnBattle Candidate=*this;
    auto* Owner=Candidate.FindMutableUnit(Admission.OwnerUnitId);
    const bool KitChanged=!SameKitSnapshot(Owner->SkillSet,Admission.Skills) ||
        Owner->EffectiveKitAuthorityJson!=Admission.AuthorityJson;
    if (KitChanged)
    {
        FOGNativeKitAdmissionSnapshot Previous; Previous.Skills=Owner->SkillSet;
        Previous.AuthorityJson=Owner->EffectiveKitAuthorityJson;
        if (Change) Previous.VersionRuleId=Change->DefinitionId;
        Candidate.NativeKitAdmissionHistory.FindOrAdd(Admission.OwnerUnitId).Add(MoveTemp(Previous));
        Owner->SkillSet=Admission.Skills; Owner->EffectiveKitAuthorityJson=Admission.AuthorityJson;
        if (!Candidate.TryAdvanceNativeAbilityRevision())
        { Error=TEXT("Native kit admission revision exhausted."); return false; }
    }
    TSet<FOGContentId> ResourceIds;
    for (const auto& Specification:Admission.Resources)
    {
        if (!Specification.Validate(Error) || ResourceIds.Contains(Specification.ResourceId))
        { if (Error.IsEmpty()) Error=TEXT("Earned-kit resource definitions must be unique and exact."); return false; }
        ResourceIds.Add(Specification.ResourceId);
        const FString Key=NativePassiveKey(Admission.OwnerUnitId,Specification.ResourceId);
        const auto* Meter=Owner->BattleResources.FindByPredicate([&](const auto& Row)
        { return Row.ResourceId==Specification.ResourceId; });
        if (const auto* Existing=Candidate.NativeResourceSpecifications.Find(Key))
        {
            if (!(*Existing==Specification) || !Meter || !Candidate.ValidateNativeResource(*Owner,*Meter,Error))
            { if (Error.IsEmpty()) Error=TEXT("An earned kit cannot resize, refill or replace an admitted resource."); return false; }
            continue;
        }
        if (Meter)
        { Error=TEXT("Earned admission cannot overwrite an unregistered resource meter."); return false; }
        if (!Specification.bHasEarnedAdmissionValue)
        { Error=TEXT("This earned resource is pending its explicit late-acquisition amount: ")+Specification.ResourceId.ToString(); return false; }
        FOGCombatResourceValue Value; Value.ResourceId=Specification.ResourceId; Value.DisplayName=Specification.DisplayName;
        Value.Maximum=Specification.Maximum; Value.Value=Specification.EarnedAdmissionValue;
        Owner->BattleResources.Add(MoveTemp(Value)); Candidate.NativeResourceSpecifications.Add(Key,Specification);
        if (!Candidate.TryAdvanceNativeAbilityRevision())
        { Error=TEXT("Earned resource admission revision exhausted."); return false; }
    }

    // Definitions are appended before consumers. Raw field observation cycles
    // are lawful; the final closure check happens after every field is present.
    for (const auto& Definition:Admission.Effects)
        if (!Candidate.RegisterNativeEffect(Definition,Error)) return false;
    for (const auto& Definition:Admission.Fields)
        if (!Candidate.RegisterNativeField(Definition,Error)) return false;
    for (const auto& Definition:Admission.Effects)
    {
        if ((Definition.RequiresMechanicalCapabilities() && !Candidate.SourceCapabilities) ||
            (Definition.RequiresSpatialWitnesses() && !Candidate.SpatialConditions))
        { Error=TEXT("An earned effect requires its actual installed canonical capability/spatial authority."); return false; }
        TArray<FOGContentId> Effects,Fields;
        Definition.CollectMechanicalEffectReferences(Effects); Definition.CollectFieldReferences(Fields);
        for (const auto& Id:Effects) if (!Candidate.NativeEffectDefinitions.Contains(Id))
        { Error=TEXT("An earned effect has a missing exact mechanical dependency: ")+Id.ToString(); return false; }
        for (const auto& Id:Fields) if (!Candidate.NativeFieldDefinitions.Contains(Id))
        { Error=TEXT("An earned effect has a missing exact field dependency: ")+Id.ToString(); return false; }
    }
    for (const auto& Definition:Admission.Fields)
    {
        if ((Definition.RequiresCapabilities() && !Candidate.SourceCapabilities) ||
            (Definition.RequiresSpatialWitnesses() && !Candidate.SpatialConditions))
        { Error=TEXT("An earned field requires its actual canonical capability/spatial authority."); return false; }
        TArray<FOGContentId> Fields; Definition.CollectFieldReferences(Fields);
        for (const auto& Id:Fields) if (!Candidate.NativeFieldDefinitions.Contains(Id))
        { Error=TEXT("An earned field has a missing exact observation dependency: ")+Id.ToString(); return false; }
    }
    TSet<FOGContentId> PassiveIds;
    for (const auto& Binding:Admission.Passives)
    {
        if (Binding.OwnerUnitId!=Admission.OwnerUnitId || PassiveIds.Contains(Binding.Specification.PassiveSkillId))
        { Error=TEXT("An earned passive closure must name this exact owner once per passive."); return false; }
        PassiveIds.Add(Binding.Specification.PassiveSkillId);
    }
    if (!Candidate.AppendNativePassives(Admission.Passives,Error)) return false;
    const auto CurrentActionOwned=[&Candidate,Owner](const FOGContentId& Skill)
    {
        if (Owner->SkillSet.ActiveSkills.Contains(Skill) || Owner->SkillSet.IsUltimate(Skill)) return true;
        for (const auto& Pair:Candidate.NativePassiveRules)
            if (Pair.Value.OwnerUnitId==Owner->UnitEntityId &&
                Candidate.IsNativePassiveCurrentlyOwned(Owner->UnitEntityId,Pair.Value.PassiveSkillId) &&
                Pair.Value.Rule.Trigger.ActionIds.Contains(Skill)) return true;
        return false;
    };
    for (const auto& Definition:Admission.Abilities)
    {
        if (!Definition.MatchesSource(Owner->IdentityId,Owner->SkillSet.CurrentForm) || !CurrentActionOwned(Definition.SkillId))
        { Error=TEXT("An earned ability requires an actual grant in the new current kit or one of its passive triggers."); return false; }
        if (!Candidate.RegisterNativeAbility(Definition,Error)) return false;
    }
    TArray<FOGContentId> WorldKeys; Admission.WorldAbilities.GetKeys(WorldKeys);
    WorldKeys.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Key:WorldKeys)
    {
        const auto& Specification=Admission.WorldAbilities.FindChecked(Key);
        if (!Specification.Matches(*Owner) || !CurrentActionOwned(Specification.SkillId))
        { Error=TEXT("Earned World staging requires the same actual current source grant."); return false; }
        if (!Candidate.RegisterWorldAbility(Specification,Error,Key)) return false;
    }
    for (const auto& Pair:Admission.AbilityAssetPaths)
    {
        if (!Candidate.NativeAbilities.Contains(Pair.Key) || !FSoftObjectPath(Pair.Value).IsValid())
        { Error=TEXT("An earned direct ability asset must identify its exact admitted native definition."); return false; }
        if (const auto* Previous=Candidate.NativeAbilityAssetPaths.Find(Pair.Key); Previous && *Previous!=Pair.Value)
        { Error=TEXT("An earned kit cannot replace an admitted ability's exact installed asset witness."); return false; }
        Candidate.NativeAbilityAssetPaths.Add(Pair.Key,Pair.Value);
    }

    auto Commands=Owner->SkillSet.ActiveSkills; Commands.Append(Owner->SkillSet.GetUltimateSkills());
    for (const auto& Skill:Commands)
        if (!FOGNativeCombatMechanisms::FindForSkill(*Owner,Skill) && !Candidate.FindNativeAbility(*Owner,Skill))
        { Error=TEXT("The new kit has no actual executor for an earned command: ")+Skill.ToString(); return false; }
    for (const auto& Passive:Owner->SkillSet.PassiveSkills)
        if (!FOGNativeCombatMechanisms::FindForSkill(*Owner,Passive) && !PassiveIds.Contains(Passive))
        { Error=TEXT("The prepared kit is missing the exact source of a current passive: ")+Passive.ToString(); return false; }
    for (const auto& Pair:Candidate.NativePassiveRules)
    {
        if (Pair.Value.OwnerUnitId!=Owner->UnitEntityId ||
            !Candidate.IsNativePassiveCurrentlyOwned(Owner->UnitEntityId,Pair.Value.PassiveSkillId)) continue;
        for (const auto& Action:Pair.Value.Rule.Trigger.ActionIds)
            if (!Candidate.HasAdmittedReactionExecutor(*Owner,Pair.Value.Rule,Action))
            { Error=TEXT("The earned passive has no exact admitted reaction executor: ")+Action.ToString(); return false; }
        for (const auto& Condition:Pair.Value.Rule.Trigger.Conditions)
            if (Condition.Predicate==TEXT("event_field_is") && !Candidate.NativeFieldDefinitions.Contains(Condition.ContentOperand))
            { Error=TEXT("An earned passive's field predicate requires its exact admitted field definition."); return false; }
            else if (Condition.Predicate==TEXT("owner_resource_at_least") || Condition.Predicate==TEXT("owner_resource_at_most"))
            {
                const auto* Meter=Owner->BattleResources.FindByPredicate([&](const auto& Row){return Row.ResourceId==Condition.ContentOperand;});
                if (!Meter || !Candidate.ValidateNativeResource(*Owner,*Meter,Error))
                { if (Error.IsEmpty()) Error=TEXT("An earned passive requires its explicitly admitted owner resource."); return false; }
            }
    }
    if (!Candidate.ValidateCombatSequenceAdmission(Error) ||
        (Change && !Candidate.ValidateMechanismStateClosure(Error))) return false;
    // This source-only transaction deliberately emits no BattleStart, Entry,
    // resource-change or retroactive trigger event. The owning Core observes
    // fields and persists the resulting candidate in its normal transaction.
    // Unrelated accepted World casts, effects, cooldowns and all usage budgets
    // remain the exact values copied from the committed encounter.
    *this=MoveTemp(Candidate);
    return true;
}
