#include "Combat/OGTurnBattle.h"
#include "Math/OGCheckedCombatClock.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Random/OGDeterministicRng.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
FString AbilityKey(const FOGContentId& Identity,const FOGContentId& Version,const FOGContentId& Skill)
{ return Identity.ToString()+TEXT("|")+Version.ToString()+TEXT("|")+Skill.ToString(); }
bool ResolveNonlethalHpPayment(const FOGCombatUnitState& Source,const FOGLargeNumber& Cost,
    FOGLargeNumber& Remaining,FString& Error)
{
    if (Cost.IsZero()) return true;
    if (!FOGLargeNumber::TrySubtract(Source.CurrentHp,Cost,Remaining) || Remaining.GetSign()<=0)
    { Error=TEXT("The exact authored HP sacrifice is unaffordable or would defeat its source."); return false; }
    return true;
}
bool ResolvePacketScaleStat(const FOGCombatStats& Source,const FOGCombatStats& EffectiveTarget,const FOGCombatUnitState& Target,
    EOGNativeScaleStat Stat,FOGLargeNumber& Out,FString& Error)
{
    switch (Stat)
    {
    case EOGNativeScaleStat::Attack: Out=Source.Attack; return true;
    case EOGNativeScaleStat::MaxHp: Out=Source.MaxHp; return true;
    case EOGNativeScaleStat::Defense: Out=Source.Defense; return true;
    case EOGNativeScaleStat::TargetAttack: Out=EffectiveTarget.Attack; return true;
    case EOGNativeScaleStat::TargetDefense: Out=EffectiveTarget.Defense; return true;
    case EOGNativeScaleStat::TargetCurrentNominalHp:
        if (Target.CurrentHp.HasValidExactEncoding() && Target.CurrentHp.GetSign()>=0)
        { Out=Target.CurrentHp; return true; }
        break;
    case EOGNativeScaleStat::TargetMissingNominalHp:
        if (FOGLargeNumber::TrySubtract(Target.Stats.MaxHp,Target.CurrentHp,Out) && Out.GetSign()>=0)
            return true;
        break;
    }
    Error=TEXT("Authored packet target vitality cannot be resolved exactly.");
    return false;
}
uint64 AbilitySeed(const FOGTurnBattleState& State,const FOGResolvedCombatAction& Action,int64 Sequence)
{
    const FString Text=State.BattleId.ToString()+Action.SourceUnitId.ToString()+Action.SkillId.ToString()+FString::Printf(TEXT(":%lld"),static_cast<long long>(Sequence));
    FTCHARToUTF8 Bytes(*Text); uint64 Value=14695981039346656037ull;
    for (int32 I=0;I<Bytes.Length();++I) { Value^=static_cast<uint8>(Bytes.Get()[I]); Value*=1099511628211ull; }
    return Value; // ActionId and player-provided JSON cannot reroll an unchanged turn.
}
}
const FOGNativeAbilityDefinition* FOGTurnBattle::FindNativeAbility(const FOGCombatUnitState& Source,const FOGContentId& Skill) const
{
    if (const auto* Delivery=FindNativeProjectileAbility(Source,Skill)) return Delivery;
    if (FOGNativeCombatMechanisms::FindForSkill(Source,Skill)) return nullptr;
    const FOGContentId Any;
    for (const FString& Key:{AbilityKey(Source.IdentityId,Source.SkillSet.CurrentForm,Skill),
        AbilityKey(Source.IdentityId,Any,Skill),AbilityKey(Any,Source.SkillSet.CurrentForm,Skill),AbilityKey(Any,Any,Skill)})
        if (const auto* Found=NativeAbilities.Find(Key)) return Found;
    return nullptr;
}
FString FOGTurnBattle::NativeAbilityStorageKey(const FOGNativeAbilityDefinition& Definition)
{
    return AbilityKey(Definition.IdentityId,Definition.VersionId,Definition.SkillId);
}
const FOGNativeAbilityDefinition* FOGTurnBattle::FindAcceptedWorldCastAbility(
    const FWorldCast& Cast,const FOGCombatUnitState& Owner) const
{
    if (!Cast.AcceptedAbilityKey.IsEmpty())
    {
        const auto* Definition=NativeAbilities.Find(Cast.AcceptedAbilityKey);
        return Definition && Definition->SkillId==Cast.Root.SkillId &&
            Definition->MatchesSource(Owner.IdentityId,Cast.AcceptedVersion) ? Definition : nullptr;
    }
    // Older casts contain no selected definition key. Only an unambiguous
    // immutable scope is evidence; the current form alone is not history.
    const auto HistoricalVersion=Cast.AcceptedVersion.IsValid()?Cast.AcceptedVersion:Cast.Specification.VersionId;
    const FOGNativeAbilityDefinition* Unique=nullptr;
    for (const auto& Pair:NativeAbilities)
    {
        const auto& Definition=Pair.Value;
        if (Definition.SkillId!=Cast.Root.SkillId ||
            (Definition.IdentityId.IsValid() && Definition.IdentityId!=Owner.IdentityId) ||
            (HistoricalVersion.IsValid() && Definition.VersionId.IsValid() && Definition.VersionId!=HistoricalVersion))
            continue;
        if (Unique) return nullptr;
        Unique=&Definition;
    }
    return Unique && (HistoricalVersion.IsValid() || !Unique->VersionId.IsValid()) ? Unique : nullptr;
}
bool FOGTurnBattle::HasCurrentWorldCastAbility(const FWorldCast& Cast,const FOGCombatUnitState& Owner,FString& Error) const
{
    const auto* Accepted=FindAcceptedWorldCastAbility(Cast,Owner);
    if (Accepted && FindNativeAbility(Owner,Cast.Root.SkillId)==Accepted) return true;
    Error=TEXT("Held World cast cannot use a different or unproven same-ID ability definition.");
    return false;
}
FName FOGTurnBattle::ResolveNativeAbilityMotion(const FOGCombatUnitState& Source,const FOGContentId& Skill) const
{
    if (State.ExecutionMode==EOGCombatExecutionMode::World)
        if (const auto* World=FindWorldAbility(Source,Skill); World && !World->MotionSemantic.IsNone()) return World->MotionSemantic;
    if (const auto* Definition=FindNativeAbility(Source,Skill)) return Definition->MotionSemantic;
    return NAME_None;
}
bool FOGTurnBattle::ValidateNativeResource(const FOGCombatUnitState& Unit,const FOGCombatResourceValue& Value,FString& Error) const
{
    const FString Key=Unit.UnitEntityId.ToString()+TEXT("|")+Value.ResourceId.ToString();
    const auto* Specification=NativeResourceSpecifications.Find(Key);
    if (!Specification || !Specification->Validate(Error) || !Value.MatchesSpecification(*Specification))
    { Error=TEXT("Battle resource does not match its admitted owner-specific specification."); return false; }
    int32 Matches=0;
    for (const auto& R:Unit.BattleResources)
        if (R.ResourceId==Value.ResourceId) ++Matches;
    if (Matches!=1)
    { Error=TEXT("Battle resource has no unique canonical meter."); return false; }
    Error.Reset(); return true;
}
bool FOGTurnBattle::ConfigureNativeResource(const FOGEntityId& UnitId,
    const FOGCombatResourceSpecification& Specification,FString& Error)
{
    if (State.Status!=EOGTurnBattleStatus::Running || !Specification.Validate(Error))
    { if (Error.IsEmpty()) Error=TEXT("Resources require a running battle and valid specification."); return false; }
    auto* Unit=FindMutableUnit(UnitId);
    if (!Unit) { Error=TEXT("Combat resource owner is not an actual battle participant."); return false; }
    const FString Key=UnitId.ToString()+TEXT("|")+Specification.ResourceId.ToString();
    const auto* Meter=Unit->BattleResources.FindByPredicate([&](const auto& R){return R.ResourceId==Specification.ResourceId;});
    if (const auto* Existing=NativeResourceSpecifications.Find(Key))
    {
        if (*Existing==Specification && Meter) return ValidateNativeResource(*Unit,*Meter,Error);
        Error=TEXT("An admitted battle resource cannot be changed, reset, or reconstructed from a missing meter."); return false;
    }
    if (Meter)
    { Error=TEXT("An unregistered battle resource cannot be admitted over existing state."); return false; }
    if (NativeOwnerActions.FindRef(UnitId)!=0)
    { Error=TEXT("Opening resource definitions cannot be added after this unit has acted."); return false; }
    FOGCombatResourceValue Value; Value.ResourceId=Specification.ResourceId; Value.DisplayName=Specification.DisplayName;
    Value.Maximum=Specification.Maximum; Value.Value=Specification.OpeningValue;
    if (!TryAdvanceNativeAbilityRevision()) { Error=TEXT("Native ability revision exhausted."); return false; }
    Unit->BattleResources.Add(Value); NativeResourceSpecifications.Add(Key,Specification);
    return true;
}
bool FOGTurnBattle::RegisterNativeAbility(const FOGNativeAbilityDefinition& Definition,FString& Error)
{
    if (State.Status!=EOGTurnBattleStatus::Running) { Error=TEXT("Native abilities require a running battle."); return false; }
    if (!Definition.Validate(Error)) return false;
    if (Definition.RequiresMechanicalCapabilities() && !SourceCapabilities)
    { Error=TEXT("This ability requires installed canonical constitution authority."); return false; }
    if (Definition.RequiresSpatialWitnesses() && !SpatialConditions)
    { Error=TEXT("This ability requires actual bound native spatial-query authority."); return false; }
    TArray<FOGContentId> MechanicalEffects; Definition.CollectMechanicalEffectReferences(MechanicalEffects);
    for (const auto& Id:MechanicalEffects) if (!NativeEffectDefinitions.Contains(Id))
    { Error=TEXT("Mechanical composition references an effect not admitted to this encounter: ")+Id.ToString(); return false; }
    TArray<FOGContentId> Fields; Definition.CollectFieldReferences(Fields);
    for (const auto& Id:Fields) if (!NativeFieldDefinitions.Contains(Id))
    { Error=TEXT("A field operation requires its exact admitted native field definition: ")+Id.ToString(); return false; }
    if (!CanonicalOperations && Definition.Effects.ContainsByPredicate([](const auto& Op){return Op.Operation==EOGNativeEffectOperation::CanonicalOperation;}))
    { Error=TEXT("This ability requires the canonical action operation executor."); return false; }
    if (!State.Units.ContainsByPredicate([this,&Definition](const FOGCombatUnitState& U)
        { return Definition.MatchesSource(U.IdentityId,U.SkillSet.CurrentForm) &&
            !FOGNativeCombatMechanisms::FindForSkill(U,Definition.SkillId) && CanAdmitNativeAbility(U,Definition.SkillId); }))
    { Error=TEXT("Native ability has no matching actual battle participant/owned kit."); return false; }
    for (const auto& Unit:State.Units)
        if (!FOGNativeCombatMechanisms::FindForSkill(Unit,Definition.SkillId) &&
            Definition.MatchesSource(Unit.IdentityId,Unit.SkillSet.CurrentForm) && CanAdmitNativeAbility(Unit,Definition.SkillId))
            for (const auto* Rows:{&Definition.ResourceCosts,&Definition.ResourceChanges})
                for (const auto& Resource:*Rows)
                {
                    const auto* Meter=Unit.BattleResources.FindByPredicate([&](const auto& R){return R.ResourceId==Resource.ResourceId;});
                    if (!Meter || !ValidateNativeResource(Unit,*Meter,Error))
                    { Error=TEXT("A shared ability references a battle resource not admitted for an actual source unit."); return false; }
                }
    for (const auto& Packet:Definition.Packets)
    {
        if (!Packet.DamageConversionSourceEffectId.IsEmpty() && !NativeEffectDefinitions.Contains(Packet.DamageConversionSourceEffectId))
        { Error=TEXT("Packet damage conversion needs an admitted source effect definition."); return false; }
        for (const auto& Scale:Packet.Scaling)
            if (Scale.IsEffectStackScale() && !NativeEffectDefinitions.Contains(Scale.EffectStackTypeId))
            { Error=TEXT("Packet stack scaling needs an admitted exact effect definition."); return false; }
    }
    for (const auto& Condition:Definition.SourceEffectReadiness)
        if (!NativeEffectDefinitions.Contains(Condition.EffectId))
        { Error=TEXT("Ability readiness references an effect not admitted to this encounter."); return false; }
    for (const auto& Operation:Definition.Effects)
        if (Operation.IsEffectApplication())
        {
            const auto* Effect=NativeEffectDefinitions.Find(Operation.Id);
            if (!Effect)
            { Error=TEXT("Shared ability references an effect not admitted to this encounter: ")+Operation.Id.ToString(); return false; }
            if (Operation.bUseControlRankChannel && Effect->bBeneficial)
            { Error=TEXT("A beneficial application cannot select the harmful control Rank channel."); return false; }
            if (Effect->bBeneficial && !Operation.RankChannelBypassSourceReference.IsEmpty())
            { Error=TEXT("A beneficial application cannot declare a harmful Rank bypass."); return false; }
            if (Operation.IsComposedApplication())
            {
                const auto* Original=NativeEffectDefinitions.Find(Operation.SourceEffectId);
                if (!Original)
                { Error=TEXT("Effect composition requires its exact admitted source definition."); return false; }
                if (Operation.LifetimeInheritance==EOGNativeEffectLifetimeInheritance::SourceRemainingCapped &&
                    (Original->Effect.Lifetime.Kind!=Effect->Effect.Lifetime.Kind || Original->Clock!=Effect->Clock))
                { Error=TEXT("A composed remaining lifetime cannot cross authored clock domains."); return false; }
                const bool Layer=Effect->Mechanic==EOGNativeEffectMechanic::Barrier ||
                    Effect->Mechanic==EOGNativeEffectMechanic::OverhealBarrier || Effect->Mechanic==EOGNativeEffectMechanic::OverflowHp;
                if (Operation.bCopyRemainingLayerBalance && (!Layer || Original->Mechanic!=Effect->Mechanic))
                { Error=TEXT("A composed vitality balance requires the same actual source and destination layer kind."); return false; }
            }
        }
    for (const auto& Unit:State.Units)
        if (Definition.MatchesSource(Unit.IdentityId,Unit.SkillSet.CurrentForm) &&
            !FOGNativeCombatMechanisms::FindForSkill(Unit,Definition.SkillId) && CanAdmitNativeAbility(Unit,Definition.SkillId) &&
            !ValidateNativeReactionInputDefinitions(Unit,Definition,Error)) return false;
    const FString Key=AbilityKey(Definition.IdentityId,Definition.VersionId,Definition.SkillId);
    if (const auto* Existing=NativeAbilities.Find(Key))
    {
        if (*Existing==Definition) return true;
        Error=TEXT("An admitted battle ability cannot change midway through an encounter."); return false;
    }
    for (const auto& Pair:NativeAbilities)
        if (Pair.Value.SkillId==Definition.SkillId)
            for (const auto& Unit:State.Units)
                if (Definition.MatchesSource(Unit.IdentityId,Unit.SkillSet.CurrentForm) &&
                    Pair.Value.MatchesSource(Unit.IdentityId,Unit.SkillSet.CurrentForm) &&
                    !FOGNativeCombatMechanisms::FindForSkill(Unit,Definition.SkillId) && CanAdmitNativeAbility(Unit,Definition.SkillId))
                { Error=TEXT("Overlapping source scopes cannot replace an admitted shared ability."); return false; }
    if (!TryAdvanceNativeAbilityRevision()) { Error=TEXT("Native ability revision exhausted."); return false; }
    NativeAbilities.Add(Key,Definition); return true;
}
bool FOGTurnBattle::HasNativeActionExecutor(const FOGCombatUnitState& Source,const FOGContentId& Skill,FString& Error) const
{
    Error.Reset();
    if (SkillAuthority && !HasNativeReactionProof(Source,Skill))
    {
        bool Allowed=false;
        if (!SkillAuthority(Source,Skill,Allowed,Error)) return false;
        if (!Allowed) { Error=TEXT("The actual character no longer owns the required equipment or learned skill authority."); return false; }
    }
    if (const auto* Mechanism=FOGNativeCombatMechanisms::Find(Source))
    {
        if (!Mechanism->ValidateKit(Source.SkillSet,Error)) return false;
        if (Mechanism->Claims(Skill))
        {
            if (Mechanism->SupportsAction(Source,Skill,Error)) return true;
            if (Error.IsEmpty()) Error=TEXT("The owning native mechanism does not admit this action.");
            return false; // Readiness failure never falls through to another executor.
        }
    }
    if (IsNativeAbilityAuthorized(Source,Skill) && FindNativeAbility(Source,Skill)) return true;
    Error=TEXT("No real native executor is registered for this exact source Version and ability."); return false;
}
bool FOGTurnBattle::MatchesNativeAbilityTargetIdentity(const FOGCombatUnitState& Source,const FOGCombatUnitState& Target,
    const FOGNativeAbilityDefinition& Definition)
{
    const bool SameUnit=Target.UnitEntityId==Source.UnitEntityId;
    if (Definition.Targets==EOGNativeAbilityTargets::Self) return SameUnit;
    if (SameUnit && !Definition.bIncludeSelf) return false;
    const bool Allies=Definition.Targets==EOGNativeAbilityTargets::SingleAlly ||
        Definition.Targets==EOGNativeAbilityTargets::AllAllies;
    return (Target.TeamIndex==Source.TeamIndex)==Allies;
}bool FOGTurnBattle::IsNativeAbilityTarget(const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Source,
    const FOGCombatUnitState& Target,const FOGNativeAbilityDefinition& Definition) const
{
    const bool SameUnit=Target.UnitEntityId==Source.UnitEntityId;
    const bool ReserveSelf=SameUnit && Target.Presence==EOGCombatPresence::Reserve &&
        Target.IsAlive() && AllowsNativeReactionSource(Source,Action);
    const bool bLeaderReserveTarget = Definition.Targets == EOGNativeAbilityTargets::AllAllies &&
        Target.Presence == EOGCombatPresence::Reserve && Target.IsAlive() &&
        Target.TeamIndex == Source.TeamIndex && DoesLeaderReactionReachReserves(Source, Action);
    if (!Target.IsLivingFieldTarget() && !ReserveSelf && !bLeaderReserveTarget) return false;
    return MatchesNativeAbilityTargetIdentity(Source,Target,Definition);
}

