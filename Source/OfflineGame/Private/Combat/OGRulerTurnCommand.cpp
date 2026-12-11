#include "Combat/OGRulerTurnCommand.h"

#include "Combat/OGTurnBattle.h"
#include "Effects/OGNativeCombatEffect.h"
#include "Math/OGCheckedCombatClock.h"
#include "Math/OGCombatRateArithmetic.h"
#include "Dom/JsonObject.h"
#include "Persistence/OGWorldStore.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Random/OGDeterministicRng.h"
#include "Serialization/JsonSerializer.h"

bool UOGRulerTurnCommand::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System != SystemId() || DisplayName.IsEmpty() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        (!RequiredRulerSkill.IsEmpty() && !RequiredRulerSkill.IsValid()) ||
        (!DomainUseOperationId.IsEmpty() && (!DomainUseOperationId.IsValid() || !bRequiresDomainAuthority)) ||
        (RequiredRulerSkill.IsEmpty() != RequiredSkillState.IsNone()) ||
        static_cast<uint8>(Targets) > static_cast<uint8>(EOGRulerTurnCommandTargets::SelectedReserveAlly) ||
        RechargeTurns < 0 || MaxUses < 0 ||
        (!CostsResource.IsEmpty() && (!CostsResource.IsValid() || ResourceAmount <= 0)) ||
        (CostsResource.IsEmpty() && ResourceAmount != 0))
    {
        Error = TEXT("A Ruler Command needs its original source, target rule and any required skill or cost terms.");
        return false;
    }
    if (Effect != EOGRulerTurnCommandEffect::FieldAttack && (!SourceMotion.IsNone() || !DamagePackets.IsEmpty()))
    {
        Error = TEXT("Only a hostile command uses the Ruler's combat motion and damage packets.");
        return false;
    }
    bool bValidEffect = false;
    switch (Effect)
    {
    case EOGRulerTurnCommandEffect::ShiftTimeline:
        bValidEffect = ActionValueDelta != 0 && RestorationBps == 0 && !bMayReplaceActive &&
            Targets != EOGRulerTurnCommandTargets::SelectedReserveAlly;
        break;
    case EOGRulerTurnCommandEffect::RestoreHealth:
        bValidEffect = ActionValueDelta == 0 && RestorationBps > 0 && RestorationBps <= 10000 && !bMayReplaceActive &&
            (Targets == EOGRulerTurnCommandTargets::SelectedAlly || Targets == EOGRulerTurnCommandTargets::ActiveAllies ||
                Targets == EOGRulerTurnCommandTargets::SelectedReserveAlly);
        break;
    case EOGRulerTurnCommandEffect::DeployReserve:
        bValidEffect = ActionValueDelta == 0 && RestorationBps == 0 && Targets == EOGRulerTurnCommandTargets::SelectedReserveAlly;
        break;
    case EOGRulerTurnCommandEffect::FieldAttack:
    {
        const bool bHostile = Targets == EOGRulerTurnCommandTargets::SelectedOpponent ||
            Targets == EOGRulerTurnCommandTargets::ActiveOpponents;
        if (!bHostile || ActionValueDelta != 0 || RestorationBps != 0 || bMayReplaceActive ||
            SourceMotion.IsNone() || DamagePackets.IsEmpty() ||
            DamagePackets.ContainsByPredicate([](const auto& Packet)
            {
                // A field command has an authenticated Ruler power snapshot,
                // not an ordinary skill owner's installed effect runtime.
                return Packet.Effect!=EOGNativeAbilityEffect::Damage || !Packet.DamageConversionSourceEffectId.IsEmpty() ||
                    Packet.Scaling.ContainsByPredicate([](const auto& Scale)
                    {
                        return Scale.Stat!=EOGNativeScaleStat::Attack && Scale.Stat!=EOGNativeScaleStat::Defense &&
                               Scale.Stat!=EOGNativeScaleStat::MaxHp && Scale.Stat!=EOGNativeScaleStat::TargetAttack &&
                               Scale.Stat!=EOGNativeScaleStat::TargetDefense && Scale.Stat!=EOGNativeScaleStat::TargetMissingNominalHp &&
                               Scale.Stat!=EOGNativeScaleStat::TargetExactEffectStacks;
                    });
            }))
            break;
        FOGNativeAbilityDefinition Exact;
        Exact.SkillId = DefinitionId;
        Exact.OriginalSourceReference = OriginalSourceReference;
        Exact.MotionSemantic = SourceMotion;
        Exact.bNoResourceCost = true;
        Exact.Targets = Targets == EOGRulerTurnCommandTargets::SelectedOpponent ?
            EOGNativeAbilityTargets::SingleEnemy : EOGNativeAbilityTargets::AllEnemies;
        Exact.Packets = DamagePackets;
        return Exact.Validate(Error);
    }
    }
    if (!bValidEffect)
    {
        Error = TEXT("The command's effect must match its exact targets and magnitude.");
        return false;
    }
    return true;
}

