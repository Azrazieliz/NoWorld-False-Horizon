#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeReactionEvidence.h"

bool FOGTurnBattle::ResolveNativeReactionMagnitude(const FOGCombatUnitState& Source,const FOGContentId& Skill,
    EOGNativeReactionMagnitude Kind,FOGLargeNumber& Amount,FString& Error) const
{
    Amount={};
    if (!Skill.IsValid() || !HasNativeReactionProof(Source,Skill))
    { Error=TEXT("A receipt-scaled consequence requires the actual outstanding native reaction that owns this skill."); return false; }
    const auto& Proof=NativeReactionProof.GetValue();
    const auto* Event=Log.GetEvents().FindByPredicate([&](const auto& Entry){return Entry.Sequence==Proof.SourceSequence;});
    if (!Event || Proof.SourceSequence<0 || Proof.SourceSequence>=Log.GetNextSequence() ||
        Event->SourceUnitId!=Proof.EventSourceUnitId || Event->TargetUnitId!=Proof.EventTargetUnitId ||
        Event->SkillId!=Proof.EventSkillId)
    { Error=TEXT("The queued reaction lost its exact triggering source, recipient, skill or durable event sequence."); return false; }
    return OGNativeReactionEvidence::Read(*Event,Proof.EventType,Kind,Amount,Error);
}

bool FOGTurnBattle::CollectNativeReactionInputs(const FOGNativeAbilityDefinition& Definition,
    TArray<EOGNativeReactionMagnitude>& Inputs,FString& Error) const
{
    Inputs.Reset();
    for (const auto& Packet:Definition.Packets) for (const auto& Scale:Packet.Scaling)
        if (Scale.IsReactionScale()) Inputs.AddUnique(Scale.ReactionMagnitude);
    for (const auto& Operation:Definition.Effects)
    {
        if (!Operation.IsEffectApplication() || (Operation.IsComposedApplication() &&
            Operation.MagnitudeInheritance==EOGNativeEffectMagnitudeInheritance::SourceSnapshot)) continue;
        const auto* Effect=NativeEffectDefinitions.Find(Operation.Id);
        if (!Effect) { Error=TEXT("A reaction input references an effect without admitted mechanical authority."); return false; }
        if (Effect->ReactionScalingBps>0) Inputs.AddUnique(Effect->ReactionMagnitude);
    }
    return true;
}

bool FOGTurnBattle::ValidateNativeReactionInputDefinitions(const FOGCombatUnitState& Source,
    const FOGNativeAbilityDefinition& Definition,FString& Error) const
{
    TArray<EOGNativeReactionMagnitude> Inputs;
    if (!CollectNativeReactionInputs(Definition,Inputs,Error)) return false;
    if (Inputs.IsEmpty()) return true;
    bool HasTrigger=false;
    for (const auto& Pair:NativePassiveRules)
    {
        const auto& Registered=Pair.Value;
        if (Registered.OwnerUnitId!=Source.UnitEntityId || !Registered.Rule.Trigger.ActionIds.Contains(Definition.SkillId)) continue;
        HasTrigger=true;
        for (const auto Input:Inputs)
            if (!OGNativeReactionEvidence::Supports(Input,Registered.Rule.Trigger.EventType))
            { Error=TEXT("A native reaction's authored event cannot supply the exact quantity required by its action."); return false; }
    }
    if (!HasTrigger)
    { Error=TEXT("Receipt-scaled abilities require an admitted actual passive trigger; ordinary ownership is not causal evidence."); return false; }
    return true;
}

bool FOGTurnBattle::ValidateNativeReactionInputs(const FOGCombatUnitState& Source,const FOGNativeAbilityDefinition& Definition,
    FString& Error,bool* AuthorityFailed) const
{
    TArray<EOGNativeReactionMagnitude> Inputs;
    if (!CollectNativeReactionInputs(Definition,Inputs,Error))
    { if (AuthorityFailed) *AuthorityFailed=true; return false; }
    if (Inputs.IsEmpty()) return true;
    if (!HasNativeReactionProof(Source,Definition.SkillId))
    { Error=TEXT("This ability requires its actual triggering event and cannot be selected as an ordinary command."); return false; }
    for (const auto Input:Inputs)
    {
        FOGLargeNumber Actual;
        if (!ResolveNativeReactionMagnitude(Source,Definition.SkillId,Input,Actual,Error))
        { if (AuthorityFailed) *AuthorityFailed=true; return false; }
    }
    return true;
}

bool FOGTurnBattle::ResolveNativeEffectMagnitude(const FOGNativeEffectDefinition& Definition,const FOGResolvedCombatAction& Action,
    FOGLargeNumber& Amount,FString& Error) const
{
    const auto Stats=GetNativeEffectiveStats(Action.SourceUnitId);
    FOGLargeNumber Reaction;
    if (Definition.ReactionScalingBps>0)
    {
        const auto* Source=FindUnit(Action.SourceUnitId);
        if (!Source || !ResolveNativeReactionMagnitude(*Source,Action.SkillId,Definition.ReactionMagnitude,Reaction,Error)) return false;
    }
    const int32 Count=(Definition.AttackScalingBps!=0)+(Definition.DefenseScalingBps!=0)+
        (Definition.MaxHpScalingBps!=0)+(Definition.ReactionScalingBps!=0);
    const FOGLargeNumber* Identity=Definition.AttackScalingBps==10000?&Stats.Attack:
        Definition.DefenseScalingBps==10000?&Stats.Defense:Definition.MaxHpScalingBps==10000?&Stats.MaxHp:
        Definition.ReactionScalingBps==10000?&Reaction:nullptr;
    Amount=Definition.FlatMagnitude;
    // Preserve the established staged formula and its sole-identity path.
    // A reaction adds only its explicitly authored real receipt contribution.
    if (Count==1 && Definition.FlatMagnitude.IsZero() && Identity) Amount=*Identity;
    else if (Count>0)
    {
        Amount=FOGLargeNumber::Add(Amount,FOGLargeNumber::ScaleByBasisPoints(Stats.Attack,Definition.AttackScalingBps));
        Amount=FOGLargeNumber::Add(Amount,FOGLargeNumber::ScaleByBasisPoints(Stats.Defense,Definition.DefenseScalingBps));
        Amount=FOGLargeNumber::Add(Amount,FOGLargeNumber::ScaleByBasisPoints(Stats.MaxHp,Definition.MaxHpScalingBps));
        if (Definition.ReactionScalingBps>0)
            Amount=FOGLargeNumber::Add(Amount,FOGLargeNumber::ScaleByBasisPoints(Reaction,Definition.ReactionScalingBps));
    }
    if (!Amount.HasValidExactEncoding() || Amount.GetSign()<0)
    { Error=TEXT("The authored native effect magnitude cannot be represented."); return false; }
    return true;
}
