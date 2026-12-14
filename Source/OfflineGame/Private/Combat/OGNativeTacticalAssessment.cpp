#include "Combat/OGNativeTacticalAssessment.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGNativeReactionEvidence.h"

namespace
{
int32 CompareCount(int32 A,int32 B) { return A<B?-1:A>B?1:0; }
FOGLargeNumber Minimum(const FOGLargeNumber& A,const FOGLargeNumber& B)
{ return FOGLargeNumber::Compare(A,B)<0?A:B; }
bool AddExact(FOGLargeNumber& Accumulator,const FOGLargeNumber& Value)
{ return FOGLargeNumber::TryAccumulate(Accumulator,Value,Accumulator); }
FOGLargeNumber ObservedThreat(const FOGTurnBattle& Battle,const FOGEntityId& Target)
{
    FOGLargeNumber Threat;
    const auto* Recipient=Battle.GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Target;});
    if (!Recipient) return Threat;
    const auto IsPresentOpponent=[&](const FOGEntityId& Participant)
    {
        const auto* Origin=Battle.GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Participant;});
        return Origin && Origin->IsLivingFieldTarget() && Origin->TeamIndex!=Recipient->TeamIndex;
    };
    for (const auto& Row:Battle.GetLog().GetEarlierOutcomes())
        if (Row.Kind==EOGNativeConsequenceKind::HpLost && Row.Target==Target && IsPresentOpponent(Row.Source) &&
            FOGLargeNumber::Compare(Row.PeakHpLoss,Threat)>0) Threat=Row.PeakHpLoss;
    for (const auto& Entry:Battle.GetLog().GetEvents())
    {
        if (Entry.Type!=EOGCombatLogEventType::DamageApplied || Entry.TargetUnitId!=Target ||
            !IsPresentOpponent(Entry.SourceUnitId)) continue;
        FString Why; FOGLargeNumber Actual;
        if (OGNativeReactionEvidence::Read(Entry,TEXT("OnDamageDealt"),EOGNativeReactionMagnitude::ActualHpLoss,Actual,Why) &&
            FOGLargeNumber::Compare(Actual,Threat)>0) Threat=Actual;
    }
    return Threat;
}
}

bool FOGNativeTacticalFraction::Consider(const FOGLargeNumber& Candidate,const FOGLargeNumber& Denominator)
{
    if (!Candidate.HasValidExactEncoding() || !Denominator.HasValidExactEncoding() || Candidate.GetSign()<0 || Denominator.GetSign()<=0) return false;
    int32 Order=0;
    if (!FOGLargeNumber::TryCompareProductsExact(Candidate,Capacity,Amount,Denominator,Order)) return false;
    if (Order>0) { Amount=Candidate; Capacity=Denominator; }
    return true;
}
int32 FOGNativeTacticalFraction::Compare(const FOGNativeTacticalFraction& A,const FOGNativeTacticalFraction& B)
{
    int32 Order=0;
    // Both operands come from successfully resolved exact mechanical evidence.
    return FOGLargeNumber::TryCompareProductsExact(A.Amount,B.Capacity,B.Amount,A.Capacity,Order)?Order:0;
}
int32 FOGNativeTacticalAssessment::Compare(const FOGNativeTacticalAssessment& A,const FOGNativeTacticalAssessment& B,EOGPlayerTurnPreset Preset)
{
    int32 Order=CompareCount(A.AlliesSavedFromObservedThreat,B.AlliesSavedFromObservedThreat);
    if (Order) return Order;
    Order=CompareCount(A.RevivedAllies,B.RevivedAllies); if (Order) return Order;
    Order=FOGNativeTacticalFraction::Compare(B.FriendlyDamageRisk,A.FriendlyDamageRisk); if (Order) return Order;
    if (Preset!=EOGPlayerTurnPreset::Recovery)
    { Order=CompareCount(A.CurrentlyLethalTargets,B.CurrentlyLethalTargets); if (Order) return Order; }
    const auto Recovery=[&]()
    {
        int32 C=FOGNativeTacticalFraction::Compare(A.UsefulHealing,B.UsefulHealing);
        return C?C:FOGNativeTacticalFraction::Compare(A.UsefulProtection,B.UsefulProtection);
    };
    if (Preset==EOGPlayerTurnPreset::Recovery) { Order=Recovery(); if (Order) return Order; }
    if (Preset==EOGPlayerTurnPreset::Pressure)
    { Order=FOGNativeTacticalFraction::Compare(A.UsefulDamage,B.UsefulDamage); if (Order) return Order; }
    Order=CompareCount(A.UsefulRecipients,B.UsefulRecipients); if (Order) return Order;
    Order=CompareCount(A.UsefulStatusChanges,B.UsefulStatusChanges); if (Order) return Order;
    Order=FOGNativeTacticalFraction::Compare(A.UsefulDamage,B.UsefulDamage); if (Order) return Order;
    if (Preset!=EOGPlayerTurnPreset::Recovery) { Order=Recovery(); if (Order) return Order; }
    if (Preset==EOGPlayerTurnPreset::Recovery)
    { Order=CompareCount(A.CurrentlyLethalTargets,B.CurrentlyLethalTargets); if (Order) return Order; }
    // Equally useful actions conserve the actual owner's scarce resources and
    // sacrifice, then preserve a faster recovery. No made-up utility coefficients.
    Order=FOGNativeTacticalFraction::Compare(B.HpCost,A.HpCost); if (Order) return Order;
    Order=FOGNativeTacticalFraction::Compare(B.ResourceCost,A.ResourceCost); if (Order) return Order;
    return A.RecoveryDelay>B.RecoveryDelay?-1:A.RecoveryDelay<B.RecoveryDelay?1:0;
}

