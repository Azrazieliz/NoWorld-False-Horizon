#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGNativeCombatMechanism.h"

namespace
{
bool ValidateProgram(const TArray<FOGNativeCompositionNode>& Program,
    const TArray<FOGNativeAbilityEffectOperation>& Effects,bool Before,FString& Error)
{
    if (Program.IsEmpty()) return true;
    TArray<int32> Parents; Parents.Init(0,Program.Num());
    TSet<int32> Operations;
    for (int32 Index=0;Index<Program.Num();++Index)
    {
        const auto& N=Program[Index];
        if (!N.Condition.Validate(Error) || static_cast<uint8>(N.Kind)>static_cast<uint8>(EOGNativeCompositionKind::ConcurrentRecipients)) return false;
        if (N.Kind==EOGNativeCompositionKind::ConcurrentRecipients && Index!=Program.Num()-1)
        { Error=TEXT("Cross-recipient concurrency is the actual phase root, not a local recipient block."); return false; }
        if (N.Kind==EOGNativeCompositionKind::Operation)
        {
            if (!N.Children.IsEmpty() || !Effects.IsValidIndex(N.OperationIndex) ||
                Effects[N.OperationIndex].bBeforePackets!=Before || Operations.Contains(N.OperationIndex))
            { Error=TEXT("Composed effect leaf requires one distinct operation in its actual execution phase."); return false; }
            Operations.Add(N.OperationIndex);
        }
        else if (N.Children.IsEmpty() || N.OperationIndex!=INDEX_NONE)
        { Error=TEXT("A composed mechanical block requires children and cannot impersonate an operation."); return false; }
        for (const int32 Child:N.Children)
        {
            if (Child<0 || Child>=Index || ++Parents[Child]!=1)
            { Error=TEXT("Effect composition must be a rooted acyclic ownership tree."); return false; }
        }
    }
    for (int32 Index=0;Index<Program.Num()-1;++Index) if (Parents[Index]!=1)
    { Error=TEXT("Effect composition contains an unreachable operation block."); return false; }
    for (int32 Index=0;Index<Effects.Num();++Index)
        if (Effects[Index].bBeforePackets==Before && !Operations.Contains(Index))
        { Error=TEXT("Composed effect program omits an authored operation in its phase."); return false; }
    return true;
}
}

