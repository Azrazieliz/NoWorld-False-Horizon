#include "Combat/OGTurnBattle.h"

FString FOGTurnBattle::NativeRuleBudgetKey(const FOGNativeRuleBudgetState& Budget)
{
    FString Key=Budget.Terms.BudgetId.ToString()+TEXT("|source|")+Budget.SourceId.ToString();
    if (Budget.Terms.BudgetScope==EOGNativeRuleBudgetScope::Recipient)
        Key+=TEXT("|recipient|")+Budget.RecipientId.ToString();
    else if (Budget.Terms.BudgetScope==EOGNativeRuleBudgetScope::Instance)
        Key+=TEXT("|instance|")+Budget.InstanceId.ToString();
    return Key;
}

bool FOGTurnBattle::ReadNativeRuleBudget(const FOGEntityId& TargetId,const FOGEntityId& InstanceId,int32 RuleIndex,
    FOGNativeRuleBudgetState& Budget,FString& Key,bool& Available,FString& Error) const
{
    Budget={}; Key.Reset(); Available=false;
    const auto* Target=FindUnit(TargetId);
    const auto* Instance=Target?Target->NativeEffects.FindByPredicate([&](const auto& I){return I.InstanceId==InstanceId;}):nullptr;
    const auto* Contextual=DomainRuleProjections.Find(TargetId);
    const auto* Domain=Contextual?Contextual->FindByPredicate([&](const auto& I){return I.InstanceId==InstanceId;}):nullptr;
    const auto* Definition=Instance?NativeEffectDefinitions.Find(Instance->EffectId):Domain?&Domain->Definition:nullptr;
    if (!Target || !Definition || Definition->Mechanic!=EOGNativeEffectMechanic::RuleModifier || !Definition->Rules.IsValidIndex(RuleIndex))
    { Error=TEXT("Rule budget requires an actual active rule instance and its exact clause."); return false; }
    Budget.Terms=Definition->Rules[RuleIndex];
    Budget.EffectId=Definition->Effect.EffectId; Budget.RuleIndex=RuleIndex;
    Budget.SourceId=Instance?Instance->SourceUnitId:Domain->SourceCoreId;
    Budget.RecipientId=TargetId; Budget.InstanceId=InstanceId;
    const auto& Rule=Budget.Terms;
    if (!Rule.BudgetId.IsValid()) { Available=true; return true; }
    if (Rule.MaximumUsesPerOwnerAction>0)
    {
        Budget.ClockUnitId=Rule.BudgetClock==EOGNativeEffectClock::TargetActions?TargetId:Instance?Budget.SourceId:Domain->SourceUnitId;
        if (!FindUnit(Budget.ClockUnitId))
        { Error=TEXT("An owner-action rule budget must name an actual combat clock; a territorial Core has no invented character turns."); return false; }
        Budget.Epoch=NativeOwnerActionEpochs.FindRef(Budget.ClockUnitId);
    }
    Key=NativeRuleBudgetKey(Budget);
    if (const auto* Previous=NativeRuleBudgets.Find(Key))
    {
        if (Previous->SourceId!=Budget.SourceId || Previous->ClockUnitId!=Budget.ClockUnitId ||
            Previous->Terms.BudgetScope!=Rule.BudgetScope || Previous->Terms.BudgetClock!=Rule.BudgetClock ||
            Previous->Terms.MaximumUsesPerEncounter!=Rule.MaximumUsesPerEncounter ||
            Previous->Terms.MaximumUsesPerOwnerAction!=Rule.MaximumUsesPerOwnerAction || Previous->Epoch>Budget.Epoch)
        { Error=TEXT("Shared rule budget sources disagree on their authored scope, limits or real owner clock."); return false; }
        Budget.EncounterUses=Previous->EncounterUses;
        if (Previous->Epoch==Budget.Epoch) Budget.EpochUses=Previous->EpochUses;
    }
    Available=(Rule.MaximumUsesPerEncounter==0 || Budget.EncounterUses<Rule.MaximumUsesPerEncounter) &&
        (Rule.MaximumUsesPerOwnerAction==0 || Budget.EpochUses<Rule.MaximumUsesPerOwnerAction);
    return true;
}

bool FOGTurnBattle::ConsumeNativeRuleBudget(const FOGEntityId& Target,const FOGEntityId& Instance,int32 RuleIndex,FString& Error)
{
    FOGNativeRuleBudgetState Budget; FString Key; bool Available=false;
    if (!ReadNativeRuleBudget(Target,Instance,RuleIndex,Budget,Key,Available,Error)) return false;
    if (!Available) { Error=TEXT("The selected protection's actual rule budget has been spent."); return false; }
    if (Key.IsEmpty()) return true;
    if (Budget.EncounterUses==MAX_int64 || (Budget.Terms.MaximumUsesPerOwnerAction>0 && Budget.EpochUses==MAX_int64))
    { Error=TEXT("The actual native rule use counter is no longer representable."); return false; }
    ++Budget.EncounterUses;
    if (Budget.Terms.MaximumUsesPerOwnerAction>0) ++Budget.EpochUses;
    NativeRuleBudgets.Add(Key,MoveTemp(Budget)); return true;
}
