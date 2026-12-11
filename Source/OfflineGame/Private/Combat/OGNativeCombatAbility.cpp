#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGNativeCombatMechanism.h"

bool FOGNativeAbilityPacket::operator==(const FOGNativeAbilityPacket& V) const
{
    return Effect==V.Effect && Scaling==V.Scaling && FlatAmount==V.FlatAmount && DefenseReference==V.DefenseReference &&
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
        bNoResourceCost==V.bNoResourceCost && ResourceCosts==V.ResourceCosts &&
        SourceNonlethalHpCost==V.SourceNonlethalHpCost && SourceHpReadiness==V.SourceHpReadiness &&
        SourceHpThresholdBps==V.SourceHpThresholdBps && ResourceChanges==V.ResourceChanges && CooldownOwnerActions==V.CooldownOwnerActions && Targets==V.Targets &&
        bIncludeSelf==V.bIncludeSelf && Packets==V.Packets && Effects==V.Effects && TurnActionValueDelta==V.TurnActionValueDelta;
}
bool FOGNativeAbilityDefinition::MatchesSource(const FOGContentId& Identity,const FOGContentId& Version) const
{ return (IdentityId.IsEmpty() || IdentityId==Identity) && (VersionId.IsEmpty() || VersionId==Version); }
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
    for (const auto& Packet:Packets)
    {
        if (static_cast<uint8>(Packet.Effect)>static_cast<uint8>(EOGNativeAbilityEffect::Healing) ||
            static_cast<uint8>(Packet.DamageType)>static_cast<uint8>(EOGBaseDamageType::TrueDamage) ||
            static_cast<uint8>(Packet.DefenseReference)>static_cast<uint8>(EOGNativeDefenseReference::Fixed) ||
            Packet.Repeats<1 || Packet.Repeats>10000 || Packet.FlatAmount.GetSign()<0 ||
            (Packet.Scaling.IsEmpty() && Packet.FlatAmount.GetSign()<=0))
        { Error=TEXT("Native packet kind, repeat count or scaling is invalid."); return false; }
        TSet<EOGNativeScaleStat> Stats;
        TSet<FOGContentId> SourceStackEffects,TargetStackEffects;
        for (const auto& Scale:Packet.Scaling)
        {
            const bool bEffectStacks=Scale.IsEffectStackScale();
            auto& SeenEffects=Scale.Stat==EOGNativeScaleStat::SourceExactEffectStacks?SourceStackEffects:TargetStackEffects;
            if (static_cast<uint8>(Scale.Stat)>static_cast<uint8>(EOGNativeScaleStat::TargetExactEffectStacks) ||
                (Scale.Stat==EOGNativeScaleStat::TargetCurrentNominalHp && Packet.Effect!=EOGNativeAbilityEffect::Healing) ||
                Scale.MultiplierBps<=0 || (bEffectStacks?
                    (!Scale.EffectStackTypeId.IsValid() || SeenEffects.Contains(Scale.EffectStackTypeId)):
                    (!Scale.EffectStackTypeId.IsEmpty() || Stats.Contains(Scale.Stat))))
            { Error=TEXT("Native scaling needs explicit distinct weighted stats or exact status counts."); return false; }
            if (bEffectStacks) SeenEffects.Add(Scale.EffectStackTypeId);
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
bool UOGNativeCombatAbility::ValidateInstalled(FString& Error) const
{
    if (HasAnyFlags(RF_Transient|RF_ClassDefaultObject) || !GetPathName().StartsWith(TEXT("/Game/")))
    { Error=TEXT("Native ability must be an installed authored game asset, not a transient command object."); return false; }
    return Definition.Validate(Error);
}
