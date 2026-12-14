#include "Combat/OGCanonicalCombatOperations.h"
#include "Combat/OGTurnBattle.h"
#include "Math/OGCheckedCombatClock.h"
#include "Math/OGStackedEffectArithmetic.h"
#include "Random/OGDeterministicRng.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool Times(const FOGLargeNumber& Value,int32 Count,FOGLargeNumber& Out,FString& Error)
{
    if (Count>=0 && FOGLargeNumber::TryMultiplyByInt64Exact(Value,Count,Out)) return true;
    Error=TEXT("Exact stacked effect amount cannot be represented."); return false;
}
FOGEntityId EffectInstanceId(const FOGEntityId& Battle,const FOGEntityId& Action,const FOGEntityId& Target,int32 Index,const FOGEntityId& Parent={})
{
    FString Key=Battle.ToString()+TEXT("|effect|")+Action.ToString()+TEXT("|")+Target.ToString()+FString::FromInt(Index);
    if (Parent.IsValid()) Key+=TEXT("|composition|")+Parent.ToString();
    FGuid Id; FGuid::ParseExact(FMD5::HashAnsiString(*Key),EGuidFormats::Digits,Id); return FOGEntityId(Id);
}
}
bool FOGTurnBattle::RegisterNativeEffect(const FOGNativeEffectDefinition& Definition,FString& Error)
{
    if (State.Status!=EOGTurnBattleStatus::Running || !Definition.Validate(Error))
    { if (Error.IsEmpty()) Error=TEXT("Effect admission requires a running encounter."); return false; }
    if (const auto* Previous=NativeEffectDefinitions.Find(Definition.Effect.EffectId))
    {
        if (*Previous==Definition) return true;
        Error=TEXT("An admitted shared effect cannot be replaced during an encounter."); return false;
    }
    if (!TryAdvanceNativeAbilityRevision()) { Error=TEXT("Native ability revision exhausted."); return false; }
    NativeEffectDefinitions.Add(Definition.Effect.EffectId,Definition); return true;
}
FOGCombatStats FOGTurnBattle::GetNativeEffectiveStats(const FOGEntityId& UnitId) const
{
    FNativeWideRates Rates;
    return GetNativeEffectiveStatsWithRates(UnitId,Rates);
}
FOGCombatStats FOGTurnBattle::GetNativeEffectiveStatsWithRates(const FOGEntityId& UnitId,FNativeWideRates& Rates) const
{
    const auto* Unit=FindUnit(UnitId);
    if (!Unit) { Rates={}; return FOGCombatStats(); }
    TArray<FOGNativeEffectModifier> Contextual;
    if (const auto* Domain=DomainStatProjections.Find(UnitId)) Contextual.Append(*Domain);
    if (const auto* Fields=FieldStatProjections.Find(UnitId)) Contextual.Append(*Fields);
    return ProjectNativeStatsWithRates(*Unit,Contextual.IsEmpty()?nullptr:&Contextual,Rates);
}
FOGCombatStats FOGTurnBattle::ProjectNativeStatsWithRates(const FOGCombatUnitState& Unit,
    const TArray<FOGNativeEffectModifier>* ContextualModifiers,FNativeWideRates& Rates) const
{
    auto Result=Unit.Stats;
    Rates={Result.Speed,Result.DamageDealtMultiplierBps,Result.DamageTakenMultiplierBps,Result.HitBps,Result.DodgeBps,Result.DefensePenetrationBps};
    struct FContribution { int64 Flat=0,Multiplier=0; };
    TMap<EOGNativeEffectStat,FContribution> Contributions;
    if (ContextualModifiers) for (const auto& Modifier:*ContextualModifiers)
    {
        auto& Contribution=Contributions.FindOrAdd(Modifier.Stat);
        Contribution.Flat+=Modifier.Flat;
        Contribution.Multiplier+=Modifier.AdditiveMultiplierBps;
    }
    for (const auto& Instance:Unit.NativeEffects)
    {
        const auto* D=NativeEffectDefinitions.Find(Instance.EffectId);
        if (!D || D->Mechanic!=EOGNativeEffectMechanic::StatModifier) continue;
        for (const auto& M:D->Modifiers)
        {
            auto& C=Contributions.FindOrAdd(M.Stat);
            C.Flat+=static_cast<int64>(M.Flat)*Instance.Stacks;
            C.Multiplier+=static_cast<int64>(M.AdditiveMultiplierBps)*Instance.Stacks;
        }
    }
    for (const auto& Pair:Contributions)
    {
        const int64 Multiplier=FMath::Max<int64>(0,10000+Pair.Value.Multiplier);
        const bool bIdentity=Multiplier==10000 && Pair.Value.Flat==0;
        const auto SignedLarge=[&](const FOGLargeNumber& Base)
        {
            // Opposing authored modifiers can cancel exactly. Keep the
            // canonical signed stat instead of rounding it through x1 + 0.
            if (bIdentity) return Base;
            return FOGLargeNumber::Add(FOGLargeNumber::ScaleByBasisPoints(Base,Multiplier),
                FOGLargeNumber::FromInt64(Pair.Value.Flat));
        };
        const auto Integer=[&](int32 Base)
        { return OGStackedEffectArithmetic::ProjectRate(Base,Multiplier,Pair.Value.Flat); };
        switch (Pair.Key)
        {
        case EOGNativeEffectStat::Attack:
        {
            const auto Attack=SignedLarge(Result.Attack);
            Result.Attack=Attack.GetSign()<0?FOGLargeNumber():Attack;
            break;
        }
        case EOGNativeEffectStat::Defense: Result.Defense=SignedLarge(Result.Defense); break;
        case EOGNativeEffectStat::Speed:
            Rates.Speed=OGStackedEffectArithmetic::ResolveRateWide(Result.Speed,Multiplier,Pair.Value.Flat);
            Result.Speed=static_cast<int32>(FMath::Min<int64>(MAX_int32,Rates.Speed)); break;
        case EOGNativeEffectStat::CritRate: Result.CritRateBps=Integer(Result.CritRateBps); break;
        case EOGNativeEffectStat::CritDamage: Result.CritDamageBonusBps=Integer(Result.CritDamageBonusBps); break;
        case EOGNativeEffectStat::CritRateResistance: Result.CritRateResistanceBps=Integer(Result.CritRateResistanceBps); break;
        case EOGNativeEffectStat::CritDamageResistance: Result.CritDamageResistanceBps=Integer(Result.CritDamageResistanceBps); break;
        case EOGNativeEffectStat::Hit:
            Rates.Hit=OGStackedEffectArithmetic::ResolveRateWide(Result.HitBps,Multiplier,Pair.Value.Flat);
            Result.HitBps=static_cast<int32>(FMath::Min<int64>(MAX_int32,Rates.Hit)); break;
        case EOGNativeEffectStat::Dodge:
            Rates.Dodge=OGStackedEffectArithmetic::ResolveRateWide(Result.DodgeBps,Multiplier,Pair.Value.Flat);
            Result.DodgeBps=static_cast<int32>(FMath::Min<int64>(MAX_int32,Rates.Dodge)); break;
        case EOGNativeEffectStat::BlockRate: Result.BlockRateBps=Integer(Result.BlockRateBps); break;
        case EOGNativeEffectStat::BlockReduction: Result.BlockReductionBps=Integer(Result.BlockReductionBps); break;
        case EOGNativeEffectStat::DefensePenetration:
            Rates.DefensePenetration=OGStackedEffectArithmetic::ResolveRateWide(Result.DefensePenetrationBps,Multiplier,Pair.Value.Flat);
            Result.DefensePenetrationBps=static_cast<int32>(FMath::Min<int64>(MAX_int32,Rates.DefensePenetration)); break;
        case EOGNativeEffectStat::DamageDealt:
            Rates.DamageDealt=OGStackedEffectArithmetic::ResolveRateWide(Result.DamageDealtMultiplierBps,Multiplier,Pair.Value.Flat);
            Result.DamageDealtMultiplierBps=static_cast<int32>(FMath::Min<int64>(MAX_int32,Rates.DamageDealt)); break;
        case EOGNativeEffectStat::DamageTaken:
            Rates.DamageTaken=OGStackedEffectArithmetic::ResolveRateWide(Result.DamageTakenMultiplierBps,Multiplier,Pair.Value.Flat);
            Result.DamageTakenMultiplierBps=static_cast<int32>(FMath::Min<int64>(MAX_int32,Rates.DamageTaken)); break;
        case EOGNativeEffectStat::TrueDamageResistance: Result.TrueDamageResistanceBps=Integer(Result.TrueDamageResistanceBps); break;
        }
    }
    return Result;
}
bool FOGTurnBattle::NativeEffectActionDelay(const FOGCombatUnitState& Source,int64 Delay,int64& OutDelay,FString& Error) const
{
    const int32 Base=Source.Stats.Speed;
    if (Base<=0) { OutDelay=Delay; return true; }
    FNativeWideRates Rates;
    GetNativeEffectiveStatsWithRates(Source.UnitEntityId,Rates);
    const int64 Effective=FMath::Max<int64>(1,Rates.Speed);
    if (Base==Effective) { OutDelay=Delay; return true; }
    if (!OGCheckedCombatClock::TryScaleDelayWide(Delay,Base,Effective,OutDelay))
    { Error=TEXT("Effective action delay exceeds the current Turn representation."); return false; }
    return true;
}
bool FOGTurnBattle::IsNativeEffectExclusivelyOwned(const FOGNativeEffectDefinition& D,
    const FOGNativeEffectInstance& I,const FOGEntityId& Owner)
{
    if (!Owner.IsValid() || I.Stacks<=0) return false;
    if (!D.HasMergedSourceStacks()) return I.SourceUnitId==Owner;
    if (I.LegacyUnattributedStacks!=0 || I.StackContributions.IsEmpty()) return false;
    return !I.StackContributions.ContainsByPredicate([&](const auto& Contribution)
    { return Contribution.SourceUnitId!=Owner; });
}