bool FOGNativeAbilityPacket::operator==(const FOGNativeAbilityPacket& V) const
{
    return Condition==V.Condition && RulePriority.Authority==V.RulePriority.Authority && RulePriority.Specificity==V.RulePriority.Specificity &&
        RulePriority.SourceRank==V.RulePriority.SourceRank && RulePriority.SourceRuleId==V.RulePriority.SourceRuleId &&
        Effect==V.Effect && Scaling==V.Scaling && FlatAmount==V.FlatAmount && DefenseReference==V.DefenseReference &&
        FixedDefenseReference==V.FixedDefenseReference && NegativeDefenseBase==V.NegativeDefenseBase &&
        DamageType==V.DamageType && DamageConversionSourceEffectId==V.DamageConversionSourceEffectId &&
        ConvertedDamageType==V.ConvertedDamageType && Repeats==V.Repeats && bCanCrit==V.bCanCrit &&
        bCanBeBlocked==V.bCanBeBlocked && bAllowHitOverflow==V.bAllowHitOverflow &&
        RankDamageBypassSourceReference==V.RankDamageBypassSourceReference;
}
FOGLargeNumber FOGNativeAbilityPacket::ResolveDefenseReference(const FOGCombatStats& SourceStats) const
{
    switch (DefenseReference)
    {
    case EOGNativeDefenseReference::Attack: return SourceStats.Attack;
    case EOGNativeDefenseReference::MaxHp: return SourceStats.MaxHp;
    case EOGNativeDefenseReference::Defense: return SourceStats.Defense;
    case EOGNativeDefenseReference::Fixed: return FixedDefenseReference;
    default: return {};
    }
}
bool FOGNativeAbilityDefinition::operator==(const FOGNativeAbilityDefinition& V) const
{
    return IdentityId==V.IdentityId && VersionId==V.VersionId && SkillId==V.SkillId &&
        OriginalSourceReference==V.OriginalSourceReference && MotionSemantic==V.MotionSemantic &&
        RequiredSourceCapabilities==V.RequiredSourceCapabilities && SourceEffectReadiness==V.SourceEffectReadiness &&
        RequiredEarlierResolvedOwnSkill==V.RequiredEarlierResolvedOwnSkill &&
        SourceAcceptanceCondition==V.SourceAcceptanceCondition && RecipientAcceptanceCondition==V.RecipientAcceptanceCondition &&
        bNoResourceCost==V.bNoResourceCost && ResourceCosts==V.ResourceCosts &&
        SourceNonlethalHpCost==V.SourceNonlethalHpCost && SourceHpReadiness==V.SourceHpReadiness &&
        SourceHpThresholdBps==V.SourceHpThresholdBps && ResourceChanges==V.ResourceChanges && CooldownOwnerActions==V.CooldownOwnerActions && Targets==V.Targets &&
        bIncludeSelf==V.bIncludeSelf && Packets==V.Packets && Effects==V.Effects &&
        bAllowReturnedRecipientEffects==V.bAllowReturnedRecipientEffects &&
        BeforeEffectProgram==V.BeforeEffectProgram && AfterEffectProgram==V.AfterEffectProgram && TurnActionValueDelta==V.TurnActionValueDelta;
}
bool FOGNativeAbilityDefinition::MatchesSource(const FOGContentId& Identity,const FOGContentId& Version) const
{ return (IdentityId.IsEmpty() || IdentityId==Identity) && (VersionId.IsEmpty() || VersionId==Version); }
bool FOGNativeAbilityDefinition::AllowsReturnedContact() const
{
    if (TurnActionValueDelta!=0) return false;
    if (Effects.IsEmpty()) return BeforeEffectProgram.IsEmpty() && AfterEffectProgram.IsEmpty();
    if (!bAllowReturnedRecipientEffects) return false;
    // The existing controller can apply status, including periodic status,
    // or dispel under its own eligibility. It cannot inherit independent
    // canonical, field, resource or other ownership-changing operations.
    for (const auto& Op:Effects)
        if (!Op.bToSource && Op.Operation!=EOGNativeEffectOperation::Apply &&
            Op.Operation!=EOGNativeEffectOperation::DispelEffect && Op.Operation!=EOGNativeEffectOperation::DispelFamily)
            return false;
    return true;
}
bool FOGNativeAbilityDefinition::Validate(FString& Error) const
{
    Error.Reset();
    if ((!IdentityId.IsEmpty() && !IdentityId.IsValid()) || (!VersionId.IsEmpty() && !VersionId.IsValid()) || !SkillId.IsValid() ||
        IdentityId.Value.StartsWith(TEXT("diagnostic:")) || VersionId.Value.StartsWith(TEXT("diagnostic:")) ||
        SkillId.Value.StartsWith(TEXT("diagnostic:")) || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        static_cast<uint8>(Targets)>static_cast<uint8>(EOGNativeAbilityTargets::AllAllies) ||
        (Packets.IsEmpty() && ResourceChanges.IsEmpty() && Effects.IsEmpty() && TurnActionValueDelta==0) ||
        TurnActionValueDelta==MIN_int64 || Packets.Num()>4096 || Effects.Num()>4096)
    { Error=TEXT("Native ability needs valid optional source restrictions, skill, provenance and packets."); return false; }
    if (!IdentityId.IsEmpty() && !VersionId.IsEmpty() && FOGNativeCombatMechanisms::FindForSkill(IdentityId,VersionId,SkillId))
    { Error=TEXT("This exact skill has an installed specialized executor; ordinary packets cannot replace it."); return false; }
    if (!SourceNonlethalHpCost.HasValidExactEncoding() || SourceNonlethalHpCost.GetSign()<0 ||
        bNoResourceCost!=(ResourceCosts.IsEmpty() && SourceNonlethalHpCost.IsZero()) || CooldownOwnerActions<0)
    { Error=TEXT("Declare either no cost or exact typed costs and a valid own-action cooldown."); return false; }
    if (static_cast<uint8>(SourceHpReadiness)>static_cast<uint8>(EOGNativeHpReadiness::AtLeast) ||
        SourceHpThresholdBps<0 || SourceHpThresholdBps>10000 ||
        (SourceHpReadiness==EOGNativeHpReadiness::None && SourceHpThresholdBps!=0))
    { Error=TEXT("A source HP readiness condition requires an exact ratio and explicit comparison."); return false; }
    if (!RequiredEarlierResolvedOwnSkill.IsEmpty() && !RequiredEarlierResolvedOwnSkill.IsValid())
    { Error=TEXT("Prior-action readiness must name an exact previously resolved skill."); return false; }
    if (!SourceAcceptanceCondition.Validate(Error) || !RecipientAcceptanceCondition.Validate(Error)) return false;
    TSet<FName> Capabilities;
    for (const FName Capability:RequiredSourceCapabilities)
    {
        if (Capability.IsNone() || Capabilities.Contains(Capability))
        { Error=TEXT("Ability constitution requirements must be explicit, distinct capabilities."); return false; }
        Capabilities.Add(Capability);
    }
    TSet<FOGContentId> ReadyEffects;
    for (const auto& Condition:SourceEffectReadiness)
    {
        if (!Condition.EffectId.IsValid() || ReadyEffects.Contains(Condition.EffectId))
        { Error=TEXT("Effect readiness requires distinct exact effect IDs without contradictory conditions."); return false; }
        ReadyEffects.Add(Condition.EffectId);
    }
    for (const auto* Rows:{&ResourceCosts,&ResourceChanges})
    {
        TSet<FOGContentId> Resources;
        for (const auto& Row:*Rows)
        {
            if (!Row.ResourceId.IsValid() || Resources.Contains(Row.ResourceId) || Row.Amount==0 ||
                Row.Amount==MIN_int64 || (Rows==&ResourceCosts && Row.Amount<0))
            { Error=TEXT("Resource costs/changes require distinct valid IDs and safe explicit nonzero amounts."); return false; }
            Resources.Add(Row.ResourceId);
        }
    }
    for (const auto& Effect:Effects) if (!Effect.Validate(Error)) return false;
    if (!ValidateProgram(BeforeEffectProgram,Effects,true,Error) || !ValidateProgram(AfterEffectProgram,Effects,false,Error)) return false;
    if (bAllowReturnedRecipientEffects && (Effects.IsEmpty() || !AllowsReturnedContact()))
    { Error=TEXT("Returned status authority requires explicit, independently executable recipient effects."); return false; }
    for (const auto& Packet:Packets)
    {
        if (!Packet.Condition.Validate(Error)) return false;
        if ((Packet.RulePriority.SourceRuleId.IsEmpty() && (Packet.RulePriority.Authority!=0 || Packet.RulePriority.Specificity!=0 || Packet.RulePriority.SourceRank!=0)) ||
            (!Packet.RulePriority.SourceRuleId.IsEmpty() && !Packet.RulePriority.SourceRuleId.IsValid()))
        { Error=TEXT("Exceptional packet Authority requires an exact authored rule identity."); return false; }
        if (static_cast<uint8>(Packet.Effect)>static_cast<uint8>(EOGNativeAbilityEffect::Healing) ||
            static_cast<uint8>(Packet.DamageType)>static_cast<uint8>(EOGBaseDamageType::TrueDamage) ||
            static_cast<uint8>(Packet.DefenseReference)>static_cast<uint8>(EOGNativeDefenseReference::Fixed) ||
            Packet.Repeats<1 || Packet.Repeats>10000 || Packet.FlatAmount.GetSign()<0 ||
            (Packet.Scaling.IsEmpty() && Packet.FlatAmount.GetSign()<=0))
        { Error=TEXT("Native packet kind, repeat count or scaling is invalid."); return false; }
        TSet<EOGNativeScaleStat> Stats;
        TSet<FOGContentId> SourceStackEffects,TargetStackEffects;
        TSet<EOGNativeReactionMagnitude> ReactionMagnitudes;
        for (const auto& Scale:Packet.Scaling)
        {
            const bool bEffectStacks=Scale.IsEffectStackScale();
            const bool bReaction=Scale.IsReactionScale();
            auto& SeenEffects=Scale.Stat==EOGNativeScaleStat::SourceExactEffectStacks?SourceStackEffects:TargetStackEffects;
            if (static_cast<uint8>(Scale.Stat)>static_cast<uint8>(EOGNativeScaleStat::TriggerReceiptMagnitude) ||
                (Scale.Stat==EOGNativeScaleStat::TargetCurrentNominalHp && Packet.Effect!=EOGNativeAbilityEffect::Healing) ||
                static_cast<uint8>(Scale.ReactionMagnitude)>static_cast<uint8>(EOGNativeReactionMagnitude::RedirectedDamage) ||
                (bReaction?(Scale.ReactionMagnitude==EOGNativeReactionMagnitude::Unspecified || ReactionMagnitudes.Contains(Scale.ReactionMagnitude)):
                    Scale.ReactionMagnitude!=EOGNativeReactionMagnitude::Unspecified) ||
                Scale.MultiplierBps<=0 || (bEffectStacks?
                    (!Scale.EffectStackTypeId.IsValid() || SeenEffects.Contains(Scale.EffectStackTypeId)):
                    (!Scale.EffectStackTypeId.IsEmpty() || (!bReaction && Stats.Contains(Scale.Stat)))))
            { Error=TEXT("Native scaling needs explicit distinct weighted stats, exact status counts or supported causal receipt quantities."); return false; }
            if (bEffectStacks) SeenEffects.Add(Scale.EffectStackTypeId);
            else if (bReaction) ReactionMagnitudes.Add(Scale.ReactionMagnitude);
            else Stats.Add(Scale.Stat);
        }
        if (Packet.Effect==EOGNativeAbilityEffect::Healing &&
            (Packet.bCanCrit || Packet.bCanBeBlocked || Packet.bAllowHitOverflow ||
             Packet.DefenseReference!=EOGNativeDefenseReference::Unspecified || Packet.DamageType!=EOGBaseDamageType::Physical))
        { Error=TEXT("Ordinary healing does not support damage-only flags; use its exact registered mechanic."); return false; }
        if (!Packet.RankDamageBypassSourceReference.IsEmpty() &&
            (Packet.Effect!=EOGNativeAbilityEffect::Damage || Packet.RankDamageBypassSourceReference.TrimStartAndEnd().IsEmpty()))
        { Error=TEXT("Only a damage packet with explicit original authority may bypass damage Rank suppression."); return false; }
        const bool bConvertsDamage=!Packet.DamageConversionSourceEffectId.IsEmpty();
        if (bConvertsDamage ?
            (!Packet.DamageConversionSourceEffectId.IsValid() || Packet.Effect!=EOGNativeAbilityEffect::Damage ||
             static_cast<uint8>(Packet.ConvertedDamageType)>static_cast<uint8>(EOGBaseDamageType::TrueDamage) ||
             Packet.ConvertedDamageType==Packet.DamageType) :
            Packet.ConvertedDamageType!=EOGBaseDamageType::Physical)
        { Error=TEXT("Damage conversion requires an exact source effect and a distinct authored damage type."); return false; }
        const bool bPhysicalDamage=Packet.Effect==EOGNativeAbilityEffect::Damage &&
            (Packet.DamageType==EOGBaseDamageType::Physical ||
             (bConvertsDamage && Packet.ConvertedDamageType==EOGBaseDamageType::Physical));
        if (!Packet.NegativeDefenseBase.HasValidExactEncoding() || Packet.NegativeDefenseBase.GetSign()<=0 ||
            (!bPhysicalDamage && FOGLargeNumber::Compare(Packet.NegativeDefenseBase,FOGLargeNumber::FromInt64(2))!=0) ||
            (Packet.DefenseReference==EOGNativeDefenseReference::Fixed ?
                (!bPhysicalDamage || !Packet.FixedDefenseReference.HasValidExactEncoding() || Packet.FixedDefenseReference.GetSign()<=0) :
                !Packet.FixedDefenseReference.IsZero()))
        { Error=TEXT("An authored defense base or fixed reference requires a positive physical-damage value."); return false; }
        if (bPhysicalDamage && Packet.DefenseReference==EOGNativeDefenseReference::Unspecified)
        { Error=TEXT("Physical damage requires an explicit authored defense reference."); return false; }
    }
    return true;
}
void FOGNativeAbilityDefinition::CollectFieldReferences(TArray<FOGContentId>& Out) const
{
    SourceAcceptanceCondition.CollectFieldReferences(Out);
    RecipientAcceptanceCondition.CollectFieldReferences(Out);
    for (const auto& Packet:Packets) Packet.Condition.CollectFieldReferences(Out);
    for (const auto& Op:Effects)
    {
        Op.Condition.CollectFieldReferences(Out);
        if (Op.Operation==EOGNativeEffectOperation::BeginField || Op.Operation==EOGNativeEffectOperation::EndField) Out.AddUnique(Op.Id);
    }
    for (const auto* Program:{&BeforeEffectProgram,&AfterEffectProgram})
        for (const auto& Node:*Program) Node.Condition.CollectFieldReferences(Out);
}
void FOGNativeAbilityDefinition::CollectMechanicalEffectReferences(TArray<FOGContentId>& Out) const
{
    SourceAcceptanceCondition.CollectEffectReferences(Out);
    RecipientAcceptanceCondition.CollectEffectReferences(Out);
    for (const auto& Packet:Packets)
    {
        Packet.Condition.CollectEffectReferences(Out);
        if (Packet.DamageConversionSourceEffectId.IsValid()) Out.AddUnique(Packet.DamageConversionSourceEffectId);
        for (const auto& Scale:Packet.Scaling) if (Scale.IsEffectStackScale()) Out.AddUnique(Scale.EffectStackTypeId);
    }
    for (const auto& Effect:Effects)
    {
        Effect.Condition.CollectEffectReferences(Out);
        if (Effect.IsEffectApplication() || Effect.Operation==EOGNativeEffectOperation::DetonateEffect) Out.AddUnique(Effect.Id);
        if (Effect.IsComposedApplication()) Out.AddUnique(Effect.SourceEffectId);
    }
    for (const auto* Program:{&BeforeEffectProgram,&AfterEffectProgram})
        for (const auto& Node:*Program) Node.Condition.CollectEffectReferences(Out);
    for (const auto& Ready:SourceEffectReadiness) Out.AddUnique(Ready.EffectId);
}
bool FOGNativeAbilityDefinition::RequiresMechanicalCapabilities() const
{
    if (!RequiredSourceCapabilities.IsEmpty() || SourceAcceptanceCondition.RequiresCapabilities() ||
        RecipientAcceptanceCondition.RequiresCapabilities()) return true;
    for (const auto& Packet:Packets) if (Packet.Condition.RequiresCapabilities()) return true;
    for (const auto& Effect:Effects) if (Effect.Condition.RequiresCapabilities()) return true;
    for (const auto* Program:{&BeforeEffectProgram,&AfterEffectProgram})
        for (const auto& Node:*Program) if (Node.Condition.RequiresCapabilities()) return true;
    return false;
}
bool FOGNativeAbilityDefinition::RequiresSpatialWitnesses() const
{
    if (SourceAcceptanceCondition.RequiresSpatialWitnesses() || RecipientAcceptanceCondition.RequiresSpatialWitnesses()) return true;
    for (const auto& Packet:Packets) if (Packet.Condition.RequiresSpatialWitnesses()) return true;
    for (const auto& Effect:Effects) if (Effect.Condition.RequiresSpatialWitnesses()) return true;
    for (const auto* Program:{&BeforeEffectProgram,&AfterEffectProgram})
        for (const auto& Node:*Program) if (Node.Condition.RequiresSpatialWitnesses()) return true;
    return false;
}
bool UOGNativeCombatAbility::ValidateInstalled(FString& Error) const
{
    if (HasAnyFlags(RF_Transient|RF_ClassDefaultObject) || !GetPathName().StartsWith(TEXT("/Game/")))
    { Error=TEXT("Native ability must be an installed authored game asset, not a transient command object."); return false; }
    return Definition.Validate(Error);
}