void UOGRulerTurnCommand::CollectRecipientStackEffects(TArray<FOGDefinitionReference>& Out) const
{
    TArray<FOGContentId> Conditions;
    for (const auto& Packet:DamagePackets) Packet.Condition.CollectEffectReferences(Conditions);
    for (const auto& Id:Conditions)
        if (!Out.ContainsByPredicate([&](const auto& Ref){return Ref.System==TEXT("effect") && Ref.Id==Id;}))
        {
            FOGDefinitionReference Ref; Ref.System=TEXT("effect"); Ref.Id=Id; Out.Add(Ref);
        }
    for (const auto& Packet:DamagePackets) for (const auto& Scale:Packet.Scaling)
        if (Scale.Stat==EOGNativeScaleStat::TargetExactEffectStacks &&
            !Out.ContainsByPredicate([&](const auto& Ref){return Ref.System==TEXT("effect") && Ref.Id==Scale.EffectStackTypeId;}))
        {
            FOGDefinitionReference Ref; Ref.System=TEXT("effect"); Ref.Id=Scale.EffectStackTypeId;
            Out.Add(Ref);
        }
}

void UOGRulerTurnCommand::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    CollectRecipientStackEffects(Out);
}

bool UOGRulerTurnCommand::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    TArray<FOGDefinitionReference> Effects;
    CollectRecipientStackEffects(Effects);
    for (const auto& Ref:Effects)
    {
        const auto* Effect=Cast<UOGNativeCombatEffect>(Resolve(Ref.System,Ref.Id));
        if (!Effect || !Effect->ValidateDefinition(Error))
        { if (Error.IsEmpty()) Error=TEXT("Ruler Command requires an installed exact recipient effect."); return false; }
    }
    return true;
}

bool UOGRulerTurnCommand::IsKnownTo(const IOGWorldStore& Store,const FOGEntityId& Ruler,
    int64 WorldTick,bool& bKnown,FString& Error) const
{
    bKnown=false;
    if (WorldTick<0) { Error=TEXT("Ruler Command knowledge requires the exact canonical World tick."); return false; }
    if (RequiredRulerSkill.IsEmpty()) { bKnown=true; return true; }
    TArray<FOGEntitySkillRecord> Skills;
    if (!Store.ListEntitySkills(Ruler,Skills,Error)) return false;
    const auto* Skill=Skills.FindByPredicate([&](const auto& Row)
        { return Row.OwnerEntityId==Ruler && Row.SkillId==RequiredRulerSkill; });
    return !Skill || FOGCharacterProgressionService::ReadSkillStateAt(
        Store,*Skill,RequiredSkillState,WorldTick,bKnown,Error);
}

bool UOGRulerTurnCommand::TryReadClockAdmission(const FOGTurnBattleState& State, int32& NextUses,
    int64& NextReadyAt, FString& Reason) const
{
    NextUses=0; NextReadyAt=0; Reason.Reset();
    const int32 Used=State.RulerCommandUses.FindRef(DefinitionId);
    const int64 Ready=State.RulerCommandReadyAt.FindRef(DefinitionId);
    if (Used == MAX_int32 || (MaxUses > 0 && Used >= MaxUses))
    { Reason=TEXT("This command's encounter uses are spent."); return false; }
    if (Ready > State.ResolvedOrdinaryTurns)
    {
        Reason=FString::Printf(TEXT("Ready after %lld more turns."),
            static_cast<long long>(Ready-State.ResolvedOrdinaryTurns));
        return false;
    }
    if (!OGCheckedCombatClock::TryAdd<int32>(Used,1,NextUses) ||
        !OGCheckedCombatClock::TryAdd(State.ResolvedOrdinaryTurns,static_cast<int64>(RechargeTurns),NextReadyAt))
    { Reason=TEXT("Ruler Command usage or recharge exceeds the current clock representation."); return false; }
    return true;
}