bool FOGTurnBattle::AssessNativeTacticalAction(const FOGResolvedCombatAction& Action,FOGNativeTacticalAssessment& Out,FString& Error) const
{
    Out={};
    const auto* Source=FindUnit(Action.SourceUnitId);
    if (!Source) { Error=TEXT("Tactical action has no actual source."); return false; }
    if (const auto* Mechanism=FOGNativeCombatMechanisms::FindForSkill(*Source,Action.SkillId))
    {
        if (Mechanism->AssessTactics) return Mechanism->AssessTactics(*this,Action,Out,Error);
        Out.bHasUnresolvedMechanics=true; return true;
    }
    const auto* Definition=FindNativeAbility(*Source,Action.SkillId);
    if (!Definition) { Out.bHasUnresolvedMechanics=true; return true; }
    return AssessNativeTacticalDefinition(Action,*Definition,Out,Error);
}

bool FOGTurnBattle::AssessNativeTacticalDefinition(const FOGResolvedCombatAction& Action,const FOGNativeAbilityDefinition& Projection,
    FOGNativeTacticalAssessment& Out,FString& Error) const
{
    Out={};
    const auto* Source=FindUnit(Action.SourceUnitId);
    if (!Source) { Error=TEXT("Tactical definition lost its actual source."); return false; }
    const auto* Definition=&Projection;
    Out.bHasMechanicalEvidence=true;
    Out.bHasUnresolvedMechanics=!Definition->BeforeEffectProgram.IsEmpty() || !Definition->AfterEffectProgram.IsEmpty() ||
        Definition->Effects.ContainsByPredicate([](const auto& Op){return Op.bBeforePackets;});
    Out.RecoveryDelay=State.ExecutionMode==EOGCombatExecutionMode::Turn?Action.ActionDelay:
        (FindWorldAbility(*Source,Action.SkillId)?FindWorldAbility(*Source,Action.SkillId)->DurationMilliseconds:0);
    if (!Out.HpCost.Consider(Definition->SourceNonlethalHpCost,Source->CurrentHp)) return false;
    for (const auto& Cost:Definition->ResourceCosts)
    {
        const auto* Meter=Source->BattleResources.FindByPredicate([&](const auto& R){return R.ResourceId==Cost.ResourceId;});
        FOGLargeNumber Amount,Available;
        if (!Meter || !ValidateNativeResource(*Source,*Meter,Error) || !FOGLargeNumber::TryFromInt64Exact(Cost.Amount,Amount) ||
            !FOGLargeNumber::TryFromInt64Exact(Meter->Value,Available) || !Out.ResourceCost.Consider(Amount,Available)) return false;
    }
    TSet<FOGEntityId> Useful;
    for (const auto& Id:Action.TargetUnitIds)
    {
        const auto* Target=FindUnit(Id); if (!Target) return false;
        const auto HasSurvival=[](const FOGNativeEffectDefinition& D)
        { return D.Rules.ContainsByPredicate([](const auto& Rule)
            { return Rule.Response==EOGNativeRuleResponse::PreserveNominalHp || Rule.Response==EOGNativeRuleResponse::RedirectDamage; }); };
        for (const auto& Effect:Target->NativeEffects)
            if (const auto* D=NativeEffectDefinitions.Find(Effect.EffectId); D && HasSurvival(*D)) Out.bHasUnresolvedMechanics=true;
        if (const auto* Rules=DomainRuleProjections.Find(Id))
            for (const auto& Rule:*Rules) if (HasSurvival(Rule.Definition)) Out.bHasUnresolvedMechanics=true;
        if (const auto* Rules=FieldRuleProjections.Find(Id))
            for (const auto& Rule:*Rules) if (HasSurvival(Rule.Definition)) Out.bHasUnresolvedMechanics=true;
        FOGLargeNumber LowerDamage,UpperDamage,Healing,Protection;
        for (const auto& Packet:Definition->Packets)
        {
            bool Pass=false;
            if (!EvaluateNativeMechanicalCondition(Packet.Condition,*Source,*Target,Pass,Error)) return false;
            if (!Pass) continue;
            if (!Packet.Condition.Nodes.IsEmpty()) Out.bHasUnresolvedMechanics=true;
            FNativeWideRates SourceRates,TargetRates;
            auto Attacker=GetNativeEffectiveStatsWithRates(Source->UnitEntityId,SourceRates);
            auto Defender=GetNativeEffectiveStatsWithRates(Id,TargetRates);
            const int64 SourceDamageDelta=SourceRates.DamageDealt-Attacker.DamageDealtMultiplierBps;
            const int64 SourcePenetrationDelta=SourceRates.DefensePenetration-Attacker.DefensePenetrationBps;
            const int32 OriginalHit=Attacker.HitBps;
            for (const auto* Family:FOGNativeCombatMechanisms::ActiveAuthorities(State.Units))
            {
                if (Family->ProjectOffensiveStats) Family->ProjectOffensiveStats(*this,Source->UnitEntityId,Attacker);
                if (Family->ModifyIncomingDamage) Out.bHasUnresolvedMechanics=true;
            }
            FOGLargeNumber Amount;
            if (!ResolveNativePacketMagnitude(Packet,Attacker,Source,*Target,Defender,TargetRates,Amount,Error,Action.SkillId)) return false;
            if (Packet.Effect==EOGNativeAbilityEffect::Healing)
            {
                for (const auto* Family:FOGNativeCombatMechanisms::ActiveAuthorities(State.Units))
                    if (Family->ModifyIncomingHealing) Family->ModifyIncomingHealing(*this,Id,Amount);
                FOGLargeNumber Total;
                if (!FOGLargeNumber::TryMultiplyByInt64Exact(Amount,Packet.Repeats,Total) || !AddExact(Healing,Total)) return false;
                continue;
            }
            FOGDamageRequest Request; Request.BaseDamage=Amount;
            if (!ResolveNativePacketDamageType(*Source,Packet,Request.DamageType,Error)) return false;
            Request.DefenseReference=Packet.ResolveDefenseReference(Attacker); Request.NegativeDefenseBase=Packet.NegativeDefenseBase;
            Request.bAllowHitOverflowReplication=false; Request.bCanBeBlocked=Packet.bCanBeBlocked;
            if (Packet.RankDamageBypassSourceReference.IsEmpty() && !ResolveRankSuppressionMultiplier(Source->UnitEntityId,Id,
                OGRankSuppressionChannels::Damage(),Request.RankSuppressionMultiplierBps,Error)) return false;
            OGCombatRateArithmetic::FBonuses Bonuses;
            Bonuses.DamageDealtProjectionDeltaBps=SourceDamageDelta;
            Bonuses.DamageTakenProjectionDeltaBps=TargetRates.DamageTaken-Defender.DamageTakenMultiplierBps;
            Bonuses.DefensePenetrationProjectionDeltaBps=SourcePenetrationDelta;
            const int64 EffectiveHit=FMath::Max<int64>(0,SourceRates.Hit+static_cast<int64>(Attacker.HitBps)-OriginalHit-TargetRates.Dodge);
            const int64 MinimumHits=Packet.bAllowHitOverflow?EffectiveHit/10000:(EffectiveHit>=10000?1:0);
            const int64 MaximumHits=Packet.bAllowHitOverflow?MinimumHits+(EffectiveHit%10000?1:0):(EffectiveHit>0?1:0);
            const int64 EffectiveCrit=static_cast<int64>(Attacker.CritRateBps)-Defender.CritRateResistanceBps;
            const int32 BlockRate=FMath::Clamp(Defender.BlockRateBps,0,10000);
            // Ask the same damage resolver for conditional extrema. All RNG
            // chances below are 0 or 100%; no live seed is read or advanced.
            Attacker.HitBps=10000; Defender.DodgeBps=0;
            auto Bound=[&](bool Upper,FOGLargeNumber& Result,bool& BecomesHealing)
            {
                auto A=Attacker,D=Defender; auto R=Request;
                R.bCanCrit=Packet.bCanCrit && (Upper?EffectiveCrit>0:EffectiveCrit>=10000);
                if (R.bCanCrit && EffectiveCrit<10000) { A.CritRateBps=10000; D.CritRateResistanceBps=0; }
                D.BlockRateBps=Upper?(BlockRate==10000?10000:0):(BlockRate>0?10000:0);
                FOGDeterministicRng Unused(0);
                const auto Resolved=FOGCombatMath::ResolveDamage(R,A,D,Unused,Bonuses);
                FOGLargeNumber OneRepeat,AfterRules; FOGEntityId RuleInstance;
                if (!Resolved.bExactArithmeticValid || !FOGLargeNumber::TryMultiplyByInt64Exact(Resolved.TotalDamage,
                    Upper?MaximumHits:MinimumHits,OneRepeat) ||
                    !ResolveNativeDamageRules(*Source,*Target,Action.SkillId,Request.DamageType,Packet.RulePriority,
                        OneRepeat,AfterRules,BecomesHealing,RuleInstance,Error)) return false;
                if (RuleInstance.IsValid()) Out.bHasUnresolvedMechanics=true;
                if (!BecomesHealing)
                {
                    FNativeDamageRedirect Redirect;
                    if (!ResolveNativeDamageRedirection(*Source,*Target,Action.SkillId,Request.DamageType,Packet.RulePriority,
                        AfterRules,EOGNativeDamageSplitStage::BeforeBarriers,false,Redirect,Error)) return false;
                    if (Redirect.RecipientId.IsValid())
                    {
                        Out.bHasUnresolvedMechanics=true; AfterRules=Redirect.Retained;
                        if (Upper)
                        {
                            const auto* Recipient=FindUnit(Redirect.RecipientId);
                            FOGLargeNumber Repeated;
                            if (!Recipient || !FOGLargeNumber::TryMultiplyByInt64Exact(Redirect.Shared,Packet.Repeats,Repeated)) return false;
                            if (Recipient->TeamIndex==Source->TeamIndex)
                            { if (!Out.FriendlyDamageRisk.Consider(Repeated,Recipient->Stats.MaxHp)) return false; }
                            else
                            {
                                if (!Out.UsefulDamage.Consider(Minimum(Repeated,Recipient->CurrentHp),Recipient->CurrentHp)) return false;
                                Useful.Add(Recipient->UnitEntityId);
                            }
                        }
                    }
                }
                return FOGLargeNumber::TryMultiplyByInt64Exact(AfterRules,Packet.Repeats,Result);
            };
            FOGLargeNumber Lower,Upper; bool LowerHeals=false,UpperHeals=false;
            if (!Bound(false,Lower,LowerHeals) || !Bound(true,Upper,UpperHeals)) return false;
            if (LowerHeals!=UpperHeals) Out.bHasUnresolvedMechanics=true;
            if (!LowerHeals && !AddExact(LowerDamage,Lower)) return false;
            if (UpperHeals) { if (!AddExact(Healing,Upper)) return false; }
            else if (!AddExact(UpperDamage,Upper)) return false;
        }
        FOGLargeNumber Layers;
        for (const auto& Instance:Target->NativeEffects)
        {
            const auto* Effect=NativeEffectDefinitions.Find(Instance.EffectId);
            if (!Effect) return false;
            if (Effect->Mechanic==EOGNativeEffectMechanic::Barrier || Effect->Mechanic==EOGNativeEffectMechanic::OverflowHp ||
                Effect->Mechanic==EOGNativeEffectMechanic::OverhealBarrier)
                if (!AddExact(Layers,Instance.BarrierRemaining)) return false;
        }
        FOGLargeNumber SurvivingHp;
        if (!FOGLargeNumber::TryAccumulate(Target->CurrentHp,Layers,SurvivingHp)) return false;
        if (Target->TeamIndex!=Source->TeamIndex)
        {
            if (!Out.UsefulDamage.Consider(Minimum(UpperDamage,SurvivingHp),SurvivingHp)) return false;
            if (UpperDamage.GetSign()>0) Useful.Add(Id);
            if (!Out.bHasUnresolvedMechanics && SurvivingHp.GetSign()>0 && FOGLargeNumber::Compare(LowerDamage,SurvivingHp)>=0)
                ++Out.CurrentlyLethalTargets;
        }
        else
        {
            if (!Out.FriendlyDamageRisk.Consider(UpperDamage,Target->Stats.MaxHp)) return false;
            FOGLargeNumber Missing;
            if (!FOGLargeNumber::TrySubtract(Target->Stats.MaxHp,Target->CurrentHp,Missing) || Missing.GetSign()<0) return false;
            const auto Restored=Minimum(Healing,Missing);
            if (!Out.UsefulHealing.Consider(Restored,Target->Stats.MaxHp)) return false;
            if (Restored.GetSign()>0)
            {
                Useful.Add(Id); const auto Threat=ObservedThreat(*this,Id);
                FOGLargeNumber After;
                if (!FOGLargeNumber::TryAccumulate(SurvivingHp,Restored,After)) return false;
                if (Threat.GetSign()>0 && FOGLargeNumber::Compare(SurvivingHp,Threat)<=0 && FOGLargeNumber::Compare(After,Threat)>0)
                    ++Out.AlliesSavedFromObservedThreat;
            }
        }
    }
    for (const auto& Op:Definition->Effects)
    {
        // A composed branch may never execute; do not score all alternatives as
        // if they happened together. Authored policy can still choose the action.
        if (!(Op.bBeforePackets?Definition->BeforeEffectProgram:Definition->AfterEffectProgram).IsEmpty()) continue;
        const TArray<FOGEntityId> Targets=Op.bToSource?TArray<FOGEntityId>{Source->UnitEntityId}:Action.TargetUnitIds;
        for (const auto& Id:Targets)
        {
            const auto* Target=FindUnit(Id); if (!Target) return false;
            bool Pass=false;
            if (!EvaluateNativeMechanicalCondition(Op.Condition,*Source,*Target,Pass,Error)) return false;
            if (!Pass || Op.ApplicationChanceBps==0) continue;
            const bool Ally=Target->TeamIndex==Source->TeamIndex;
            if (Op.Operation==EOGNativeEffectOperation::Apply)
            {
                const auto* D=NativeEffectDefinitions.Find(Op.Id); if (!D) return false;
                if (Ally!=D->bBeneficial) continue;
                bool Prevented=false; FOGEntityId RuleInstance;
                if (!ResolveNativeEffectRules(Action,*Target,*D,Prevented,RuleInstance,Error)) return false;
                if (Prevented) continue;
                if (!HasNativeEffect(Id,Op.Id)) { ++Out.UsefulStatusChanges; Useful.Add(Id); }
                if (D->Mechanic==EOGNativeEffectMechanic::Barrier && Ally &&
                    (!HasNativeEffect(Id,Op.Id) || D->bRefillBarrierOnRefresh || D->Stacking==EOGNativeEffectStacking::Independent))
                {
                    FOGLargeNumber Value,Granted;
                    if (!ResolveNativeEffectMagnitude(*D,Action,Value,Error) ||
                        !FOGLargeNumber::TryMultiplyByInt64Exact(Value,Op.Stacks,Granted) ||
                        !Out.UsefulProtection.Consider(Granted,Target->Stats.MaxHp)) return false;
                }
            }
            else if (Op.Operation==EOGNativeEffectOperation::DispelEffect || Op.Operation==EOGNativeEffectOperation::DispelFamily)
            {
                int32 Removed=0;
                for (const auto& Instance:Target->NativeEffects)
                {
                    const auto* D=NativeEffectDefinitions.Find(Instance.EffectId);
                    if (!D || D->bBeneficial==Ally || !Op.CanRemoveEffect(*D) ||
                        (Op.Operation==EOGNativeEffectOperation::DispelEffect?Instance.EffectId!=Op.Id:D->Effect.FamilyId!=Op.Id) ||
                        (Op.bOnlyOwnSource && !IsNativeEffectExclusivelyOwned(*D,Instance,Source->UnitEntityId)) ||
                        (Op.DispelSelection==EOGNativeDispelSelection::Beneficial && !D->bBeneficial) ||
                        (Op.DispelSelection==EOGNativeDispelSelection::Harmful && D->bBeneficial) ||
                        (Op.MinimumDispelPotencyTier>=0 && D->Effect.PotencyTier<Op.MinimumDispelPotencyTier) ||
                        (Op.MaximumDispelPotencyTier>=0 && D->Effect.PotencyTier>Op.MaximumDispelPotencyTier) ||
                        (!Op.AllowedDispelMechanics.IsEmpty() && !Op.AllowedDispelMechanics.Contains(D->Mechanic))) continue;
                    if (++Removed>=Op.MaximumRemovals) break;
                }
                Out.UsefulStatusChanges+=Removed; if (Removed) Useful.Add(Id);
            }
            else Out.bHasUnresolvedMechanics=true;
        }
    }
    Out.UsefulRecipients=Useful.Num(); return true;
}
