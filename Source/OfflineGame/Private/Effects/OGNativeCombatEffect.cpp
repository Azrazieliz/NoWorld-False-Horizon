#include "Effects/OGNativeCombatEffect.h"
#include "Effects/OGEffectValidator.h"
#include "Math/OGStackedEffectArithmetic.h"
#include "Combat/OGCanonicalCombatOperations.h"
#include "Combat/OGNativeCombatField.h"

namespace
{
bool SamePriority(const FOGRulePriority& A,const FOGRulePriority& B)
{ return A.Authority==B.Authority && A.Specificity==B.Specificity && A.SourceRank==B.SourceRank && A.SourceRuleId==B.SourceRuleId; }
}
bool FOGNativeEffectRule::Validate(FString& Error) const
{
    if (!Condition.Validate(Error) || !RedirectRecipientCondition.Validate(Error) ||
        static_cast<uint8>(Response)>static_cast<uint8>(EOGNativeRuleResponse::RedirectDamage) ||
        static_cast<uint8>(DamageScope)>static_cast<uint8>(EOGNativeRuleDamageScope::AuthoredHpLoss) ||
        !DamageMultiplier.HasValidExactEncoding() || DamageMultiplier.GetSign()<0)
    { Error=TEXT("Mechanical rule requires a supported response, typed scope and exact authored multiplier."); return false; }
    for (const auto* Ids:{&IncomingSkills,&IncomingEffects,&IncomingEffectFamilies})
    {
        TSet<FOGContentId> Seen;
        for (const auto& Id:*Ids)
        {
            if (!Id.IsValid() || Seen.Contains(Id))
            { Error=TEXT("Rule interaction scopes must contain distinct exact content identities."); return false; }
            Seen.Add(Id);
        }
    }
    const bool Effect=Response==EOGNativeRuleResponse::PreventEffect;
    const bool Cap=Response==EOGNativeRuleResponse::CapDamage;
    const bool Survival=Response==EOGNativeRuleResponse::PreserveNominalHp;
    const bool Redirect=Response==EOGNativeRuleResponse::RedirectDamage;
    if (!RedirectAmount.HasValidExactEncoding() || RedirectAmount.GetSign()<0 || RedirectBps<0 || RedirectBps>10000 ||
        static_cast<uint8>(RedirectStage)>static_cast<uint8>(EOGNativeDamageSplitStage::NominalHp) ||
        (Redirect?(RedirectStage==EOGNativeDamageSplitStage::Unspecified || (RedirectBps>0)==(RedirectAmount.GetSign()>0)):
            (RedirectStage!=EOGNativeDamageSplitStage::Unspecified || RedirectBps!=0 || !RedirectAmount.IsZero() ||
             !RedirectRecipientCondition.Nodes.IsEmpty() || !bRedirectRequiresSameTeam || bRedirectRecipientMustAct || bAllowReserveRedirectRecipient)))
    { Error=TEXT("Damage redirection requires an explicit settlement stage and exactly one authored fraction or amount."); return false; }
    const bool Limited=MaximumUsesPerEncounter>0 || MaximumUsesPerOwnerAction>0;
    if ((Cap?DamageCapMaxHpBps<=0:DamageCapMaxHpBps!=0) || !NominalHpFloor.HasValidExactEncoding() ||
        (Survival?NominalHpFloor.GetSign()<=0:!NominalHpFloor.IsZero()) || MaximumUsesPerEncounter<0 || MaximumUsesPerOwnerAction<0 ||
        (Limited?!BudgetId.IsValid():!BudgetId.IsEmpty()) ||
        (BudgetScope==EOGNativeRuleBudgetScope::Source && MaximumUsesPerOwnerAction>0 && BudgetClock==EOGNativeEffectClock::TargetActions) ||
        static_cast<uint8>(BudgetScope)>static_cast<uint8>(EOGNativeRuleBudgetScope::Instance) ||
        static_cast<uint8>(BudgetClock)>static_cast<uint8>(EOGNativeEffectClock::TargetActions))
    { Error=TEXT("A native packet cap, survival floor and use budget require exact authored terms in their own response scope."); return false; }
    if (Response==EOGNativeRuleResponse::MultiplyDamage && DamageMultiplier==FOGLargeNumber::FromInt64(1))
    { Error=TEXT("A damage multiplier claim must author an actual change."); return false; }
    if ((!Effect && (!IncomingEffects.IsEmpty() || !IncomingEffectFamilies.IsEmpty())) ||
        ((Effect || Cap || Survival || Redirect || Response==EOGNativeRuleResponse::PreventDamage) && !(DamageMultiplier==FOGLargeNumber::FromInt64(1))))
    { Error=TEXT("Effect immunity and typed damage responses cannot share unrelated parameter scopes."); return false; }
    return true;
}
bool FOGNativeEffectRule::operator==(const FOGNativeEffectRule& V) const
{
    return Response==V.Response && Condition==V.Condition && IncomingSkills==V.IncomingSkills &&
        IncomingEffects==V.IncomingEffects && IncomingEffectFamilies==V.IncomingEffectFamilies &&
        bHarmfulEffectsOnly==V.bHarmfulEffectsOnly && DamageScope==V.DamageScope && DamageMultiplier==V.DamageMultiplier &&
        DamageCapMaxHpBps==V.DamageCapMaxHpBps && NominalHpFloor==V.NominalHpFloor && BudgetId==V.BudgetId &&
        BudgetScope==V.BudgetScope && BudgetClock==V.BudgetClock && MaximumUsesPerEncounter==V.MaximumUsesPerEncounter &&
        MaximumUsesPerOwnerAction==V.MaximumUsesPerOwnerAction && RedirectStage==V.RedirectStage && RedirectBps==V.RedirectBps &&
        RedirectAmount==V.RedirectAmount && bRedirectRequiresSameTeam==V.bRedirectRequiresSameTeam &&
        bRedirectRecipientMustAct==V.bRedirectRecipientMustAct && bAllowReserveRedirectRecipient==V.bAllowReserveRedirectRecipient &&
        RedirectRecipientCondition==V.RedirectRecipientCondition;
}
bool FOGNativeEffectDefinition::Validate(FString& Error) const
{
    Error.Reset(); TArray<FString> Errors;
    if (!FOGEffectValidator::Validate(Effect,Errors))
    { Error=FString::Join(Errors,TEXT("; ")); return false; }
    if (!Effect.FamilyId.IsValid() || Effect.PotencyTier<0 || Effect.MaxStacks>OGStackedEffectArithmetic::MaximumStacksPerDefinition ||
        Effect.EffectId.Value.StartsWith(TEXT("diagnostic:")) ||
        OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        static_cast<uint8>(Mechanic)>static_cast<uint8>(EOGNativeEffectMechanic::ClockIsolation) ||
        static_cast<uint8>(Stacking)>static_cast<uint8>(EOGNativeEffectStacking::Independent) ||
        static_cast<uint8>(Clock)>static_cast<uint8>(EOGNativeEffectClock::TargetActions) ||
        WorldDurationMilliseconds<0 || WorldTickIntervalMilliseconds<0 ||
        (Effect.Lifetime.Kind!=EOGEffectLifetimeKind::Turns && Effect.Lifetime.Kind!=EOGEffectLifetimeKind::Encounter &&
         Effect.Lifetime.Kind!=EOGEffectLifetimeKind::RealTimeMilliseconds))
    { Error=TEXT("Native battle effects require sourced IDs, a supported mechanic and explicit supported lifetime."); return false; }
    const bool Periodic=Mechanic==EOGNativeEffectMechanic::PeriodicDamage || Mechanic==EOGNativeEffectMechanic::PeriodicHealing;
    const auto Distinct=[](const TArray<FOGContentId>& Values)
    {
        TSet<FOGContentId> Seen;
        for (const auto& Id:Values)
        {
            if (!Id.IsValid() || Seen.Contains(Id)) return false;
            Seen.Add(Id);
        }
        return true;
    };
    const bool CountsActions=Effect.Lifetime.Kind==EOGEffectLifetimeKind::Turns ||
        (Periodic && Effect.Lifetime.Kind==EOGEffectLifetimeKind::Encounter);
    if (TurnPulseIntervalActions<0 || (TurnPulseIntervalActions>0 && !Periodic) ||
        (!CountsActions && (TurnPulseIntervalActions>0 || !OwnerActionSkills.IsEmpty() ||
            !OwnerActionVersions.IsEmpty() || bUseOwnerActionClockInWorld)) ||
        !Distinct(OwnerActionSkills) || !Distinct(OwnerActionVersions) ||
        (bAdvanceOnCancelledWorldAction && !bUseOwnerActionClockInWorld) ||
        (bUseOwnerActionClockInWorld && (WorldDurationMilliseconds!=0 || WorldTickIntervalMilliseconds!=0 ||
            ClockWorldMillisecondsNumerator!=0 || ClockOwnerActionsDenominator!=0 ||
            ClockConversionBoundary!=EOGNativeEffectClockBoundary::Unspecified)))
    { Error=TEXT("An owner-action status requires exact eligible identities, one clock domain and an applicable lifetime or pulse."); return false; }
    if ((!Periodic && WorldTickIntervalMilliseconds!=0) ||
        (Effect.Lifetime.Kind==EOGEffectLifetimeKind::RealTimeMilliseconds &&
         (WorldDurationMilliseconds!=0 || (Periodic && WorldTickIntervalMilliseconds<=0))))
    { Error=TEXT("Real-time effects require an exact periodic interval; finite lifetime is stored once in milliseconds."); return false; }
    int64 WorldUnits=0,ActionUnits=0;
    if (!ReadClockUnits(WorldUnits,ActionUnits,Error)) return false;
    const bool Exceptional=Mechanic==EOGNativeEffectMechanic::OverflowHp || Mechanic==EOGNativeEffectMechanic::OverhealBarrier;
    if (Exceptional && (!bBeneficial || !bRemoveOnDefeat || bRefillBarrierOnRefresh ||
        Effect.Lifetime.Kind==EOGEffectLifetimeKind::Encounter))
    { Error=TEXT("Exceptional overheal layers require an explicit finite beneficial lifetime, empty opening balance, and defeat removal."); return false; }
    TSet<FOGContentId> SeenFamilies;
    for (const auto& Family:SynergyFamilies)
    {
        if (!Family.IsValid() || Family==Effect.FamilyId || SeenFamilies.Contains(Family))
        { Error=TEXT("Effect synergy families require distinct explicit IDs beyond its primary family."); return false; }
        SeenFamilies.Add(Family);
    }
    for (const auto* Scope:{&FreezeOtherTurnEffectIds,&FreezeOtherWorldEffectIds})
    {
        TSet<FOGContentId> SeenFreezeTargets;
        for (const auto& Id:*Scope)
        {
            if (!Id.IsValid() || Id==Effect.EffectId || SeenFreezeTargets.Contains(Id))
            { Error=TEXT("Effect clock freezing requires distinct exact IDs of other effects within each authored clock domain."); return false; }
            SeenFreezeTargets.Add(Id);
        }
    }
    TSet<EOGNativeEffectStat> Seen;
    for (const auto& M:Modifiers)
    {
        if (static_cast<uint8>(M.Stat)>static_cast<uint8>(EOGNativeEffectStat::TrueDamageResistance) ||
            Seen.Contains(M.Stat) || (M.Flat==0 && M.AdditiveMultiplierBps==0) ||
            M.AdditiveMultiplierBps < -10000 || M.AdditiveMultiplierBps>OGStackedEffectArithmetic::MaximumAdditiveBpsPerStack)
        { Error=TEXT("Native modifiers require distinct stats and explicit bounded flat/scaled contributions."); return false; }
        Seen.Add(M.Stat);
    }
    for (const auto& Rule:Rules) if (!Rule.Validate(Error)) return false;
    if (ReactionScalingBps<0 || static_cast<uint8>(ReactionMagnitude)>static_cast<uint8>(EOGNativeReactionMagnitude::RedirectedDamage) ||
        (ReactionScalingBps>0)==(ReactionMagnitude==EOGNativeReactionMagnitude::Unspecified))
    { Error=TEXT("A causal effect magnitude requires one explicit reaction quantity and positive authored scale."); return false; }
    if (Mechanic==EOGNativeEffectMechanic::RuleModifier)
    {
        if (Rules.IsEmpty() || !Effect.RulePriority.SourceRuleId.IsValid() || !Modifiers.IsEmpty() ||
            !FlatMagnitude.IsZero() || AttackScalingBps || DefenseScalingBps || MaxHpScalingBps || ReactionScalingBps)
        { Error=TEXT("A rule effect requires sourced Authority claims and no implicit magnitude/stat payload."); return false; }
        return true;
    }
    if (!Rules.IsEmpty()) { Error=TEXT("Only a rule-modifier effect may carry conflict responses."); return false; }
    if (Mechanic==EOGNativeEffectMechanic::ClockIsolation)
    {
        if ((FreezeOtherTurnEffectIds.IsEmpty() && FreezeOtherWorldEffectIds.IsEmpty()) || !Modifiers.IsEmpty() ||
            !FlatMagnitude.IsZero() || AttackScalingBps || DefenseScalingBps || MaxHpScalingBps || ReactionScalingBps ||
            bRefillBarrierOnRefresh)
        { Error=TEXT("A standalone clock-isolation effect needs an explicit freeze scope and no unrelated stat, barrier or periodic payload."); return false; }
        return true;
    }
    if (Mechanic==EOGNativeEffectMechanic::StatModifier)
    {
        if (Modifiers.IsEmpty() || !FlatMagnitude.IsZero() || AttackScalingBps || DefenseScalingBps || MaxHpScalingBps || ReactionScalingBps)
        { Error=TEXT("A stat modifier requires stat contributions and no periodic/barrier magnitude."); return false; }
    }
    else if (!Modifiers.IsEmpty() || FlatMagnitude.GetSign()<0 ||
        AttackScalingBps<0 || DefenseScalingBps<0 || MaxHpScalingBps<0 ||
        (FlatMagnitude.IsZero() && !AttackScalingBps && !DefenseScalingBps && !MaxHpScalingBps && !ReactionScalingBps))
    { Error=TEXT("A barrier or periodic effect requires a positive explicit magnitude and no stat modifiers."); return false; }
    return true;
}
bool FOGNativeEffectDefinition::ReadClockUnits(int64& WorldUnits,int64& ActionUnits,FString& Error) const
{
    WorldUnits=0; ActionUnits=0;
    if (ClockWorldMillisecondsNumerator==0 && ClockOwnerActionsDenominator==0 &&
        ClockConversionBoundary==EOGNativeEffectClockBoundary::Unspecified) return true;
    if (!HasClockConversion() || ClockConversionBoundary!=EOGNativeEffectClockBoundary::NextNativeBoundary ||
        (Effect.Lifetime.Kind!=EOGEffectLifetimeKind::Turns && Effect.Lifetime.Kind!=EOGEffectLifetimeKind::Encounter))
    { Error=TEXT("Effect clock conversion requires a positive sourced ratio, a supported owner-action lifetime and an explicit native boundary."); return false; }
    int64 A=ClockWorldMillisecondsNumerator,B=ClockOwnerActionsDenominator;
    while (B!=0) { const int64 R=A%B; A=B; B=R; }
    WorldUnits=ClockOwnerActionsDenominator/A; ActionUnits=ClockWorldMillisecondsNumerator/A;
    if (Effect.Lifetime.Kind==EOGEffectLifetimeKind::Turns &&
        (Effect.Lifetime.Magnitude<=0 || WorldDurationMilliseconds<=0 ||
         Effect.Lifetime.Magnitude>MAX_int64/ActionUnits || WorldDurationMilliseconds>MAX_int64/WorldUnits ||
         Effect.Lifetime.Magnitude*ActionUnits!=WorldDurationMilliseconds*WorldUnits))
    { Error=TEXT("The exact source clock ratio must match both authored finite lifetimes without overflow."); return false; }
    const bool Periodic=Mechanic==EOGNativeEffectMechanic::PeriodicDamage || Mechanic==EOGNativeEffectMechanic::PeriodicHealing;
    if (Periodic && (WorldTickIntervalMilliseconds<=0 || WorldTickIntervalMilliseconds>MAX_int64/WorldUnits ||
        OwnerPulseInterval()>MAX_int64/ActionUnits || WorldTickIntervalMilliseconds*WorldUnits!=OwnerPulseInterval()*ActionUnits))
    { Error=TEXT("Periodic conversion must match the complete authored action cadence and exact World interval."); return false; }
    if (!Periodic && Effect.Lifetime.Kind==EOGEffectLifetimeKind::Encounter)
    { Error=TEXT("An encounter-long nonperiodic effect has no duration or pulse clock to convert."); return false; }
    return true;
}
bool FOGNativeEffectDefinition::MatchesSynergyFamily(const FOGContentId& Family) const
{
    return Family.IsValid() && (Family==Effect.FamilyId || SynergyFamilies.Contains(Family));
}
void FOGNativeEffectDefinition::CollectMechanicalEffectReferences(TArray<FOGContentId>& Out) const
{
    for (const auto& Id:FreezeOtherTurnEffectIds) Out.AddUnique(Id);
    for (const auto& Id:FreezeOtherWorldEffectIds) Out.AddUnique(Id);
    for (const auto& Rule:Rules)
    { Rule.Condition.CollectEffectReferences(Out); Rule.RedirectRecipientCondition.CollectEffectReferences(Out); }
}
bool FOGNativeEffectDefinition::RequiresMechanicalCapabilities() const
{
    return Rules.ContainsByPredicate([](const auto& Rule)
    { return Rule.Condition.RequiresCapabilities() || Rule.RedirectRecipientCondition.RequiresCapabilities(); });
}
void FOGNativeEffectDefinition::CollectFieldReferences(TArray<FOGContentId>& Out) const
{
    for (const auto& Rule:Rules)
    { Rule.Condition.CollectFieldReferences(Out); Rule.RedirectRecipientCondition.CollectFieldReferences(Out); }
}
bool FOGNativeEffectDefinition::RequiresSpatialWitnesses() const
{
    return Rules.ContainsByPredicate([](const auto& Rule)
    { return Rule.Condition.RequiresSpatialWitnesses() || Rule.RedirectRecipientCondition.RequiresSpatialWitnesses(); });
}
bool FOGNativeEffectDefinition::operator==(const FOGNativeEffectDefinition& V) const
{
    return Effect.EffectId==V.Effect.EffectId && Effect.FamilyId==V.Effect.FamilyId && SynergyFamilies==V.SynergyFamilies &&
        Effect.MechanicKind==V.Effect.MechanicKind && Effect.PotencyTier==V.Effect.PotencyTier &&
        Effect.MaxStacks==V.Effect.MaxStacks && Effect.Lifetime.Kind==V.Effect.Lifetime.Kind &&
        Effect.Lifetime.Magnitude==V.Effect.Lifetime.Magnitude && SamePriority(Effect.RulePriority,V.Effect.RulePriority) &&
        Effect.MetadataTags==V.Effect.MetadataTags && OriginalSourceReference==V.OriginalSourceReference &&
        DisplayName.EqualTo(V.DisplayName) && Mechanic==V.Mechanic && Stacking==V.Stacking && Clock==V.Clock &&
        OwnerActionSkills==V.OwnerActionSkills && OwnerActionVersions==V.OwnerActionVersions &&
        TurnPulseIntervalActions==V.TurnPulseIntervalActions && bUseOwnerActionClockInWorld==V.bUseOwnerActionClockInWorld &&
        bAdvanceOnCancelledWorldAction==V.bAdvanceOnCancelledWorldAction &&
        WorldDurationMilliseconds==V.WorldDurationMilliseconds && WorldTickIntervalMilliseconds==V.WorldTickIntervalMilliseconds &&
        ClockWorldMillisecondsNumerator==V.ClockWorldMillisecondsNumerator && ClockOwnerActionsDenominator==V.ClockOwnerActionsDenominator &&
        ClockConversionBoundary==V.ClockConversionBoundary &&
        bPerSource==V.bPerSource && bBeneficial==V.bBeneficial && bDispellable==V.bDispellable &&
        bRemoveOnDefeat==V.bRemoveOnDefeat && bAdvanceInTurnReserve==V.bAdvanceInTurnReserve && bRefillBarrierOnRefresh==V.bRefillBarrierOnRefresh &&
        FreezeOtherTurnEffectIds==V.FreezeOtherTurnEffectIds && FreezeOtherWorldEffectIds==V.FreezeOtherWorldEffectIds && Modifiers==V.Modifiers && Rules==V.Rules && FlatMagnitude==V.FlatMagnitude && AttackScalingBps==V.AttackScalingBps &&
        DefenseScalingBps==V.DefenseScalingBps && MaxHpScalingBps==V.MaxHpScalingBps &&
        ReactionMagnitude==V.ReactionMagnitude && ReactionScalingBps==V.ReactionScalingBps;
}
bool FOGNativeAbilityEffectOperation::CanRemoveEffect(const FOGNativeEffectDefinition& D) const
{
    if (!RemovalPriority.SourceRuleId.IsValid()) return false;
    if (!D.bDispellable)
        return bOverrideUndispellable && RemovalPriority.Authority>0 && RemovalPriority.Authority>D.Effect.RulePriority.Authority;
    return FOGRulePriority::Compare(RemovalPriority,D.Effect.RulePriority)>=0;
}
bool FOGNativeAbilityEffectOperation::Validate(FString& Error) const
{
    if (!Condition.Validate(Error)) return false;
    const bool bDetonation=Operation==EOGNativeEffectOperation::DetonateEffect;
    const bool bDispel=Operation==EOGNativeEffectOperation::DispelEffect || Operation==EOGNativeEffectOperation::DispelFamily || bDetonation;
    if (bDetonation)
    {
        if (DetonationPulsePolicy==EOGNativeDetonationPulsePolicy::Unspecified ||
            static_cast<uint8>(DetonationPulsePolicy)>static_cast<uint8>(EOGNativeDetonationPulsePolicy::RemainingScheduled) ||
            DetonationCredit==EOGNativeDetonationCredit::Unspecified ||
            static_cast<uint8>(DetonationCredit)>static_cast<uint8>(EOGNativeDetonationCredit::ActingSource) ||
            (DetonationPulsePolicy==EOGNativeDetonationPulsePolicy::ExplicitCount?DetonationPulseCount<=0:DetonationPulseCount!=0) ||
            Stacks!=1)
        { Error=TEXT("Detonation requires an explicit positive pulse count or finite remaining schedule, one actual credit policy and no unrelated application stacks."); return false; }
    }
    else if (DetonationPulsePolicy!=EOGNativeDetonationPulsePolicy::Unspecified || DetonationPulseCount!=0 ||
        DetonationCredit!=EOGNativeDetonationCredit::Unspecified)
    { Error=TEXT("Only an authored detonation can supply its pulse and credit terms."); return false; }
    const bool bComposed=IsComposedApplication();
    const bool bMoved=IsMovedApplication();
    const bool bRemoves=bDispel || bMoved || Operation==EOGNativeEffectOperation::ReplaceEffect;
    if (bOverrideUndispellable && (!bRemoves || RemovalPriority.Authority<=0))
    { Error=TEXT("Overriding normal status unremovability requires an explicitly sourced higher-Authority removal operation."); return false; }
    if (bMoved!=bReauthorTransferredEffect)
    { Error=TEXT("Transfer/theft requires explicit reapplication credit to the acting source; no credit change is inferred."); return false; }
    const bool bHasDispelScope=MinimumDispelPotencyTier!=-1 || MaximumDispelPotencyTier!=-1 || !AllowedDispelMechanics.IsEmpty();
    if ((!bDispel && !bComposed && bHasDispelScope) || MinimumDispelPotencyTier< -1 || MaximumDispelPotencyTier< -1 ||
        (MinimumDispelPotencyTier>=0 && MaximumDispelPotencyTier>=0 && MaximumDispelPotencyTier<MinimumDispelPotencyTier))
    { Error=TEXT("Only authored cleanse operations may constrain effect grade or mechanic."); return false; }
    TSet<EOGNativeEffectMechanic> Mechanics;
    for (const auto Mechanic:AllowedDispelMechanics)
    {
        if (static_cast<uint8>(Mechanic)>static_cast<uint8>(EOGNativeEffectMechanic::ClockIsolation) || Mechanics.Contains(Mechanic))
        { Error=TEXT("Cleanse mechanism constraints require distinct existing mechanics."); return false; }
        Mechanics.Add(Mechanic);
    }
    if (!Id.IsValid() || static_cast<uint8>(Operation)>static_cast<uint8>(EOGNativeEffectOperation::DetonateEffect) ||
        static_cast<uint8>(DispelSelection)>static_cast<uint8>(EOGNativeDispelSelection::Harmful) ||
        Stacks<1 || Stacks>10000 || ApplicationChanceBps<0 || ApplicationChanceBps>10000 ||
        MaximumRemovals<1 || ((bRemoves || Operation==EOGNativeEffectOperation::EndField) && !RemovalPriority.SourceRuleId.IsValid()))
    { Error=TEXT("Effect operations require a real ID, explicit stack/chance/removal bounds and sourced removal priority."); return false; }
    if (bUseControlRankChannel && (!IsEffectApplication() || bToSource))
    { Error=TEXT("Only authored control effects applied to a target may select the control Rank channel."); return false; }
    if (!RankChannelBypassSourceReference.IsEmpty() &&
        (!IsEffectApplication() || bToSource || RankChannelBypassSourceReference.TrimStartAndEnd().IsEmpty()))
    { Error=TEXT("Only a target effect application with explicit original authority may bypass its selected Rank channel."); return false; }
    if (bComposed)
    {
        if (!SourceEffectId.IsValid() || MagnitudeInheritance==EOGNativeEffectMagnitudeInheritance::Unspecified ||
            static_cast<uint8>(MagnitudeInheritance)>static_cast<uint8>(EOGNativeEffectMagnitudeInheritance::SourceSnapshot) ||
            LifetimeInheritance==EOGNativeEffectLifetimeInheritance::Unspecified ||
            static_cast<uint8>(LifetimeInheritance)>static_cast<uint8>(EOGNativeEffectLifetimeInheritance::SourceRemainingCapped) ||
            (Operation==EOGNativeEffectOperation::PropagateEffect && bToSource))
        { Error=TEXT("Effect composition requires an exact source status and explicit magnitude/lifetime policies."); return false; }
        if (bMoved && (Id!=SourceEffectId || bToSource || !bCopySourceStacks ||
            MagnitudeInheritance!=EOGNativeEffectMagnitudeInheritance::SourceSnapshot ||
            LifetimeInheritance!=EOGNativeEffectLifetimeInheritance::SourceRemainingCapped))
        { Error=TEXT("Status movement requires the same exact definition, selected other participant and complete remaining snapshot."); return false; }
    }
    else if (!SourceEffectId.IsEmpty() || MagnitudeInheritance!=EOGNativeEffectMagnitudeInheritance::Unspecified ||
        LifetimeInheritance!=EOGNativeEffectLifetimeInheritance::Unspecified || bCopySourceStacks || bCopyRemainingLayerBalance)
    { Error=TEXT("Only actual composed applications may inherit a source instance."); return false; }
    const bool Resource=Operation==EOGNativeEffectOperation::ResourceChange || Operation==EOGNativeEffectOperation::ResourceConversion;
    if (Resource)
    {
        const bool Conversion=Operation==EOGNativeEffectOperation::ResourceConversion;
        if (ResourceAmount==0 || ResourceAmount==MIN_int64 || (Conversion && ResourceAmount<0) ||
            (Conversion ? !DestinationResourceId.IsValid() : !DestinationResourceId.IsEmpty()) ||
            ConversionNumerator<1 || ConversionDenominator<1 ||
            (!Conversion && (ConversionNumerator!=1 || ConversionDenominator!=1 || bResourceDestinationIsSource)) ||
            CanonicalOperationVersion!=0 || !CanonicalState.IsNone() || CanonicalMagnitudeBps!=0 ||
            !CanonicalEquipmentSlot.IsEmpty() || bAllowEmptyEquipmentSlot || Stacks!=1 || bOnlyOwnSource)
        { Error=TEXT("Resource operations need exact admitted meters, integer amounts and an explicit conversion ratio."); return false; }
        return true;
    }
    if (ResourceAmount!=0 || !DestinationResourceId.IsEmpty() || bResourceDestinationIsSource ||
        ConversionNumerator!=1 || ConversionDenominator!=1 || bDiscardResourceOverflow)
    { Error=TEXT("Only resource operations may declare resource transformation parameters."); return false; }
    if (Operation==EOGNativeEffectOperation::CanonicalOperation)
    {
        bool Harmful=false;
        return FOGCanonicalCombatOperations::Validate(*this,Harmful,Error);
    }
    if (CanonicalOperationVersion!=0 || !CanonicalState.IsNone() || CanonicalMagnitudeBps!=0 ||
        !CanonicalEquipmentSlot.IsEmpty() || bAllowEmptyEquipmentSlot)
    { Error=TEXT("Only a canonical operation may declare canonical operation parameters."); return false; }
    if ((Operation==EOGNativeEffectOperation::BeginField || Operation==EOGNativeEffectOperation::EndField) &&
        (Stacks!=1 || DispelSelection!=EOGNativeDispelSelection::Any ||
            (Operation==EOGNativeEffectOperation::BeginField && (bOnlyOwnSource || MaximumRemovals!=1 || !RemovalPriority.SourceRuleId.IsEmpty()))))
    { Error=TEXT("Field operations use their actual authored field authority rather than status stack or cleanse parameters."); return false; }
    return true;
}
bool FOGNativeAbilityEffectOperation::operator==(const FOGNativeAbilityEffectOperation& V) const
{
    return Condition==V.Condition && Operation==V.Operation && Id==V.Id && bToSource==V.bToSource && bBeforePackets==V.bBeforePackets &&
        Stacks==V.Stacks && ApplicationChanceBps==V.ApplicationChanceBps && bUseControlRankChannel==V.bUseControlRankChannel && MaximumRemovals==V.MaximumRemovals &&
        RankChannelBypassSourceReference==V.RankChannelBypassSourceReference && bOnlyOwnSource==V.bOnlyOwnSource && DispelSelection==V.DispelSelection &&
        MinimumDispelPotencyTier==V.MinimumDispelPotencyTier && MaximumDispelPotencyTier==V.MaximumDispelPotencyTier &&
        AllowedDispelMechanics==V.AllowedDispelMechanics && SamePriority(RemovalPriority,V.RemovalPriority) &&
        bOverrideUndispellable==V.bOverrideUndispellable && bReauthorTransferredEffect==V.bReauthorTransferredEffect &&
        CanonicalOperationVersion==V.CanonicalOperationVersion && CanonicalState==V.CanonicalState &&
        CanonicalMagnitudeBps==V.CanonicalMagnitudeBps && CanonicalEquipmentSlot==V.CanonicalEquipmentSlot &&
        bAllowEmptyEquipmentSlot==V.bAllowEmptyEquipmentSlot && ResourceAmount==V.ResourceAmount &&
        DestinationResourceId==V.DestinationResourceId && bResourceDestinationIsSource==V.bResourceDestinationIsSource &&
        ConversionNumerator==V.ConversionNumerator && ConversionDenominator==V.ConversionDenominator &&
        bDiscardResourceOverflow==V.bDiscardResourceOverflow && SourceEffectId==V.SourceEffectId &&
        MagnitudeInheritance==V.MagnitudeInheritance && LifetimeInheritance==V.LifetimeInheritance &&
        bCopySourceStacks==V.bCopySourceStacks && bCopyRemainingLayerBalance==V.bCopyRemainingLayerBalance &&
        DetonationPulsePolicy==V.DetonationPulsePolicy && DetonationPulseCount==V.DetonationPulseCount &&
        DetonationCredit==V.DetonationCredit;
}
bool FOGNativeEffectInstance::operator==(const FOGNativeEffectInstance& V) const
{
    return InstanceId==V.InstanceId && EffectId==V.EffectId && SourceUnitId==V.SourceUnitId &&
        CompositionParentInstanceId==V.CompositionParentInstanceId && CompositionParentHolderId==V.CompositionParentHolderId &&
        CompositionParentEffectId==V.CompositionParentEffectId &&
        SourceSkillId==V.SourceSkillId && SourceVersionId==V.SourceVersionId && SourceAbilityKey==V.SourceAbilityKey &&
        ReturnedBy==V.ReturnedBy &&
        ClockUnitId==V.ClockUnitId && Stacks==V.Stacks &&
        StackContributions==V.StackContributions && LegacyUnattributedStacks==V.LegacyUnattributedStacks &&
        RemainingActions==V.RemainingActions && AppliedAtOwnerAction==V.AppliedAtOwnerAction &&
        NextOwnerPulseActions==V.NextOwnerPulseActions &&
        ExpiresAtWorldMilliseconds==V.ExpiresAtWorldMilliseconds && NextWorldTickMilliseconds==V.NextWorldTickMilliseconds &&
        WorldTickIntervalMilliseconds==V.WorldTickIntervalMilliseconds &&
        bUsesExactClock==V.bUsesExactClock && ExactClockRemainingUnits==V.ExactClockRemainingUnits &&
        ExactClockNextPulseUnits==V.ExactClockNextPulseUnits && ExactClockConversionSequence==V.ExactClockConversionSequence &&
        ExactClockPulseCarryUnits==V.ExactClockPulseCarryUnits &&
        MagnitudePerStack==V.MagnitudePerStack && BarrierRemaining==V.BarrierRemaining;
}
bool UOGNativeCombatEffect::ValidateDefinition_Implementation(FString& Error) const
{
    return Super::ValidateDefinition_Implementation(Error) && System==TEXT("effect") &&
        DefinitionId==Specification.Effect.EffectId && Specification.Validate(Error);
}