bool FOGTurnBattle::ExpandNativeAbilityTargets(const FOGResolvedCombatAction& Original,FOGResolvedCombatAction& Expanded,
    bool& Handled,bool& Area,FString& Error) const
{
    Handled=Area=false;
    const auto* Source=FindUnit(Original.SourceUnitId);
    const auto* Definition=Source?FindNativeAbility(*Source,Original.SkillId):nullptr;
    if (!Definition) return true;
    Handled=true; Expanded=Original;
    if (Definition->Targets==EOGNativeAbilityTargets::Self) { Expanded.TargetUnitIds={Source->UnitEntityId}; return true; }
    Area=Definition->Targets==EOGNativeAbilityTargets::AllEnemies || Definition->Targets==EOGNativeAbilityTargets::AllAllies;
    if (!Area) return true;
    Expanded.TargetUnitIds.Reset();
    const bool bReserveArea = Definition->Targets == EOGNativeAbilityTargets::AllAllies &&
        DoesLeaderReactionReachReserves(*Source, Original);
    for (const auto& Unit:State.Units)
        if ((Unit.IsLivingFieldTarget() || (bReserveArea && Unit.Presence == EOGCombatPresence::Reserve)) &&
            IsNativeAbilityTarget(Original,*Source,Unit,*Definition))
            Expanded.TargetUnitIds.Add(Unit.UnitEntityId);
    if (Expanded.TargetUnitIds.IsEmpty()) { Error=TEXT("No eligible active targets for this authored field ability."); return false; }
    if (!Original.TargetUnitIds.IsEmpty() && Expanded.TargetUnitIds.Contains(Original.TargetUnitIds[0]))
    { Expanded.TargetUnitIds.Remove(Original.TargetUnitIds[0]); Expanded.TargetUnitIds.Insert(Original.TargetUnitIds[0],0); }
    return true;
}
bool FOGTurnBattle::QueryNativeSourceCapabilities(const FOGCombatUnitState& Source,const FOGContentId& Skill,bool& Allowed,FString& Error) const
{
    const auto* Definition=FindNativeAbility(Source,Skill);
    if (!Definition) { Allowed=true; return true; }
    return QueryNativeCapabilities(Source,Definition->RequiredSourceCapabilities,Allowed,Error);
}
bool FOGTurnBattle::QueryNativeCapabilities(const FOGCombatUnitState& Source,const TArray<FName>& Required,
    bool& Allowed,FString& Error) const
{
    Allowed=false;
    if (Required.IsEmpty()) { Allowed=true; return true; }
    if (!SourceCapabilities)
    { Error=TEXT("Canonical ability constitution authority is unavailable."); return false; }
    if (!SourceCapabilities(Source,Required,Allowed,Error))
    { if (Error.IsEmpty()) Error=TEXT("Canonical ability constitution could not be evaluated."); return false; }
    return true;
}
bool FOGTurnBattle::ResolveNativePacketDamageType(const FOGCombatUnitState& Source,const FOGNativeAbilityPacket& Packet,
    EOGBaseDamageType& Type,FString& Error) const
{
    Type=Packet.DamageType;
    if (Packet.DamageConversionSourceEffectId.IsEmpty()) return true;
    if (!NativeEffectDefinitions.Contains(Packet.DamageConversionSourceEffectId))
    { Error=TEXT("Packet has no admitted damage conversion effect authority."); return false; }
    if (HasNativeEffect(Source.UnitEntityId,Packet.DamageConversionSourceEffectId,false))
        Type=Packet.ConvertedDamageType;
    return true;
}
bool FOGTurnBattle::ValidateNativePacketCapabilities(const FOGCombatUnitState& Source,const FOGContentId& Skill,FString& Error) const
{
    // An independently accepted launch has already proved its original skill.
    // Its explicit maintenance policy is evaluated by the delivery executor;
    // switching the source's current action/form cannot reinterpret that proof.
    if (HasNativeProjectileProof(Source,Skill)) return true;
    if (SkillAuthority && !HasNativeReactionProof(Source,Skill))
    {
        bool Owned=false;
        if (!SkillAuthority(Source,Skill,Owned,Error)) return false;
        if (!Owned) { Error=TEXT("This physical contact lost its actual granted skill authority."); return false; }
    }
    bool Allowed=false;
    if (!QueryNativeSourceCapabilities(Source,Skill,Allowed,Error)) return false;
    if (!Allowed) { Error=TEXT("The source's canonical constitution no longer supplies the authored ability capability."); return false; }
    return true;
}
bool FOGTurnBattle::ValidateNativeAbility(const FOGResolvedCombatAction& Action,const FOGCombatUnitState& Source,FString& Error,
    bool* AuthorityFailed) const
{
    const auto* Definition=FindNativeAbility(Source,Action.SkillId);
    if (!Definition) return true;
    if (!ValidateNativeReactionInputs(Source,*Definition,Error,AuthorityFailed)) return false;
    if (SkillAuthority && !HasNativeReactionProof(Source,Action.SkillId))
    {
        bool Owned=false;
        if (!SkillAuthority(Source,Action.SkillId,Owned,Error))
        { if (AuthorityFailed) *AuthorityFailed=true; return false; }
        if (!Owned) { Error=TEXT("The character no longer owns this admitted skill grant."); return false; }
    }
    bool Allowed=false;
    if (!QueryNativeSourceCapabilities(Source,Action.SkillId,Allowed,Error))
    { if (AuthorityFailed) *AuthorityFailed=true; return false; }
    if (!Allowed) { Error=TEXT("The source's committed constitution lacks an authored ability capability."); return false; }
    if (State.ExecutionMode == EOGCombatExecutionMode::World && Definition->TurnActionValueDelta != 0 &&
        Definition->Packets.IsEmpty() && Definition->Effects.IsEmpty() && Definition->ResourceChanges.IsEmpty())
    {
        Error = TEXT("This ability changes the Turn timeline only.");
        return false;
    }
    const FString CooldownKey=Source.UnitEntityId.ToString()+TEXT("|")+Action.SkillId.ToString();
    const FWorldCast* PaidCast=WorldExecutionProof.IsSet()?WorldCasts.Find(WorldExecutionProof.GetValue().ActionId):nullptr;
    const bool Continuation=PaidCast && PaidCast->Root.SourceUnitId==Source.UnitEntityId &&
        PaidCast->Root.SkillId==Action.SkillId && WorldExecutionProof.GetValue().SourceUnitId==Source.UnitEntityId;
    const bool AlreadyPaid=Continuation && PaidCast->bCostsPaid;
    if (!Continuation && Definition->RequiredEarlierResolvedOwnSkill.IsValid())
    {
        const auto* History=NativeCompletedSkills.Find(Source.UnitEntityId);
        if (!History || !History->Contains(Definition->RequiredEarlierResolvedOwnSkill))
        { Error=TEXT("This source has not completed the exact authored prerequisite skill in this encounter."); return false; }
    }
    // This is authored acceptance readiness, not a maintenance condition.
    // Once a World cast is held, changes in HP do not re-gate its contacts.
    if (!Continuation && Definition->SourceHpReadiness!=EOGNativeHpReadiness::None)
    {
        int32 Order=0;
        if (Source.Stats.MaxHp.GetSign()<=0 || Source.CurrentHp.GetSign()<0 ||
            !FOGLargeNumber::TryCompareProductsExact(Source.CurrentHp,FOGLargeNumber::FromInt64(10000),
                Source.Stats.MaxHp,FOGLargeNumber::FromInt64(Definition->SourceHpThresholdBps),Order))
        { if (AuthorityFailed) *AuthorityFailed=true; Error=TEXT("Exact authored HP readiness cannot be evaluated."); return false; }
        bool Ready=false;
        switch (Definition->SourceHpReadiness)
        {
        case EOGNativeHpReadiness::Below: Ready=Order<0; break;
        case EOGNativeHpReadiness::AtMost: Ready=Order<=0; break;
        case EOGNativeHpReadiness::Above: Ready=Order>0; break;
        case EOGNativeHpReadiness::AtLeast: Ready=Order>=0; break;
        default: break;
        }
        if (!Ready) { Error=TEXT("The source's nominal HP does not meet the authored readiness condition."); return false; }
    }
    if (!Continuation) for (const auto& Condition:Definition->SourceEffectReadiness)
    {
        if (!NativeEffectDefinitions.Contains(Condition.EffectId))
        { if (AuthorityFailed) *AuthorityFailed=true; Error=TEXT("The required effect definition has no admitted authority."); return false; }
        if (HasNativeEffect(Source.UnitEntityId,Condition.EffectId,false)!=Condition.bRequirePresent)
        { Error=TEXT("The source does not meet the authored effect readiness condition."); return false; }
    }
    if (State.ExecutionMode==EOGCombatExecutionMode::World && FindWorldAbility(Source,Action.SkillId) &&
        !Continuation && State.WorldElapsedMilliseconds<WorldAbilityReadyAt.FindRef(CooldownKey))
    { Error=TEXT("The authored World cooldown is not ready."); return false; }
    if (State.ExecutionMode==EOGCombatExecutionMode::Turn || !FindWorldAbility(Source,Action.SkillId))
    {
        const int64 Completed=NativeOwnerActions.FindRef(Source.UnitEntityId);
        if (!OGCheckedCombatClock::IsNextActionReady(Completed,NativeAbilityReadyActions.FindRef(CooldownKey)))
        { Error=TEXT("The authored own-action cooldown is not ready."); return false; }
        int64 Deadline=0;
        if (Definition->CooldownOwnerActions>0 && !OGCheckedCombatClock::TryAdd(
            Completed,static_cast<int64>(Definition->CooldownOwnerActions)+(Action.InterruptPriority>0?1:2),Deadline))
        { Error=TEXT("The authored own-action cooldown exceeds the current clock representation."); return false; }
    }
    else if (!Continuation)
    {
        int64 Deadline=0;
        if (!OGCheckedCombatClock::TryAdd(State.WorldElapsedMilliseconds,FindWorldAbility(Source,Action.SkillId)->CooldownMilliseconds,Deadline))
        { Error=TEXT("The authored World cooldown exceeds the current clock representation."); return false; }
    }
    for (const auto* Rows:{&Definition->ResourceCosts,&Definition->ResourceChanges})
    for (const auto& Row:*Rows)
    {
        const auto* Resource=Source.BattleResources.FindByPredicate([&](const auto& R){return R.ResourceId==Row.ResourceId;});
        if (!Resource || !ValidateNativeResource(Source,*Resource,Error) ||
            (Rows==&Definition->ResourceCosts && !AlreadyPaid && Resource->Value<Row.Amount))
        { Error=TEXT("An authored battle resource is unavailable or its exact cost is unaffordable."); return false; }
    }
    FOGLargeNumber RemainingHp;
    if (!AlreadyPaid && !ResolveNonlethalHpPayment(Source,Definition->SourceNonlethalHpCost,RemainingHp,Error)) return false;
    TSharedPtr<FJsonObject> Context;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Action.ResolutionJson),Context) ||
        !Context || !Context->Values.IsEmpty())
    { Error=TEXT("Ordinary authored packets do not accept unregistered branches or numerical command overrides."); return false; }
    if (!IsNativeAbilityAuthorized(Source,Action.SkillId) ||
        (Action.InterruptPriority!=0 && !HasNativeReactionProof(Source,Action.SkillId)))
    { Error=TEXT("Ordinary registered ability is not owned or cannot resolve an interrupt."); return false; }
    const bool Self=Definition->Targets==EOGNativeAbilityTargets::Self;
    const bool Single=Self || Definition->Targets==EOGNativeAbilityTargets::SingleAlly || Definition->Targets==EOGNativeAbilityTargets::SingleEnemy;
    const bool FreeAimStart=State.ExecutionMode==EOGCombatExecutionMode::World && WorldExecutionProof.IsSet() &&
        WorldExecutionProof.GetValue().ActionId==Action.ActionId && WorldExecutionProof.GetValue().SourceUnitId==Source.UnitEntityId &&
        Action.TargetUnitIds.IsEmpty() && !Self;
    if (!FreeAimStart && (Action.TargetUnitIds.IsEmpty() || (Single && Action.TargetUnitIds.Num()!=1)))
    { Error=TEXT("Registered ability requires its authored single/field target set."); return false; }
    if (!Continuation)
    {
        bool Accepted=false;
        if (!EvaluateNativeMechanicalCondition(Definition->SourceAcceptanceCondition,Source,Source,Accepted,Error))
        { if (AuthorityFailed) *AuthorityFailed=true; return false; }
        if (!Accepted) { Error=TEXT("The source's authored acceptance condition is not satisfied."); return false; }
        if (Action.TargetUnitIds.IsEmpty() && !Definition->RecipientAcceptanceCondition.Nodes.IsEmpty())
        { Error=TEXT("The authored acceptance requires an actual intended recipient; free aim cannot establish that witness."); return false; }
    }
    TSet<FOGEntityId> Seen;
    for (const auto& Id:Action.TargetUnitIds)
    {
        const auto* Target=FindUnit(Id);
        if (!Target || Seen.Contains(Id) || !IsNativeAbilityTarget(Action,Source,*Target,*Definition))
        { Error=TEXT("Registered ability target is absent, off-field, duplicate or has the wrong allegiance."); return false; }
        if (!Continuation)
        {
            bool Accepted=false;
            if (!EvaluateNativeMechanicalCondition(Definition->RecipientAcceptanceCondition,Source,*Target,Accepted,Error))
            { if (AuthorityFailed) *AuthorityFailed=true; return false; }
            if (!Accepted) { Error=TEXT("An actual recipient does not satisfy the authored acceptance condition."); return false; }
        }
        Seen.Add(Id);
    }
    for (const auto& Packet:Definition->Packets)
        if (Packet.Effect==EOGNativeAbilityEffect::Damage)
        {
            EOGBaseDamageType Type;
            if (!ResolveNativePacketDamageType(Source,Packet,Type,Error))
            { if (AuthorityFailed) *AuthorityFailed=true; return false; }
            if (Type==EOGBaseDamageType::Physical)
            {
                const auto Effective=GetNativeEffectiveStats(Source.UnitEntityId);
                const auto Reference=Packet.ResolveDefenseReference(Effective);
                if (Reference.GetSign()<=0) { Error=TEXT("Authored physical damage requires its positive resolved reference."); return false; }
            }
        }
    return true;
}
bool FOGTurnBattle::SpendNativeAbilityCosts(const FOGResolvedCombatAction& Action,FOGCombatUnitState& Source,FString& Error)
{
    const auto* Definition=FindNativeAbility(Source,Action.SkillId);
    if (!Definition) { Error=TEXT("Shared packet executor is absent."); return false; }
    FOGLargeNumber Remaining;
    if (!ResolveNonlethalHpPayment(Source,Definition->SourceNonlethalHpCost,Remaining,Error)) return false;
    for (const auto& Cost:Definition->ResourceCosts)
    {
        auto* Resource=Source.BattleResources.FindByPredicate([&](const auto& R){return R.ResourceId==Cost.ResourceId;});
        if (!Resource || !ValidateNativeResource(Source,*Resource,Error) || Resource->Value<Cost.Amount)
        { Error=TEXT("Battle resource cost changed before execution."); return false; }
        Resource->Value-=Cost.Amount;
    }
    // Nominal HP payment neither routes through barriers nor emits incoming
    // hit/defeat triggers. The detached root commits this exact state delta.
    if (!Definition->SourceNonlethalHpCost.IsZero()) Source.CurrentHp=MoveTemp(Remaining);
    return true;
}
bool FOGTurnBattle::GrantNativeAbilityResources(const FOGResolvedCombatAction& Action,FOGCombatUnitState& Source,FString& Error)
{
    const auto* Definition=FindNativeAbility(Source,Action.SkillId);
    if (!Definition) { Error=TEXT("Shared packet executor is absent."); return false; }
    for (const auto& Change:Definition->ResourceChanges)
    {
        auto* Resource=Source.BattleResources.FindByPredicate([&](const auto& R){return R.ResourceId==Change.ResourceId;});
        if (!Resource || !ValidateNativeResource(Source,*Resource,Error))
        { Error=TEXT("Battle resource change has no admitted destination."); return false; }
        // Saturation without signed overflow, including capacities near int64 maximum.
        Resource->Value=Change.Amount>0
            ? (Change.Amount>Resource->Maximum-Resource->Value?Resource->Maximum:Resource->Value+Change.Amount)
            : (Change.Amount < -Resource->Value?0:Resource->Value+Change.Amount);
    }
    return true;
}
bool FOGTurnBattle::ResolveNativePacketMagnitude(const FOGNativeAbilityPacket& Packet,const FOGCombatStats& Attacker,
    const FOGCombatUnitState* Source,const FOGCombatUnitState& Target,FOGCombatStats& Defender,
    FNativeWideRates& DefenderRates,FOGLargeNumber& Amount,FString& Error,const FOGContentId& Skill) const
{
    const bool HasTargetAttackTerm=Packet.Scaling.ContainsByPredicate([](const auto& Term)
    { return Term.Stat==EOGNativeScaleStat::TargetAttack; });
    Defender=GetNativeEffectiveStatsWithRates(Target.UnitEntityId,DefenderRates);
    if (HasTargetAttackTerm)
    {
        // Use the target's actual outward ATK modifiers, without
        // changing the defensive projection or damage resistance fields.
        auto TargetOffense=Defender;
        for (const auto* Family:FOGNativeCombatMechanisms::ActiveAuthorities(State.Units))
            if (Family->ProjectOffensiveStats) Family->ProjectOffensiveStats(*this,Target.UnitEntityId,TargetOffense);
        Defender.Attack=TargetOffense.Attack;
    }
    Amount=Packet.FlatAmount;
    for (const auto& Term:Packet.Scaling)
    {
        FOGLargeNumber Stat;
        if (Term.IsEffectStackScale())
        {
            if (!NativeEffectDefinitions.Contains(Term.EffectStackTypeId))
            { Error=TEXT("Packet stack scaling lost its admitted exact effect."); return false; }
            const auto* Holder=Term.Stat==EOGNativeScaleStat::SourceExactEffectStacks?Source:&Target;
            if (!Holder) { Error=TEXT("Packet lacks an admitted source effect runtime."); return false; }
            int64 Count=0;
            for (const auto& I:Holder->NativeEffects) if (I.EffectId==Term.EffectStackTypeId)
            {
                if (I.Stacks<=0) { Error=TEXT("Exact active stack count is invalid."); return false; }
                Count+=I.Stacks;
            }
            Stat=FOGLargeNumber::FromInt64(Count);
        }
        else if (Term.IsReactionScale())
        {
            if (!Source || !ResolveNativeReactionMagnitude(*Source,Skill,Term.ReactionMagnitude,Stat,Error)) return false;
        }
        else if (!ResolvePacketScaleStat(Attacker,Defender,Target,Term.Stat,Stat,Error)) return false;
        // A sole 100% term with no flat contribution is the resolved
        // quantity itself, including authored offensive target-stat terms.
        // Do not round it before the later damage or healing rules run.
        const bool bIdentity=Packet.Scaling.Num()==1 && Packet.FlatAmount.IsZero() && Term.MultiplierBps==10000;
        if (bIdentity) Amount=MoveTemp(Stat);
        else Amount=FOGLargeNumber::Add(Amount,FOGLargeNumber::ScaleByBasisPoints(Stat,Term.MultiplierBps));
    }
    if (Amount.GetSign()<0) { Error=TEXT("Authored scaling resolved to negative magnitude."); return false; }
    return true;
}
bool FOGTurnBattle::TryPreviewNativePacketMagnitude(const FOGNativeAbilityPacket& Packet,const FOGCombatUnitState& Source,
    const FOGCombatUnitState& Target,FOGLargeNumber& Amount) const
{
    auto Attacker=GetNativeEffectiveStats(Source.UnitEntityId);
    for (const auto* Family:FOGNativeCombatMechanisms::ActiveAuthorities(State.Units))
        if (Family->ProjectOffensiveStats) Family->ProjectOffensiveStats(*this,Source.UnitEntityId,Attacker);
    FOGCombatStats Defender;
    FNativeWideRates DefenderRates;
    FString Error;
    return ResolveNativePacketMagnitude(Packet,Attacker,&Source,Target,Defender,DefenderRates,Amount,Error);
}
bool FOGTurnBattle::ExecuteNativePacketSlices(const FOGResolvedCombatAction& Action,FOGCombatUnitState& Source,
    const TArray<FOGNativeAbilityPacketSlice>& Slices,FOGDeterministicRng& Rng,FString& Error)
{
    if (!RefreshNativeFields(Error)) return false;
    const auto* Definition=FindNativeAbility(Source,Action.SkillId);
    if (!Definition) { Error=TEXT("Shared packet executor is absent."); return false; }
    for (const auto& Slice:Slices)
    {
        if (!Definition->Packets.IsValidIndex(Slice.PacketIndex) || Slice.FirstRepeat<0 || Slice.RepeatCount<1 ||
            Slice.FirstRepeat>Definition->Packets[Slice.PacketIndex].Repeats-Slice.RepeatCount)
        { Error=TEXT("Packet staging is outside the admitted original repeat interval."); return false; }
        const auto& Packet=Definition->Packets[Slice.PacketIndex];
        for (int32 Hit=Slice.FirstRepeat;Hit<Slice.FirstRepeat+Slice.RepeatCount;++Hit)
        for (const auto& Id:Action.TargetUnitIds)
        {
        // Revalidate each repeat after before-effects/earlier hits; a defeated
        // or departed target cannot receive later ordinary damage/healing.
        auto* Target=FindMutableUnit(Id);
        if (!Target || !IsNativeAbilityTarget(Action,Source,*Target,*Definition)) continue;
        bool ConditionPass=false;
        if (!EvaluateNativeMechanicalCondition(Packet.Condition,Source,*Target,ConditionPass,Error)) return false;
        if (!ConditionPass) continue;
        FNativeWideRates AttackerRates;
        FOGCombatStats Attacker=GetNativeEffectiveStatsWithRates(Source.UnitEntityId,AttackerRates);
        OGCombatRateArithmetic::FBonuses WideBonuses;
        WideBonuses.DamageDealtProjectionDeltaBps=AttackerRates.DamageDealt-Attacker.DamageDealtMultiplierBps;
        WideBonuses.HitProjectionDeltaBps=AttackerRates.Hit-Attacker.HitBps;
        WideBonuses.DefensePenetrationProjectionDeltaBps=AttackerRates.DefensePenetration-Attacker.DefensePenetrationBps;
        for (const auto* Family:FOGNativeCombatMechanisms::ActiveAuthorities(State.Units))
            if (Family->ProjectOffensiveStats) Family->ProjectOffensiveStats(*this,Source.UnitEntityId,Attacker);
        FNativeWideRates DefenderRates;
        FOGCombatStats Defender;
        FOGLargeNumber Amount;
        if (!ResolveNativePacketMagnitude(Packet,Attacker,&Source,*Target,Defender,DefenderRates,Amount,Error,Action.SkillId)) return false;
        if (Packet.Effect==EOGNativeAbilityEffect::Healing)
        {
            if (!ApplyHealingMutating(Source.UnitEntityId,Id,Amount,Action.SkillId,Error)) return false;
            continue;
        }
        FOGDamageRequest Request; Request.BaseDamage=Amount;
        if (!ResolveNativePacketDamageType(Source,Packet,Request.DamageType,Error)) return false;
        Request.DefenseReference=Packet.ResolveDefenseReference(Attacker);
        Request.NegativeDefenseBase=Packet.NegativeDefenseBase;
        if (Request.DamageType==EOGBaseDamageType::Physical && Request.DefenseReference.GetSign()<=0)
        { Error=TEXT("Authored physical damage requires its positive resolved reference at contact."); return false; }
        Request.bCanCrit=Packet.bCanCrit; Request.bCanBeBlocked=Packet.bCanBeBlocked;
        Request.bAllowHitOverflowReplication=Packet.bAllowHitOverflow;
        if (Packet.RankDamageBypassSourceReference.IsEmpty() &&
            !ResolveRankSuppressionMultiplier(Source.UnitEntityId,Id,OGRankSuppressionChannels::Damage(),Request.RankSuppressionMultiplierBps,Error)) return false;
        WideBonuses.DamageTakenProjectionDeltaBps=DefenderRates.DamageTaken-Defender.DamageTakenMultiplierBps;
        WideBonuses.DodgeProjectionDeltaBps=DefenderRates.Dodge-Defender.DodgeBps;
        const auto Damage=FOGCombatMath::ResolveDamage(Request,Attacker,Defender,Rng,WideBonuses);
        if (!Damage.bExactArithmeticValid)
        { Error=TEXT("Exact damage settlement is not representable."); return false; }
        if (!ApplyNativeDamageWithRules(Action,Source,Id,Damage.TotalDamage,Request.DamageType,Packet.RulePriority,Error)) return false;
    }
    }
    return true;
}
bool FOGTurnBattle::ExecuteNativeAbility(const FOGResolvedCombatAction& Action, FOGCombatUnitState& Source,
    TArray<FOGCombatTimelineChange>& TimelineChanges, FString& Error)
{
    const auto* Definition=FindNativeAbility(Source,Action.SkillId); if (!Definition) return true;
    const FOGContentId AcceptedVersion=Source.SkillSet.CurrentForm;
    const uint64 Seed=AbilitySeed(State,Action,Log.GetNextSequence()); FOGDeterministicRng Effects(Seed);
    TArray<FOGNativeAbilityPacketSlice> Slices;
    for (int32 Index=0;Index<Definition->Packets.Num();++Index)
    { FOGNativeAbilityPacketSlice Slice; Slice.PacketIndex=Index; Slice.RepeatCount=Definition->Packets[Index].Repeats; Slices.Add(Slice); }
    if (!SpendNativeAbilityCosts(Action,Source,Error) || !ExecuteNativeEffects(Action,true,Effects,Error) ||
        !ValidateNativePacketCapabilities(Source,Action.SkillId,Error) ||
        !ExecuteNativePacketSlices(Action,Source,Slices,Effects,Error) ||
        !ExecuteNativeEffects(Action,false,Effects,Error) || !GrantNativeAbilityResources(Action,Source,Error)) return false;
    if (State.ExecutionMode == EOGCombatExecutionMode::Turn && Definition->TurnActionValueDelta != 0)
    {
        for (const FOGEntityId& Id : Action.TargetUnitIds)
            if (auto* Target = FindMutableUnit(Id); Target && IsNativeAbilityTarget(Action, Source, *Target, *Definition))
                if (!ShiftNativeActionValue(*Target,Definition->TurnActionValueDelta,TimelineChanges,Error)) return false;
    }
    if (State.ExecutionMode==EOGCombatExecutionMode::World && FindWorldAbility(Source,Action.SkillId))
    {
        const int64 Cooldown=FindWorldAbility(Source,Action.SkillId)->CooldownMilliseconds;
        int64 Deadline=0;
        if (!OGCheckedCombatClock::TryAdd(State.WorldElapsedMilliseconds,Cooldown,Deadline))
        { Error=TEXT("World cooldown clock exhausted."); return false; }
        WorldAbilityReadyAt.Add(Source.UnitEntityId.ToString()+TEXT("|")+Action.SkillId.ToString(),Deadline);
    }
    else
    {
        const FString Key=Source.UnitEntityId.ToString()+TEXT("|")+Action.SkillId.ToString();
        // A zero cooldown has no future deadline and does not need a marker.
        if (Definition->CooldownOwnerActions==0) NativeAbilityReadyActions.Remove(Key);
        else
        {
            int64 Deadline=0;
            if (!OGCheckedCombatClock::TryAdd(NativeOwnerActions.FindRef(Source.UnitEntityId),
                static_cast<int64>(Definition->CooldownOwnerActions)+(Action.InterruptPriority>0?1:2),Deadline))
            { Error=TEXT("Own-action cooldown clock exhausted."); return false; }
            NativeAbilityReadyActions.Add(Key,Deadline);
        }
    }
    int64 CooldownAnchor=NativeOwnerActions.FindRef(Source.UnitEntityId);
    if (State.ExecutionMode==EOGCombatExecutionMode::Turn && Action.InterruptPriority==0 &&
        !OGCheckedCombatClock::TryAdd(CooldownAnchor,int64(1),CooldownAnchor))
    { Error=TEXT("Accepted cooldown source action exhausted its exact owner clock."); return false; }
    return ArmNativeCooldownClock(Action,Source,*Definition,AcceptedVersion,CooldownAnchor,Error);
}