bool FOGTurnBattle::HasNativeEffect(const FOGEntityId& UnitId,const FOGContentId& Id,bool Family) const
{
    const auto* Unit=FindUnit(UnitId); if (!Unit) return false;
    return Unit->NativeEffects.ContainsByPredicate([&](const FOGNativeEffectInstance& I)
    {
        const auto* D=NativeEffectDefinitions.Find(I.EffectId);
        return D && (Family?D->MatchesSynergyFamily(Id):I.EffectId==Id);
    });
}
FString FOGTurnBattle::DescribeNativeEffects(const FOGEntityId& UnitId) const
{
    const auto* Unit=FindUnit(UnitId); if (!Unit) return FString();
    TArray<FString> Labels;
    for (const auto& I:Unit->NativeEffects)
    {
        const auto* D=NativeEffectDefinitions.Find(I.EffectId); if (!D) continue;
        FString Label=D->DisplayName.IsEmpty()?I.EffectId.ToString():D->DisplayName.ToString();
        Label+=FString::Printf(TEXT(" x%d"),I.Stacks);
        if (State.ExecutionMode==EOGCombatExecutionMode::World && I.ExpiresAtWorldMilliseconds>=0)
            Label+=FString::Printf(TEXT(" (%.1fs)"),FMath::Max<int64>(0,I.ExpiresAtWorldMilliseconds-State.WorldElapsedMilliseconds)/1000.0);
        else if (I.RemainingActions>=0) Label+=FString::Printf(TEXT(" (%lld actions)"),static_cast<long long>(I.RemainingActions));
        if (D->Mechanic==EOGNativeEffectMechanic::Barrier || D->Mechanic==EOGNativeEffectMechanic::OverhealBarrier)
            Label+=TEXT(" [barrier: ")+I.BarrierRemaining.ToDebugString()+TEXT("]");
        if (D->Mechanic==EOGNativeEffectMechanic::OverflowHp)
            Label+=TEXT(" [overflow HP: ")+I.BarrierRemaining.ToDebugString()+TEXT("]");
        Labels.Add(MoveTemp(Label));
    }
    return FString::Join(Labels,TEXT(" / "));
}
void FOGTurnBattle::RecordNativeEffect(EOGCombatLogEventType Type,const FOGEntityId& Source,
    const FOGEntityId& Target,const FOGContentId& Skill,const FOGNativeEffectInstance& Instance,const TCHAR* Reason,
    const FOGEntityId* ApplicationAction,int32 OperationIndex,int32 RequestedStacks,int32 PriorStacks,
    const FOGNativeEffectInstance* CompositionSource,const TSharedPtr<FJsonObject>& DetonationEvidence)
{
    if (!TryAdvanceNativeAbilityRevision())
    {
        bNativeAbilityRevisionFailure=true;
        return;
    }
    auto Json=MakeShared<FJsonObject>();
    Json->SetStringField(TEXT("effect_id"),Instance.EffectId.ToString());
    Instance.ReturnedBy.WriteTo(*Json,ApplicationAction!=nullptr);
    Json->SetStringField(TEXT("instance_id"),Instance.InstanceId.IsValid()?Instance.InstanceId.ToString():TEXT(""));
    Json->SetStringField(TEXT("reason"),Reason);
    Json->SetNumberField(TEXT("stacks"),Instance.Stacks);
    if (ApplicationAction)
    {
        Json->SetStringField(TEXT("application_action_id"),ApplicationAction->ToString());
        if (!Instance.SourceAbilityKey.IsEmpty())
        {
            Json->SetStringField(TEXT("source_ability_key"),Instance.SourceAbilityKey);
            Json->SetStringField(TEXT("source_version_id"),Instance.SourceVersionId.ToString());
        }
        Json->SetNumberField(TEXT("operation_index"),OperationIndex);
        Json->SetNumberField(TEXT("requested_stacks"),RequestedStacks);
        Json->SetNumberField(TEXT("prior_stacks"),PriorStacks);
        // Net change is evidence, not an assignment of surviving stacks.
        Json->SetNumberField(TEXT("net_stack_delta"),Instance.Stacks-PriorStacks);
    }
    Json->SetStringField(TEXT("remaining_actions_exact"),LexToString(Instance.RemainingActions));
    if (Instance.NextOwnerPulseActions>0)
        Json->SetStringField(TEXT("next_owner_pulse_actions_exact"),LexToString(Instance.NextOwnerPulseActions));
    Json->SetStringField(TEXT("expires_world_ms_exact"),LexToString(Instance.ExpiresAtWorldMilliseconds));
    Json->SetStringField(TEXT("next_world_tick_ms_exact"),LexToString(Instance.NextWorldTickMilliseconds));
    Json->SetBoolField(TEXT("uses_exact_clock"),Instance.bUsesExactClock);
    Json->SetStringField(TEXT("clock_remaining_units_exact"),LexToString(Instance.ExactClockRemainingUnits));
    Json->SetStringField(TEXT("clock_next_pulse_units_exact"),LexToString(Instance.ExactClockNextPulseUnits));
    if (Instance.ExactClockPulseCarryUnits)
        Json->SetStringField(TEXT("clock_pulse_carry_units_exact"),LexToString(Instance.ExactClockPulseCarryUnits));
    Json->SetStringField(TEXT("clock_conversion_sequence_exact"),LexToString(Instance.ExactClockConversionSequence));
    Json->SetStringField(TEXT("barrier_remaining"),Instance.BarrierRemaining.ToDebugString());
    Json->SetStringField(TEXT("layer_balance_exact"),Instance.BarrierRemaining.ToExactString());
    if (CompositionSource)
    {
        auto Parent=MakeShared<FJsonObject>();
        Parent->SetStringField(TEXT("instance_id"),CompositionSource->InstanceId.ToString());
        Parent->SetStringField(TEXT("holder_id"),Instance.CompositionParentHolderId.ToString());
        Parent->SetStringField(TEXT("effect_id"),CompositionSource->EffectId.ToString());
        Parent->SetStringField(TEXT("original_source_id"),CompositionSource->SourceUnitId.ToString());
        Parent->SetStringField(TEXT("original_skill_id"),CompositionSource->SourceSkillId.ToString());
        CompositionSource->ReturnedBy.WriteTo(*Parent);
        if (!CompositionSource->SourceAbilityKey.IsEmpty())
        {
            Parent->SetStringField(TEXT("original_ability_key"),CompositionSource->SourceAbilityKey);
            Parent->SetStringField(TEXT("original_version_id"),CompositionSource->SourceVersionId.ToString());
        }
        Parent->SetNumberField(TEXT("stacks"),CompositionSource->Stacks);
        Parent->SetStringField(TEXT("magnitude_per_stack_exact"),CompositionSource->MagnitudePerStack.ToExactString());
        Parent->SetStringField(TEXT("remaining_layer_exact"),CompositionSource->BarrierRemaining.ToExactString());
        Parent->SetStringField(TEXT("remaining_actions_exact"),LexToString(CompositionSource->RemainingActions));
        if (CompositionSource->NextOwnerPulseActions>0)
            Parent->SetStringField(TEXT("next_owner_pulse_actions_exact"),LexToString(CompositionSource->NextOwnerPulseActions));
        Parent->SetStringField(TEXT("expires_world_ms_exact"),LexToString(CompositionSource->ExpiresAtWorldMilliseconds));
        Parent->SetStringField(TEXT("next_world_tick_ms_exact"),LexToString(CompositionSource->NextWorldTickMilliseconds));
        Parent->SetBoolField(TEXT("uses_exact_clock"),CompositionSource->bUsesExactClock);
        Parent->SetStringField(TEXT("clock_remaining_units_exact"),LexToString(CompositionSource->ExactClockRemainingUnits));
        Parent->SetStringField(TEXT("clock_next_pulse_units_exact"),LexToString(CompositionSource->ExactClockNextPulseUnits));
        if (CompositionSource->ExactClockPulseCarryUnits)
            Parent->SetStringField(TEXT("clock_pulse_carry_units_exact"),LexToString(CompositionSource->ExactClockPulseCarryUnits));
        Json->SetObjectField(TEXT("composition_source"),Parent);
    }
    if (DetonationEvidence) Json->SetObjectField(TEXT("detonation"),DetonationEvidence);
    if (const auto* D=NativeEffectDefinitions.Find(Instance.EffectId))
        Json->SetStringField(TEXT("layer_kind"),D->Mechanic==EOGNativeEffectMechanic::OverflowHp?TEXT("overflow_hp"):
            D->Mechanic==EOGNativeEffectMechanic::OverhealBarrier?TEXT("overheal_barrier"):TEXT("ordinary_effect"));
    FOGCombatLogEvent Event; Event.Type=Type; Event.SourceUnitId=Source; Event.TargetUnitId=Target; Event.SkillId=Skill;
    if (ApplicationAction) Event.AcceptedSkillVersionId=Instance.SourceVersionId;
    Event.PayloadJson.Reset();
    FJsonSerializer::Serialize(Json,TJsonWriterFactory<>::Create(&Event.PayloadJson));
    const int64 Sequence=Log.GetNextSequence();
    Log.Append(MoveTemp(Event));
    const FName Trigger=Type==EOGCombatLogEventType::EffectApplied?FName(TEXT("OnEffectApplied")):
        Type==EOGCombatLogEventType::EffectRemoved?FName(TEXT("OnEffectRemoved")):
        Type==EOGCombatLogEventType::EffectTicked?FName(TEXT("OnEffectTicked")):FName(TEXT("OnEffectResisted"));
    if (State.Status==EOGTurnBattleStatus::Running) QueueTriggerEvent(Trigger,Source,Target,Skill,Sequence);
}
bool FOGTurnBattle::ApplyNativeEffect(const FOGNativeEffectDefinition& D,const FOGNativeAbilityEffectOperation& Op,
    const FOGResolvedCombatAction& Action,const FOGEntityId& TargetId,int32 OperationIndex,FString& Error,
    const FOGNativeEffectInstance* Inherited,const FOGEntityId& InheritedHolder,bool* bApplied)
{
    if (bApplied) *bApplied=false;
    if (State.ExecutionMode==EOGCombatExecutionMode::World && !ValidateNativeWorldEffectTiming(D,Error)) return false;
    if (State.ExecutionMode==EOGCombatExecutionMode::Turn && D.Effect.Lifetime.Kind==EOGEffectLifetimeKind::RealTimeMilliseconds)
    { Error=TEXT("A millisecond-only status requires World execution."); return false; }
    auto* Target=FindMutableUnit(TargetId);
    if (!Target || !Target->IsAlive() || Target->Presence==EOGCombatPresence::Removed) return true;
    bool Prevented=false; FOGEntityId RuleInstance; int32 RuleIndex=INDEX_NONE;
    if (!ResolveNativeEffectRules(Action,*Target,D,Prevented,RuleInstance,Error,&RuleIndex)) return false;
    if (Prevented)
    {
        if (!RecordNativeRuleResolution(Action,TargetId,RuleInstance,D.Effect.EffectId,{},{},false,Error,RuleIndex)) return false;
        FOGNativeEffectInstance Resisted; Resisted.EffectId=D.Effect.EffectId;
        RecordNativeEffect(EOGCombatLogEventType::EffectResisted,Action.SourceUnitId,TargetId,Action.SkillId,Resisted,TEXT("authored_authority_immunity"));
        return true;
    }
    if (!Action.ActionId.IsValid()) { Error=TEXT("Effect application requires the actual accepted action ID."); return false; }
    const bool Replacing=Inherited && Op.Operation==EOGNativeEffectOperation::ReplaceEffect;
    auto Same=[&](const FOGNativeEffectInstance& I)
    { return (!Replacing || I.InstanceId!=Inherited->InstanceId) && I.EffectId==D.Effect.EffectId && (!D.bPerSource || I.SourceUnitId==Action.SourceUnitId); };
    FOGNativeEffectInstance* Existing=D.Stacking==EOGNativeEffectStacking::Independent?nullptr:Target->NativeEffects.FindByPredicate(Same);
    const bool New=Existing==nullptr;
    const int32 PriorStacks=New?0:Existing->Stacks;
    FOGNativeEffectInstance I=Existing?*Existing:FOGNativeEffectInstance();
    I.InstanceId=Existing?Existing->InstanceId:EffectInstanceId(State.BattleId,Action.ActionId,TargetId,OperationIndex,Inherited?Inherited->InstanceId:FOGEntityId());
    I.CompositionParentInstanceId=Inherited?Inherited->InstanceId:FOGEntityId();
    I.CompositionParentHolderId=Inherited?InheritedHolder:FOGEntityId();
    I.CompositionParentEffectId=Inherited?Inherited->EffectId:FOGContentId();
    I.EffectId=D.Effect.EffectId; I.SourceUnitId=Action.SourceUnitId; I.SourceSkillId=Action.SkillId;
    I.ClockUnitId=D.Clock==EOGNativeEffectClock::SourceActions?Action.SourceUnitId:TargetId;
    I.AppliedAtOwnerAction=NativeOwnerActions.FindRef(I.ClockUnitId);
    const auto* DeliverySource=FindUnit(Action.SourceUnitId);
    const auto* AppliedAbility=DeliverySource?FindNativeAbility(*DeliverySource,Action.SkillId):nullptr;
    if (!DeliverySource || !AppliedAbility || !AppliedAbility->Effects.IsValidIndex(OperationIndex) ||
        !AppliedAbility->Effects[OperationIndex].IsEffectApplication() || AppliedAbility->Effects[OperationIndex].Id!=D.Effect.EffectId)
    { Error=TEXT("Effect application lost its exact admitted native ability/operation."); return false; }
    const bool AcceptedDelivery=HasNativeProjectileProof(*DeliverySource,Action.SkillId) &&
        NativeProjectileProof.GetValue().CastId==Action.ActionId;
    I.SourceVersionId=AcceptedDelivery?NativeProjectileProof.GetValue().AcceptedVersion:DeliverySource->SkillSet.CurrentForm;
    I.SourceAbilityKey=NativeAbilityStorageKey(*AppliedAbility);
    const auto* Author=AcceptedDelivery?FindUnit(NativeProjectileProof.GetValue().SourceUnitId):DeliverySource;
    if (!Author || !I.SourceVersionId.IsValid() || NativeAbilities.Find(I.SourceAbilityKey)!=AppliedAbility ||
        !AppliedAbility->MatchesSource(Author->IdentityId,I.SourceVersionId))
    { Error=TEXT("Effect application has no matching accepted Version and definition key."); return false; }
    // A refresh replaces the latest application, but not the surviving
    // contributions of other owners. Source operations never transfer.
    I.ReturnedBy={};
    if (AcceptedDelivery && !Op.bToSource && !NativeProjectileProof.GetValue().OwnershipTransfers.IsEmpty())
    {
        const auto& Proof=NativeProjectileProof.GetValue();
        const auto* Cast=FindWorldDeliveryCast(Proof.CastId);
        if (!Cast || !Cast->bCostsPaid || !Cast->TransferredContactTargets.Contains(TargetId) ||
            Cast->BeforeEffectTargets.Contains(TargetId) || Action.SourceUnitId!=Proof.GetControllingOwner() ||
            !AppliedAbility->bAllowReturnedRecipientEffects || !AppliedAbility->AllowsReturnedContact() ||
            Op.Operation!=EOGNativeEffectOperation::Apply || Inherited || Proof.AcceptedAbilityKey!=I.SourceAbilityKey ||
            !Action.TargetUnitIds.Contains(TargetId))
        { Error=TEXT("Returned status has no paid, recipient-specific custody authority."); return false; }
        auto& Chain=I.ReturnedBy;
        Chain.OriginalPayer=Proof.SourceUnitId; Chain.OriginalAction=Proof.CastId; Chain.Delivery=Proof.ProjectileId;
        Chain.StepIndex=Proof.StepIndex; Chain.DeliveryIndex=Proof.DeliveryIndex; Chain.OperationIndex=OperationIndex;
        Chain.LaunchSequence=Proof.LaunchSequence; Chain.Transfers=Proof.OwnershipTransfers;
    }
    else if (Author!=DeliverySource)
    { Error=TEXT("Another caster cannot authorize a source operation for the current spell controller."); return false; }
    const bool FinishedDelivery=AcceptedDelivery && WorldDeliveryRoots.Contains(Action.ActionId);
    if (Action.InterruptPriority==0 && I.ClockUnitId==Author->UnitEntityId && !FinishedDelivery)
    {
        if (I.AppliedAtOwnerAction==MAX_int64) { Error=TEXT("Effect application clock exhausted."); return false; }
        ++I.AppliedAtOwnerAction; // The applying ordinary action never consumes its own new duration.
    }
    I.RemainingActions=D.Effect.Lifetime.Kind==EOGEffectLifetimeKind::Turns?D.Effect.Lifetime.Magnitude:-1;
    const int64 Duration=D.Effect.Lifetime.Kind==EOGEffectLifetimeKind::RealTimeMilliseconds?
        D.Effect.Lifetime.Magnitude:D.WorldDurationMilliseconds;
    const bool World=State.ExecutionMode==EOGCombatExecutionMode::World && !D.bUseOwnerActionClockInWorld;
    const bool bFiniteWorld=World && D.Effect.Lifetime.Kind!=EOGEffectLifetimeKind::Encounter;
    const bool bHasWorldTick=World && D.WorldTickIntervalMilliseconds>0 &&
        (!bFiniteWorld || D.WorldTickIntervalMilliseconds<=Duration);
    const bool bMovingSnapshot=Inherited && Op.IsMovedApplication();
    I.NextOwnerPulseActions=-1;
    if (!World && !D.HasClockConversion() && D.OwnerPulseInterval()>1)
    {
        I.NextOwnerPulseActions=bMovingSnapshot?Inherited->NextOwnerPulseActions:D.OwnerPulseInterval();
        if (I.NextOwnerPulseActions<=0 || I.NextOwnerPulseActions>D.OwnerPulseInterval())
        { Error=TEXT("The transferred status lost its actual owner-action pulse phase."); return false; }
    }
    if (!bMovingSnapshot && ((bFiniteWorld && Duration>MAX_int64-State.WorldElapsedMilliseconds) ||
        (bHasWorldTick && D.WorldTickIntervalMilliseconds>MAX_int64-State.WorldElapsedMilliseconds)))
    { Error=TEXT("World effect clock exhausted."); return false; }
    I.ExpiresAtWorldMilliseconds=bMovingSnapshot?Inherited->ExpiresAtWorldMilliseconds:
        (bFiniteWorld?State.WorldElapsedMilliseconds+Duration:-1);
    I.WorldTickIntervalMilliseconds=World?D.WorldTickIntervalMilliseconds:0;
    I.NextWorldTickMilliseconds=bMovingSnapshot?Inherited->NextWorldTickMilliseconds:
        (bHasWorldTick?State.WorldElapsedMilliseconds+I.WorldTickIntervalMilliseconds:-1);
    if (D.Stacking==EOGNativeEffectStacking::Independent)
    {
        int32 Occupied=0; for (const auto& Other:Target->NativeEffects) if (Same(Other)) Occupied+=Other.Stacks;
        I.Stacks=FMath::Min(Op.Stacks,D.Effect.MaxStacks-Occupied); if (I.Stacks<=0) return true;
    }
    else
    {
        const int32 Retained=!New && D.Stacking==EOGNativeEffectStacking::AddAndRefresh?I.Stacks:0;
        I.Stacks=Retained+FMath::Min(D.Effect.MaxStacks-Retained,Op.Stacks);
    }
    if (D.Mechanic==EOGNativeEffectMechanic::ClockIsolation)
    {
        if (Inherited && Op.MagnitudeInheritance==EOGNativeEffectMagnitudeInheritance::SourceSnapshot &&
            !Inherited->MagnitudePerStack.IsZero())
        { Error=TEXT("Clock isolation cannot inherit an unrelated magnitude."); return false; }
        I.MagnitudePerStack={};
    }
    else if (Inherited && Op.MagnitudeInheritance==EOGNativeEffectMagnitudeInheritance::SourceSnapshot)
        I.MagnitudePerStack=Inherited->MagnitudePerStack;
    else if (!ResolveNativeEffectMagnitude(D,Action,I.MagnitudePerStack,Error)) return false;
    if (Inherited && Op.LifetimeInheritance==EOGNativeEffectLifetimeInheritance::SourceRemainingCapped)
    {
        const auto* Original=NativeEffectDefinitions.Find(Inherited->EffectId);
        if (!Original || Original->Effect.Lifetime.Kind!=D.Effect.Lifetime.Kind || Original->Clock!=D.Clock ||
            (State.ExecutionMode==EOGCombatExecutionMode::World &&
              Original->bUseOwnerActionClockInWorld!=D.bUseOwnerActionClockInWorld) ||
            (!World && (Original->OwnerActionSkills!=D.OwnerActionSkills || Original->OwnerActionVersions!=D.OwnerActionVersions ||
             Original->bAdvanceOnCancelledWorldAction!=D.bAdvanceOnCancelledWorldAction)))
        { Error=TEXT("Remaining effect lifetime requires compatible authored clock domains; no conversion is inferred."); return false; }
        if (World)
        {
            if (I.ExpiresAtWorldMilliseconds>=0)
            {
                if (Inherited->ExpiresAtWorldMilliseconds<State.WorldElapsedMilliseconds)
                { Error=TEXT("An expired source effect cannot propagate a remaining lifetime."); return false; }
                I.ExpiresAtWorldMilliseconds=FMath::Min(I.ExpiresAtWorldMilliseconds,Inherited->ExpiresAtWorldMilliseconds);
                if (I.NextWorldTickMilliseconds>I.ExpiresAtWorldMilliseconds) I.NextWorldTickMilliseconds=-1;
            }
        }
        else if (I.RemainingActions>0)
        {
            if (Inherited->RemainingActions<=0) { Error=TEXT("The source effect has no remaining owner-action lifetime."); return false; }
            I.RemainingActions=FMath::Min(I.RemainingActions,Inherited->RemainingActions);
        }
        if (World && Op.IsMovedApplication())
        {
            // Moving the exact definition also preserves the original
            // periodic phase; do not generate a fresh full tick interval.
            I.NextWorldTickMilliseconds=Inherited->NextWorldTickMilliseconds;
        }
    }
    if (!InitializeNativeEffectClock(I,D,Op,Inherited,Error)) return false;
    if (!I.MagnitudePerStack.HasValidExactEncoding() || I.MagnitudePerStack.GetSign()<0)
    { Error=TEXT("Resolved native effect magnitude is invalid."); return false; }
    if (D.Mechanic==EOGNativeEffectMechanic::Barrier)
    {
        if (New || D.bRefillBarrierOnRefresh)
        {
            if (!Times(I.MagnitudePerStack,I.Stacks,I.BarrierRemaining,Error)) return false;
        }
        else if (D.Stacking==EOGNativeEffectStacking::AddAndRefresh)
        {
            FOGLargeNumber Added;
            if (!Times(I.MagnitudePerStack,FMath::Max(0,I.Stacks-Existing->Stacks),Added,Error)) return false;
            if (!FOGLargeNumber::TryAccumulate(I.BarrierRemaining,Added,I.BarrierRemaining))
            { Error=TEXT("Exact barrier accumulation cannot be represented."); return false; }
        }
        FOGLargeNumber Cap; if (!Times(I.MagnitudePerStack,I.Stacks,Cap,Error)) return false;
        if (FOGLargeNumber::Compare(I.BarrierRemaining,Cap)>0) I.BarrierRemaining=Cap;
    }
    if (D.Mechanic==EOGNativeEffectMechanic::OverflowHp || D.Mechanic==EOGNativeEffectMechanic::OverhealBarrier)
    {
        // Applying or refreshing an exception is not itself a heal. Only
        // actual excess healing can fill the authored temporary capacity.
        FOGLargeNumber Cap; if (!Times(I.MagnitudePerStack,I.Stacks,Cap,Error)) return false;
        if (!Cap.HasValidExactEncoding() || Cap.GetSign()<0)
        { Error=TEXT("Exceptional vitality capacity is invalid."); return false; }
        if (FOGLargeNumber::Compare(I.BarrierRemaining,Cap)>0) I.BarrierRemaining=Cap;
    }
    if (Inherited && Op.bCopyRemainingLayerBalance)
    {
        const auto* Original=NativeEffectDefinitions.Find(Inherited->EffectId);
        if (!Original || Original->Mechanic!=D.Mechanic ||
            (D.Mechanic!=EOGNativeEffectMechanic::Barrier && D.Mechanic!=EOGNativeEffectMechanic::OverflowHp && D.Mechanic!=EOGNativeEffectMechanic::OverhealBarrier))
        { Error=TEXT("A retained vitality layer requires the same explicit source and destination layer mechanic."); return false; }
        FOGLargeNumber Balance=Inherited->BarrierRemaining,Cap;
        if (!New && !D.bRefillBarrierOnRefresh)
        {
            if (D.Stacking==EOGNativeEffectStacking::AddAndRefresh && I.Stacks>PriorStacks)
            {
                if (!FOGLargeNumber::TryAccumulate(Existing->BarrierRemaining,Balance,Balance))
                { Error=TEXT("Inherited vitality layer accumulation cannot be represented exactly."); return false; }
            }
            else Balance=Existing->BarrierRemaining;
        }
        if (!Times(I.MagnitudePerStack,I.Stacks,Cap,Error)) return false;
        I.BarrierRemaining=FOGLargeNumber::Compare(Balance,Cap)<0?Balance:Cap;
    }
    if (!I.ReturnedBy.Transfers.IsEmpty()) I.ReturnedBy.ApplicationSequence=Log.GetNextSequence();
    if (D.HasMergedSourceStacks())
    {
        const int32 Added=I.Stacks-PriorStacks;
        if (Added>0)
        {
            FOGNativeEffectStackContribution Contribution;
            Contribution.SourceUnitId=Action.SourceUnitId; Contribution.SourceSkillId=Action.SkillId;
            Contribution.SourceVersionId=I.SourceVersionId; Contribution.SourceAbilityKey=I.SourceAbilityKey;
            Contribution.ActionId=Action.ActionId; Contribution.OperationIndex=OperationIndex;
            Contribution.ReturnedBy=I.ReturnedBy;
            Contribution.Stacks=Added; Contribution.ApplicationSequence=Log.GetNextSequence();
            I.StackContributions.Add(MoveTemp(Contribution));
        }
    }
    if (New)
    {
        const bool ReleasesExisting=Replacing && Target->NativeEffects.ContainsByPredicate([&](const auto& Effect){return Effect.InstanceId==Inherited->InstanceId;});
        if (Target->NativeEffects.Num()-(ReleasesExisting?1:0)>=OGStackedEffectArithmetic::MaximumInstancesPerTarget) { Error=TEXT("Native effect instance capacity exceeded; action rolled back."); return false; }
        Target->NativeEffects.Add(I);
    }
    else *Existing=I;
    RecordNativeEffect(EOGCombatLogEventType::EffectApplied,Action.SourceUnitId,TargetId,Action.SkillId,I,New?TEXT("applied"):TEXT("refreshed"),
        &Action.ActionId,OperationIndex,Op.Stacks,PriorStacks,Inherited);
    if (bApplied) *bApplied=true;
    return true;
}
bool FOGTurnBattle::ExecuteNativeEffectOperation(const FOGResolvedCombatAction& Action,
    const FOGNativeAbilityEffectOperation& Op,int32 Index,const FOGEntityId& Recipient,
    FOGDeterministicRng& Rng,FString& Error,bool bConditionEvaluated)
{
    const auto* Source=FindUnit(Action.SourceUnitId);
    if (!Source) { Error=TEXT("Native mechanical source disappeared."); return false; }
    for (const FOGEntityId& TargetId:TArray<FOGEntityId>{Recipient})
    {
            auto* Target=FindMutableUnit(TargetId); if (!Target) { Error=TEXT("Effect target disappeared."); return false; }
            bool Gate=true;
            if (!bConditionEvaluated && !EvaluateNativeMechanicalCondition(Op.Condition,*Source,*Target,Gate,Error)) return false;
            if (!Gate) continue;
            if (Op.IsComposedApplication())
            {
                if (!ExecuteNativeEffectComposition(Action,Op,Index,TargetId,Rng,Error)) return false;
            }
            else if (Op.Operation==EOGNativeEffectOperation::DetonateEffect)
            {
                if (!ExecuteNativeEffectDetonation(Action,Op,Index,TargetId,Rng,Error)) return false;
            }
            else if (Op.Operation==EOGNativeEffectOperation::BeginField || Op.Operation==EOGNativeEffectOperation::EndField)
            {
                if (!FOGCombatMath::RollBasisPoints(Op.ApplicationChanceBps,Rng)) continue;
                if (!ExecuteNativeFieldOperation(Action,Op,Index,TargetId,Error)) return false;
            }
            else if (Op.Operation==EOGNativeEffectOperation::ResourceChange || Op.Operation==EOGNativeEffectOperation::ResourceConversion)
            {
                if (!FOGCombatMath::RollBasisPoints(Op.ApplicationChanceBps,Rng)) continue;
                if (!ExecuteNativeResourceOperation(Action,Op,Index,TargetId,Error)) return false;
            }
            else if (Op.Operation==EOGNativeEffectOperation::CanonicalOperation)
            {
                // The authored action already proved target eligibility. Physical
                // consequences after damage may persist on a defeated participant.
                if (Target->Presence==EOGCombatPresence::Removed) continue;
                bool Harmful=false;
                if (!FOGCanonicalCombatOperations::Validate(Op,Harmful,Error)) return false;
                int32 Penetration=10000;
                if (Harmful && Action.SourceUnitId!=TargetId &&
                    !ResolveRankSuppressionMultiplier(Action.SourceUnitId,TargetId,OGRankSuppressionChannels::EffectPenetration(),Penetration,Error)) return false;
                if (!FOGCombatMath::RollBasisPoints(static_cast<int32>(static_cast<int64>(Op.ApplicationChanceBps)*Penetration/10000),Rng))
                {
                    FOGNativeEffectInstance I; I.EffectId=Op.Id;
                    RecordNativeEffect(EOGCombatLogEventType::EffectResisted,Action.SourceUnitId,TargetId,Action.SkillId,I,TEXT("canonical_operation_resisted"));
                    continue;
                }
                if (!Log.CanAppend())
                { Error=TEXT("Combat journal sequence exhausted before the canonical operation."); return false; }
                auto OperationAction=Action;
                OperationAction.CanonicalOperationSequence=Log.GetNextSequence();
                OperationAction.CanonicalOperationOrdinal=Log.NextOperationOrdinal(Action.SourceUnitId,TargetId,Action.SkillId);
                FOGEntityId Receipt;
                if (!CanonicalOperations || OperationAction.CanonicalOperationOrdinal<=0 ||
                    !CanonicalOperations(State.BattleId,OperationAction,*Source,*Target,Op,Index,Receipt,Error) ||
                    !Receipt.IsValid() || OperationAction.CanonicalOperationSequence!=Log.GetNextSequence())
                { if (Error.IsEmpty()) Error=TEXT("Canonical operation has no actual transactional receipt."); return false; }
                FOGCombatLogEvent Event; Event.Type=EOGCombatLogEventType::CanonicalOperationApplied;
                Event.SourceUnitId=Action.SourceUnitId; Event.TargetUnitId=TargetId; Event.SkillId=Action.SkillId;
                Event.PayloadJson=FOGCombatLog::OperationEvidence(OperationAction.CanonicalOperationOrdinal);
                Event.CanonicalReceiptId=Receipt; Log.Append(MoveTemp(Event));
            }
            else if (Op.Operation==EOGNativeEffectOperation::Apply)
            {
                const auto* D=NativeEffectDefinitions.Find(Op.Id);
                if (!D) { Error=TEXT("Effect has no admitted executor: ")+Op.Id.ToString(); return false; }
                if (!Target->IsAlive() || Target->Presence==EOGCombatPresence::Removed) continue;
                int32 Penetration=10000;
                const FName RankChannel=Op.bUseControlRankChannel?OGRankSuppressionChannels::Control():OGRankSuppressionChannels::EffectPenetration();
                if (!D->bBeneficial && Action.SourceUnitId!=TargetId && Op.RankChannelBypassSourceReference.IsEmpty() &&
                    !ResolveRankSuppressionMultiplier(Action.SourceUnitId,TargetId,RankChannel,Penetration,Error)) return false;
                if (!FOGCombatMath::RollBasisPoints(static_cast<int32>(static_cast<int64>(Op.ApplicationChanceBps)*Penetration/10000),Rng))
                {
                    FOGNativeEffectInstance I; I.EffectId=Op.Id;
                    RecordNativeEffect(EOGCombatLogEventType::EffectResisted,Action.SourceUnitId,TargetId,Action.SkillId,I,TEXT("application_resisted"));
                    continue;
                }
                if (!ApplyNativeEffect(*D,Op,Action,TargetId,Index,Error)) return false;
            }
            else
            {
                TArray<FOGEntityId> Eligible;
                for (const auto& I:Target->NativeEffects)
                {
                    const auto* D=NativeEffectDefinitions.Find(I.EffectId);
                    if (!D || !Op.CanRemoveEffect(*D) ||
                        (Op.Operation==EOGNativeEffectOperation::DispelEffect?I.EffectId!=Op.Id:D->Effect.FamilyId!=Op.Id) ||
                        (Op.DispelSelection==EOGNativeDispelSelection::Beneficial && !D->bBeneficial) ||
                        (Op.DispelSelection==EOGNativeDispelSelection::Harmful && D->bBeneficial) ||
                        (Op.MinimumDispelPotencyTier>=0 && D->Effect.PotencyTier<Op.MinimumDispelPotencyTier) ||
                        (Op.MaximumDispelPotencyTier>=0 && D->Effect.PotencyTier>Op.MaximumDispelPotencyTier) ||
                        (!Op.AllowedDispelMechanics.IsEmpty() && !Op.AllowedDispelMechanics.Contains(D->Mechanic))) continue;
                    // An exclusive claim cannot borrow someone's stacks
                    // or guess the source of a legacy aggregate.
                    if (Op.bOnlyOwnSource && !IsNativeEffectExclusivelyOwned(*D,I,Action.SourceUnitId)) continue;
                    Eligible.Add(I.InstanceId);
                }
                // Chance applies to the authored operation on this target,
                // not to each removable instance. No eligible effect means
                // no roll; the default guaranteed operation consumes no RNG.
                if (Eligible.IsEmpty() || !FOGCombatMath::RollBasisPoints(Op.ApplicationChanceBps,Rng)) continue;
                Eligible.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
                for (int32 R=0;R<FMath::Min(Op.MaximumRemovals,Eligible.Num());++R)
                {
                    const int32 At=Target->NativeEffects.IndexOfByPredicate([&](const auto& I){return I.InstanceId==Eligible[R];});
                    if (At==INDEX_NONE) continue;
                    const auto Removed=Target->NativeEffects[At]; Target->NativeEffects.RemoveAt(At);
                    RecordNativeEffect(EOGCombatLogEventType::EffectRemoved,Action.SourceUnitId,TargetId,Action.SkillId,Removed,TEXT("dispelled"));
                }
            }
    }
    return true;
}
bool FOGTurnBattle::ExecuteNativeEffects(const FOGResolvedCombatAction& Action,bool BeforePackets,FOGDeterministicRng& Rng,FString& Error,uint8 Scope)
{
    if (!RefreshNativeFields(Error)) return false;
    const auto* Source=FindUnit(Action.SourceUnitId);
    const auto* Ability=Source?FindNativeAbility(*Source,Action.SkillId):nullptr;
    if (!Ability) return true;
    const auto& Program=BeforePackets?Ability->BeforeEffectProgram:Ability->AfterEffectProgram;
    if (!Program.IsEmpty()) return ExecuteNativeEffectProgram(Action,Program,BeforePackets,Scope,Rng,Error);
    for (int32 Index=0;Index<Ability->Effects.Num();++Index)
    {
        const auto& Op=Ability->Effects[Index];
        if (Op.bBeforePackets!=BeforePackets || (Scope==1 && !Op.bToSource) || (Scope==2 && Op.bToSource)) continue;
        const TArray<FOGEntityId> Targets=Op.bToSource?TArray<FOGEntityId>{Action.SourceUnitId}:Action.TargetUnitIds;
        for (const auto& TargetId:Targets)
            if (!ExecuteNativeEffectOperation(Action,Op,Index,TargetId,Rng,Error)) return false;
    }
    return true;
}
bool FOGTurnBattle::AbsorbNativeBarriers(const FOGEntityId& TargetId,FOGLargeNumber& Amount,
    FOGLargeNumber& Absorbed,FString& Error)
{
    return ConsumeNativeVitalityLayers(TargetId,false,Amount,Absorbed,Error);
}
bool FOGTurnBattle::ConsumeNativeVitalityLayers(const FOGEntityId& TargetId,bool bOverflow,
    FOGLargeNumber& Amount,FOGLargeNumber& Absorbed,FString& Error)
{
    Absorbed=FOGLargeNumber();
    auto* Target=FindMutableUnit(TargetId);
    if (!Target) { Error=TEXT("Barrier target is absent."); return false; }
    TArray<int32> Layers;
    for (int32 I=0;I<Target->NativeEffects.Num();++I)
    {
        const auto* D=NativeEffectDefinitions.Find(Target->NativeEffects[I].EffectId);
        if (D && (bOverflow?D->Mechanic==EOGNativeEffectMechanic::OverflowHp:
            D->Mechanic==EOGNativeEffectMechanic::Barrier || D->Mechanic==EOGNativeEffectMechanic::OverhealBarrier) &&
            Target->NativeEffects[I].BarrierRemaining.GetSign()>0) Layers.Add(I);
    }
    Layers.Sort([&](int32 A,int32 B)
    {
        const auto& Left=Target->NativeEffects[A]; const auto& Right=Target->NativeEffects[B];
        const int32 Priority=FOGRulePriority::Compare(NativeEffectDefinitions.FindChecked(Left.EffectId).Effect.RulePriority,
            NativeEffectDefinitions.FindChecked(Right.EffectId).Effect.RulePriority);
        return Priority?Priority>0:Left.InstanceId.ToString()<Right.InstanceId.ToString();
    });
    TArray<FOGEntityId> Depleted;
    for (const int32 Index:Layers)
    {
        if (Amount.IsZero()) break;
        auto& I=Target->NativeEffects[Index];
        const auto Used=FOGLargeNumber::Compare(Amount,I.BarrierRemaining)<0?Amount:I.BarrierRemaining;
        FOGLargeNumber BarrierAfter,AmountAfter,Total;
        if (!FOGLargeNumber::TrySubtract(I.BarrierRemaining,Used,BarrierAfter) ||
            !FOGLargeNumber::TrySubtract(Amount,Used,AmountAfter) ||
            !FOGLargeNumber::TryAccumulate(Absorbed,Used,Total))
        { Error=TEXT("Exact barrier consumption cannot be represented."); return false; }
        I.BarrierRemaining=MoveTemp(BarrierAfter); Amount=MoveTemp(AmountAfter); Absorbed=MoveTemp(Total);
        if (!bOverflow && Used.GetSign()>0 && I.BarrierRemaining.IsZero() &&
            NativeEffectDefinitions.FindChecked(I.EffectId).Mechanic==EOGNativeEffectMechanic::Barrier)
            Depleted.Add(I.InstanceId);
    }
    // Causal removal follows actual prioritized absorption. A layer that
    // was already empty did not deplete on this hit. Refillable layers stay.
    for (const FOGEntityId& InstanceId:Depleted)
    {
        const int32 At=Target->NativeEffects.IndexOfByPredicate([&](const auto& Candidate)
        { return Candidate.InstanceId==InstanceId; });
        if (At==INDEX_NONE)
        { Error=TEXT("Depleted barrier lost its exact native instance."); return false; }
        const auto I=Target->NativeEffects[At];
        Target->NativeEffects.RemoveAt(At);
        RecordNativeEffect(EOGCombatLogEventType::EffectRemoved,I.SourceUnitId,TargetId,I.SourceSkillId,I,TEXT("depleted"));
    }
    return true;
}
bool FOGTurnBattle::AllocateNativeOverhealing(const FOGEntityId& TargetId,const FOGLargeNumber& Received,
    const FOGLargeNumber& NormalRestored,
    FOGLargeNumber& OverflowHealing,FOGLargeNumber& BarrierGranted,FString& Error)
{
    OverflowHealing=BarrierGranted=FOGLargeNumber();
    if (Received==NormalRestored) return true;
    auto* Target=FindMutableUnit(TargetId);
    if (!Target || !Received.HasValidExactEncoding() || !NormalRestored.HasValidExactEncoding() ||
        FOGLargeNumber::Compare(Received,NormalRestored)<0)
    { Error=TEXT("Invalid exceptional healing input."); return false; }
    TArray<int32> Layers;
    for (int32 Index=0;Index<Target->NativeEffects.Num();++Index)
    {
        const auto* D=NativeEffectDefinitions.Find(Target->NativeEffects[Index].EffectId);
        if (D && (D->Mechanic==EOGNativeEffectMechanic::OverflowHp || D->Mechanic==EOGNativeEffectMechanic::OverhealBarrier))
            Layers.Add(Index);
    }
    if (Layers.IsEmpty()) return true;
    FOGLargeNumber Excess;
    if (!FOGLargeNumber::TrySubtract(Received,NormalRestored,Excess))
    { Error=TEXT("Exact exceptional healing input cannot be represented."); return false; }
    Layers.Sort([&](int32 A,int32 B)
    {
        const auto& X=Target->NativeEffects[A]; const auto& Y=Target->NativeEffects[B];
        const int32 Priority=FOGRulePriority::Compare(NativeEffectDefinitions.FindChecked(X.EffectId).Effect.RulePriority,
            NativeEffectDefinitions.FindChecked(Y.EffectId).Effect.RulePriority);
        return Priority?Priority>0:X.InstanceId.ToString()<Y.InstanceId.ToString();
    });
    for (int32 Index:Layers)
    {
        if (Excess.IsZero()) break;
        auto& I=Target->NativeEffects[Index];
        const auto& D=NativeEffectDefinitions.FindChecked(I.EffectId);
        FOGLargeNumber Cap; if (!Times(I.MagnitudePerStack,I.Stacks,Cap,Error)) return false;
        FOGLargeNumber Room;
        if (!FOGLargeNumber::TrySubtract(Cap,I.BarrierRemaining,Room) || Room.GetSign()<0)
        { Error=TEXT("Exceptional vitality layer exceeds its authored capacity."); return false; }
        const auto Granted=FOGLargeNumber::Compare(Excess,Room)<0?Excess:Room;
        auto& Total=D.Mechanic==EOGNativeEffectMechanic::OverflowHp?OverflowHealing:BarrierGranted;
        if (!FOGLargeNumber::TryAccumulate(I.BarrierRemaining,Granted,I.BarrierRemaining) ||
            !FOGLargeNumber::TrySubtract(Excess,Granted,Excess) ||
            !FOGLargeNumber::TryAccumulate(Total,Granted,Total))
        { Error=TEXT("Exact exceptional healing cannot be represented."); return false; }
    }
    return true;
}
bool FOGTurnBattle::ProcessNativeEffectOwnerAction(const FOGResolvedCombatAction& Action,
    const FOGContentId& AcceptedVersion,bool bCompleted,FString& Error)
{
    const bool World=State.ExecutionMode==EOGCombatExecutionMode::World;
    const auto Owner=Action.SourceUnitId;
    const int64 Frontier=NativeOwnerActions.FindRef(Owner);
    struct FDue { FOGEntityId Target,Instance; };
    TArray<FDue> Due;
    for (const auto& Target:State.Units)
    {
        // Snapshot authored freeze scopes at this owner-action boundary.
        // Expiry order among siblings cannot turn a frozen clock into a due tick.
        TSet<FOGContentId> Frozen;
        if (World) CollectNativeWorldFrozenEffects(Target,Frozen);
        else for (const auto& Active:Target.NativeEffects)
            if (const auto* Freeze=NativeEffectDefinitions.Find(Active.EffectId))
                for (const auto& Id:Freeze->FreezeOtherTurnEffectIds) Frozen.Add(Id);
        for (const auto& I:Target.NativeEffects)
        {
            if (I.ClockUnitId!=Owner || Frontier<=I.AppliedAtOwnerAction || Frozen.Contains(I.EffectId)) continue;
            const auto* Rule=NativeEffectDefinitions.Find(I.EffectId);
            if (!Rule) { Error=TEXT("An owner-action status lost its admitted source."); return false; }
            if ((World && !Rule->bUseOwnerActionClockInWorld) ||
                !Rule->CountsOwnerAction(Action.SkillId,AcceptedVersion,bCompleted)) continue;
            FDue Entry; Entry.Target=Target.UnitEntityId; Entry.Instance=I.InstanceId; Due.Add(Entry);
        }
    }
    Due.Sort([](const FDue& A,const FDue& B)
    { return A.Target==B.Target?A.Instance.ToString()<B.Instance.ToString():A.Target.ToString()<B.Target.ToString(); });
    for (const auto& Entry:Due)
    {
        auto* Target=FindMutableUnit(Entry.Target); if (!Target) continue;
        auto* Stored=Target->NativeEffects.FindByPredicate([&](const auto& I){return I.InstanceId==Entry.Instance;});
        if (!Stored || Stored->ClockUnitId!=Owner || Stored->AppliedAtOwnerAction>=Frontier) continue;
        const auto Instance=*Stored; const auto* D=NativeEffectDefinitions.Find(Instance.EffectId);
        if (!D) { Error=TEXT("An active effect lost its admitted definition."); return false; }
        // Q.3 freezes a reserve's effects even when a different, active unit owns their clock.
        if (!World && Target->Presence==EOGCombatPresence::Reserve && !D->bAdvanceInTurnReserve) continue;
        bool Pulse=true;
        if (Stored->bUsesExactClock)
        {
            if (World || !AdvanceNativeEffectTurnClock(*Stored,*D,Pulse,Error)) return false;
        }
        else if (D->OwnerPulseInterval()>1)
        {
            if (Stored->NextOwnerPulseActions<=0 || Stored->NextOwnerPulseActions>D->OwnerPulseInterval())
            { Error=TEXT("The eligible owner action has no retained periodic phase."); return false; }
            Pulse=--Stored->NextOwnerPulseActions==0;
            if (Pulse) Stored->NextOwnerPulseActions=D->OwnerPulseInterval();
        }
        if (Pulse && Target->IsAlive() && Target->Presence!=EOGCombatPresence::Removed &&
            (D->Mechanic==EOGNativeEffectMechanic::PeriodicDamage || D->Mechanic==EOGNativeEffectMechanic::PeriodicHealing))
        {
            FOGLargeNumber Amount; if (!Times(Instance.MagnitudePerStack,Instance.Stacks,Amount,Error)) return false;
            if (D->Mechanic==EOGNativeEffectMechanic::PeriodicDamage)
            {
                int32 Rank=10000;
                if (!ResolveRankSuppressionMultiplier(Instance.SourceUnitId,Entry.Target,OGRankSuppressionChannels::Damage(),Rank,Error)) return false;
                if (Rank!=10000) Amount=FOGLargeNumber::ScaleByBasisPoints(Amount,Rank);
                const auto* Source=FindUnit(Instance.SourceUnitId);
                if (!Source) { Error=TEXT("Periodic consequence lost its real effect source."); return false; }
                FOGResolvedCombatAction Tick; Tick.SourceUnitId=Source->UnitEntityId; Tick.SkillId=Instance.SourceSkillId;
                Tick.TargetUnitIds.Add(Entry.Target);
                if (!ApplyNativeDamageWithRules(Tick,*Source,Entry.Target,Amount,EOGBaseDamageType::Physical,
                    D->Effect.RulePriority,Error,true,nullptr,true,Instance.EffectId)) return false;
            }
            else if (!ApplyHealingMutating(Instance.SourceUnitId,Entry.Target,Amount,Instance.SourceSkillId,Error)) return false;
            RecordNativeEffect(EOGCombatLogEventType::EffectTicked,Instance.SourceUnitId,Entry.Target,Instance.SourceSkillId,Instance,
                World?(bCompleted?TEXT("world_owner_action_end"):TEXT("world_cancelled_owner_action")):TEXT("owner_action_end"));
        }
        // Defeat/revival may have removed this exact instance. Never retain an invalid array pointer.
        Target=FindMutableUnit(Entry.Target);
        const int32 At=Target?Target->NativeEffects.IndexOfByPredicate([&](const auto& I){return I.InstanceId==Entry.Instance;}):INDEX_NONE;
        if (At==INDEX_NONE) continue;
        auto& I=Target->NativeEffects[At];
        if (I.bUsesExactClock?I.ExactClockRemainingUnits==0:(I.RemainingActions>0 && --I.RemainingActions==0))
        {
            const auto Expired=I; Target->NativeEffects.RemoveAt(At);
            RecordNativeEffect(EOGCombatLogEventType::EffectRemoved,Expired.SourceUnitId,Entry.Target,Expired.SourceSkillId,Expired,TEXT("expired"));
        }
    }
    return World || AdvanceNativeFieldOwnerAction(Owner,Error);
}
void FOGTurnBattle::RemoveNativeEffectsOnDefeat(const FOGEntityId& TargetId)
{
    auto* Target=FindMutableUnit(TargetId); if (!Target) return;
    for (int32 Index=Target->NativeEffects.Num()-1;Index>=0;--Index)
    {
        const auto I=Target->NativeEffects[Index]; const auto* D=NativeEffectDefinitions.Find(I.EffectId);
        if (!D || !D->bRemoveOnDefeat) continue;
        Target->NativeEffects.RemoveAt(Index);
        RecordNativeEffect(EOGCombatLogEventType::EffectRemoved,I.SourceUnitId,TargetId,I.SourceSkillId,I,TEXT("defeat"));
    }
    FString FieldError;
    if (!RefreshNativeFields(FieldError)) bNativeAbilityRevisionFailure=true;
}
void FOGTurnBattle::ClearNativeEncounterEffects()
{
    TArray<FOGNativeFieldInstance> Fields; GetNativeFields(Fields); FString FieldError;
    for (const auto& Field:Fields)
        if (!RemoveNativeField(Field.InstanceId,TEXT("encounter_ended"),FieldError)) bNativeAbilityRevisionFailure=true;
    FieldStatProjections.Reset(); FieldRuleProjections.Reset();
    for (auto& Unit:State.Units)
    {
        const auto Previous=MoveTemp(Unit.NativeEffects); Unit.NativeEffects.Reset();
        for (const auto& I:Previous)
            RecordNativeEffect(EOGCombatLogEventType::EffectRemoved,I.SourceUnitId,Unit.UnitEntityId,I.SourceSkillId,I,TEXT("encounter_ended"));
    }
}