bool FOGTurnBattle::ApplyRulerCommand(const FOGEntityId& Ruler,
    const UOGRulerTurnCommand& Definition, const TArray<FOGEntityId>& Targets,
    const FOGCombatUnitState* PowerSource, FString& Error)
{
    if (!CanBeginRootCombatMutation(Error)) return false;
    // GameCore already supplied a detached candidate inside its WorldStore
    // transaction; installed callbacks only borrow and mutate that candidate.
    TGuardValue<bool> CandidateScope(bCombatMutationCandidate,true);
    if (State.Status != EOGTurnBattleStatus::Running || State.ExecutionMode != EOGCombatExecutionMode::Turn ||
        !Ruler.IsValid() || !State.RulerCommandSlots.Contains(Definition.DefinitionId) || Targets.IsEmpty() ||
        !PendingTriggeredActions.IsEmpty() || !OutstandingTriggeredActionSequences.IsEmpty())
    {
        Error = TEXT("This command requires its authorised Turn decision.");
        return false;
    }
    int32 NextUses=0; int64 NextReadyAt=0;
    if (!Definition.TryReadClockAdmission(State,NextUses,NextReadyAt,Error)) return false;
    LastNativeReactions.Reset();
    FOGCombatLogEvent Event;
    Event.Type = EOGCombatLogEventType::ActionResolved;
    Event.SourceUnitId = Ruler;
    Event.SkillId = Definition.DefinitionId;
    Event.TargetUnitId = Targets[0];
    if (Definition.Effect == EOGRulerTurnCommandEffect::ShiftTimeline)
    {
        for (const FOGEntityId& Target : Targets)
            if (auto* Unit = FindMutableUnit(Target))
                if (!ShiftNativeActionValue(*Unit,Definition.ActionValueDelta,Event.TimelineChanges,Error)) return false;
        if (Event.TimelineChanges.IsEmpty())
        {
            Error = TEXT("This command would leave the current timeline unchanged.");
            return false;
        }
    }
    else if (Definition.Effect == EOGRulerTurnCommandEffect::RestoreHealth)
    {
        bool bRestored = false;
        for (const FOGEntityId& Target : Targets)
        {
            const auto* Unit = FindUnit(Target);
            if (!Unit || !Unit->IsAlive() || Unit->Presence == EOGCombatPresence::Removed ||
                FOGLargeNumber::Compare(Unit->CurrentHp, Unit->Stats.MaxHp) >= 0) continue;
            const auto Before = Unit->CurrentHp;
            const auto Amount=Definition.RestorationBps==10000?Unit->Stats.MaxHp:
                FOGLargeNumber::ScaleByBasisPoints(Unit->Stats.MaxHp,Definition.RestorationBps);
            if (!ApplyHealingMutating(Ruler, Target, Amount, Definition.DefinitionId, Error)) return false;
            bRestored |= FOGLargeNumber::Compare(Unit->CurrentHp, Before) > 0;
        }
        if (!bRestored)
        {
            Error = TEXT("No eligible character needs restoration.");
            return false;
        }
    }
    else if (Definition.Effect == EOGRulerTurnCommandEffect::DeployReserve)
    {
        auto* Unit = FindMutableUnit(Targets[0]);
        int32 Depth = INDEX_NONE;
        const auto* Lane = Unit ? FindOriginLane(Unit->TeamIndex, Unit->UnitEntityId, Depth) : nullptr;
        if (Targets.Num() != 1 || !Unit || !Lane || !Unit->IsAlive() || Unit->Presence != EOGCombatPresence::Reserve)
        {
            Error = TEXT("The command needs a living reserve in its actual lane.");
            return false;
        }

        auto* Occupant = State.Units.FindByPredicate([&](const auto& Other)
            { return Other.TeamIndex == Unit->TeamIndex && Other.CanAct() && Other.OccupiedLaneIndex == Lane->LaneIndex; });
        if (Occupant)
        {
            if (!Definition.bMayReplaceActive)
            {
                Error = TEXT("The reserve's lane is occupied.");
                return false;
            }
            const FOGEntityId Withdrawn = Occupant->UnitEntityId;
            if (!ChangePresenceMutating(Withdrawn, EOGCombatPresence::Reserve, Error)) return false;
            QueueTriggerEvent(OGCombatEventNames::ReserveEntry(), Withdrawn, Withdrawn, Definition.DefinitionId,
                Log.GetNextSequence() - 1);
        }
        if (!PromoteIntoLane(*Unit,Lane->LaneIndex,TEXT("ruler_command"),Error)) return false;
    }
    else if (Definition.Effect == EOGRulerTurnCommandEffect::FieldAttack)
    {
        if (!PowerSource || PowerSource->UnitEntityId != Ruler ||
            !ApplyRulerFieldAttack(Definition, *PowerSource, Targets, Error))
        {
            if (Error.IsEmpty()) Error = TEXT("The command requires the authenticated Ruler's current power.");
            return false;
        }
    }
    else
    {
        Error = TEXT("The command's effect is unsupported.");
        return false;
    }

    auto Context = MakeShared<FJsonObject>();
    Context->SetBoolField(TEXT("ruler_command"), true);
    if (!FJsonSerializer::Serialize(Context, TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    {
        Error = TEXT("Could not save the Ruler Command event.");
        return false;
    }
    Log.Append(MoveTemp(Event));
    // Defeat and subsequent entry belong to this same accepted command.
    TMap<FString,int32> RootActivations;
    FlushTriggerRuntimeQueueToBattleQueue();
    if (!ResolveNativeReactions(Error,&RootActivations) || !ResolvePendingReplacementsMutating(Error)) return false;
    FlushTriggerRuntimeQueueToBattleQueue();
    if (!ResolveNativeReactions(Error,&RootActivations)) return false;
    State.RulerCommandUses.Add(Definition.DefinitionId,NextUses);
    if (Definition.RechargeTurns > 0)
        State.RulerCommandReadyAt.Add(Definition.DefinitionId,NextReadyAt);
    return true;
}
bool FOGTurnBattle::ApplyRulerFieldAttack(const UOGRulerTurnCommand& Definition, const FOGCombatUnitState& PowerSource,
    const TArray<FOGEntityId>& Targets, FString& Error)
{
    const FString SeedKey = State.BattleId.ToString() + PowerSource.UnitEntityId.ToString() +
        Definition.DefinitionId.ToString() + LexToString(Log.GetNextSequence());
    const FTCHARToUTF8 Bytes(*SeedKey);
    uint64 Seed = 14695981039346656037ull;
    for (int32 Index = 0; Index < Bytes.Length(); ++Index)
    {
        Seed ^= static_cast<uint8>(Bytes.Get()[Index]);
        Seed *= 1099511628211ull;
    }
    FOGDeterministicRng Rng(Seed);
    const auto& Attacker = PowerSource.Stats;
    for (const auto& Packet : Definition.DamagePackets)
    {
        const auto Reference = Packet.ResolveDefenseReference(Attacker);
        if (Packet.DamageType == EOGBaseDamageType::Physical && Reference.GetSign() <= 0)
        {
            Error = TEXT("The Ruler's resolved power does not satisfy this damage packet.");
            return false;
        }
        for (int32 Repeat = 0; Repeat < Packet.Repeats; ++Repeat)
        for (const auto& Id : Targets)
        {
            const auto* Target = FindUnit(Id);
            if (!Target || !Target->IsLivingFieldTarget()) continue;
            bool Eligible=false;
            if (!EvaluateNativeMechanicalCondition(Packet.Condition,PowerSource,*Target,Eligible,Error)) return false;
            if (!Eligible) continue;
            FNativeWideRates DefenderRates;
            FOGCombatStats Defender;
            FOGLargeNumber Amount;
            if (!ResolveNativePacketMagnitude(Packet,Attacker,nullptr,*Target,Defender,DefenderRates,Amount,Error)) return false;
            FOGDamageRequest Request;
            Request.BaseDamage = Amount;
            Request.DamageType = Packet.DamageType;
            Request.DefenseReference = Reference;
            Request.NegativeDefenseBase = Packet.NegativeDefenseBase;
            Request.bCanCrit = Packet.bCanCrit;
            Request.bCanBeBlocked = Packet.bCanBeBlocked;
            Request.bAllowHitOverflowReplication = Packet.bAllowHitOverflow;
            if (Packet.RankDamageBypassSourceReference.IsEmpty() &&
                !FOGCombatRankHooks::ResolveChannelMultiplier(PowerSource, *Target, OGRankSuppressionChannels::Damage(),
                RankSuppressionResolver, Request.RankSuppressionMultiplierBps, Error)) return false;
            OGCombatRateArithmetic::FBonuses WideBonuses;
            WideBonuses.DamageTakenProjectionDeltaBps=DefenderRates.DamageTaken-Defender.DamageTakenMultiplierBps;
            WideBonuses.DodgeProjectionDeltaBps=DefenderRates.Dodge-Defender.DodgeBps;
            const auto Hit = FOGCombatMath::ResolveDamage(Request, Attacker, Defender, Rng, WideBonuses);
            if (!Hit.bExactArithmeticValid)
            { Error=TEXT("Exact damage settlement is not representable."); return false; }
            FOGResolvedCombatAction Command;
            Command.SourceUnitId=PowerSource.UnitEntityId; Command.SkillId=Definition.DefinitionId; Command.TargetUnitIds.Add(Id);
            if (!Hit.TotalDamage.IsZero() && !ApplyNativeDamageWithRules(Command,PowerSource,Id,Hit.TotalDamage,
                Request.DamageType,Packet.RulePriority,Error)) return false;
        }
    }
    return true;
}