void UOGNativeCombatEffect::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    TArray<FOGContentId> Ids; Specification.CollectMechanicalEffectReferences(Ids);
    for (const auto& Id:Ids)
    {
        FOGDefinitionReference Ref;
        Ref.System=TEXT("effect"); Ref.Id=Id; Out.Add(Ref);
    }
    TArray<FOGContentId> Fields; Specification.CollectFieldReferences(Fields);
    for (const auto& Id:Fields)
    { FOGDefinitionReference Ref; Ref.System=UOGNativeCombatFieldDefinition::SystemId(); Ref.Id=Id; Out.Add(Ref); }
}
bool UOGNativeCombatEffect::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    TArray<FOGContentId> Ids; Specification.CollectMechanicalEffectReferences(Ids);
    for (const auto& Id:Ids)
    {
        const auto* Target=Cast<UOGNativeCombatEffect>(Resolve(TEXT("effect"),Id));
        if (!Target || Target->Specification.Effect.EffectId!=Id)
        { Error=TEXT("Native mechanical effect references a missing or mismatched exact definition."); return false; }
    }
    TArray<FOGContentId> Fields; Specification.CollectFieldReferences(Fields);
    for (const auto& Id:Fields)
    {
        const auto* Field=Cast<UOGNativeCombatFieldDefinition>(Resolve(UOGNativeCombatFieldDefinition::SystemId(),Id));
        if (!Field || Field->Specification.FieldId!=Id || !Field->ValidateDefinition(Error))
        { if (Error.IsEmpty()) Error=TEXT("Native field membership requires its exact installed field authority."); return false; }
    }
    return true;
}
