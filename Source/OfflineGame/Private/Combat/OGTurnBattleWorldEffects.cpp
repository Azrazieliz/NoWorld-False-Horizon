#include "Combat/OGTurnBattle.h"
#include "Math/OGCheckedCombatClock.h"

bool FOGTurnBattle::ValidateNativeWorldEffectTiming(const FOGNativeEffectDefinition& D,FString& Error) const
{
    if (D.bUseOwnerActionClockInWorld)
    {
        if (D.Effect.Lifetime.Kind!=EOGEffectLifetimeKind::RealTimeMilliseconds &&
            D.WorldDurationMilliseconds==0 && D.WorldTickIntervalMilliseconds==0 && !D.HasClockConversion()) return true;
        Error=TEXT("A World owner-action effect cannot simultaneously run on elapsed time."); return false;
    }
    const bool Periodic=D.Mechanic==EOGNativeEffectMechanic::PeriodicDamage || D.Mechanic==EOGNativeEffectMechanic::PeriodicHealing;
    if ((D.Effect.Lifetime.Kind==EOGEffectLifetimeKind::Turns && D.WorldDurationMilliseconds<=0) ||
        (Periodic && D.WorldTickIntervalMilliseconds<=0))
    { Error=TEXT("Missing original World duration/periodic interval for effect: ")+D.Effect.EffectId.ToString(); return false; }
    return true;
}
void FOGTurnBattle::CollectNativeWorldFrozenEffects(const FOGCombatUnitState& Holder,TSet<FOGContentId>& Out) const
{
    Out.Reset();
    for (const auto& Active:Holder.NativeEffects)
        if (const auto* Definition=NativeEffectDefinitions.Find(Active.EffectId))
            for (const auto& Id:Definition->FreezeOtherWorldEffectIds) Out.Add(Id);
}
bool FOGTurnBattle::AdvanceNativeWorldEffectFrontier(int64 At,FString& Error)
{
    const int64 Before=State.WorldElapsedMilliseconds;
    if (State.ExecutionMode!=EOGCombatExecutionMode::World || Before<0 || At<Before)
    { Error=TEXT("Effect frontier requires monotonic World combat time."); return false; }
    const int64 Elapsed=At-Before;
    if (Elapsed==0) return true;
    // The status set remains constant over this open time interval: every
    // effect, cast or delivery event splits the shared due-event queue.
    // Rebase absolute deadlines once per interval, never per freeze source.
    for (auto& Holder:State.Units)
    {
        TSet<FOGContentId> Frozen; CollectNativeWorldFrozenEffects(Holder,Frozen);
        for (auto& Instance:Holder.NativeEffects)
        {
            if (Instance.bUsesExactClock)
            {
                const auto* Definition=NativeEffectDefinitions.Find(Instance.EffectId);
                if (!Definition || !AdvanceNativeEffectWorldClock(Instance,*Definition,
                    Frozen.Contains(Instance.EffectId)?0:Elapsed,At,Error))
                { if (Error.IsEmpty()) Error=TEXT("The World effect lost its original exact clock definition."); return false; }
                continue;
            }
            if (!Frozen.Contains(Instance.EffectId)) continue;
            const auto Shift=[&](int64& Deadline)
            {
                if (Deadline==-1) return true;
                int64 Shifted=0;
                if (Deadline<Before || !OGCheckedCombatClock::TryAdd(Deadline,Elapsed,Shifted)) return false;
                Deadline=Shifted; return true;
            };
            if (!Shift(Instance.ExpiresAtWorldMilliseconds) || !Shift(Instance.NextWorldTickMilliseconds))
            { Error=TEXT("Frozen World effect deadline cannot be represented without losing its retained time."); return false; }
        }
    }
    State.WorldElapsedMilliseconds=At; return true;
}
int64 FOGTurnBattle::GetNextNativeWorldEffectTime() const
{
    // All valid gameplay milliseconds are nonnegative, including MAX_int64.
    int64 Next=-1;
    auto Consider=[&](int64 Due) { if (Due>=0 && (Next<0 || Due<Next)) Next=Due; };
    for (const auto& Unit:State.Units)
    {
        TSet<FOGContentId> Frozen; CollectNativeWorldFrozenEffects(Unit,Frozen);
        for (const auto& I:Unit.NativeEffects)
        {
            if (Frozen.Contains(I.EffectId)) continue;
            Consider(I.ExpiresAtWorldMilliseconds);
            if (I.NextWorldTickMilliseconds>=0 &&
                (I.ExpiresAtWorldMilliseconds<0 || I.NextWorldTickMilliseconds<=I.ExpiresAtWorldMilliseconds))
                Consider(I.NextWorldTickMilliseconds);
        }
    }
    for (const auto& Pair:NativeFields)
    {
        const auto& Field=Pair.Value;
        Consider(Field.ExpiresAtWorldMilliseconds);
        if (Field.NextWorldPulseMilliseconds>=0 &&
            (Field.ExpiresAtWorldMilliseconds<0 || Field.NextWorldPulseMilliseconds<=Field.ExpiresAtWorldMilliseconds))
            Consider(Field.NextWorldPulseMilliseconds);
    }
    return Next;
}
bool FOGTurnBattle::ProcessNativeWorldEffectClock(int64 At,FString& Error)
{
    // One deterministic event at a time. Resolve its reactions before selecting the next event:
    // a dispel, refresh or death can invalidate another event at the same millisecond.
    FOGEntityId TargetId,InstanceId; bool Tick=false,FieldExpiry=false,FieldPulse=false; int64 Best=MAX_int64;
    FString BestKey;
    for (const auto& Unit:State.Units)
    {
        TSet<FOGContentId> Frozen; CollectNativeWorldFrozenEffects(Unit,Frozen);
        for (const auto& I:Unit.NativeEffects)
        {
            // A same-frontier removal or reapplication can change eligibility.
            // A due event is retained, not consumed, until its last freeze ends.
            if (Frozen.Contains(I.EffectId)) continue;
            const bool HasTick=I.NextWorldTickMilliseconds>=0 &&
                (I.ExpiresAtWorldMilliseconds<0 || I.NextWorldTickMilliseconds<=I.ExpiresAtWorldMilliseconds);
            const int64 Due=HasTick?I.NextWorldTickMilliseconds:I.ExpiresAtWorldMilliseconds;
            if (Due<0 || Due>At) continue;
            const FString Key=Unit.UnitEntityId.ToString()+TEXT("|")+I.InstanceId.ToString();
            if (!InstanceId.IsValid() || Due<Best || (Due==Best && Key<BestKey))
            { TargetId=Unit.UnitEntityId; InstanceId=I.InstanceId; Tick=HasTick; Best=Due; BestKey=Key; }
        }
    }
    for (const auto& Pair:NativeFields)
    {
        const auto& I=Pair.Value;
        const bool HasPulse=I.NextWorldPulseMilliseconds>=0 &&
            (I.ExpiresAtWorldMilliseconds<0 || I.NextWorldPulseMilliseconds<=I.ExpiresAtWorldMilliseconds);
        const int64 Due=HasPulse?I.NextWorldPulseMilliseconds:I.ExpiresAtWorldMilliseconds;
        if (Due<0 || Due>At) continue;
        const FString Key=I.OwnerUnitId.ToString()+TEXT("|")+I.InstanceId.ToString();
        if (!InstanceId.IsValid() || Due<Best || (Due==Best && Key<BestKey))
        { TargetId=I.OwnerUnitId; InstanceId=I.InstanceId; FieldExpiry=!HasPulse; FieldPulse=HasPulse; Tick=false; Best=Due; BestKey=Key; }
    }
    if (!InstanceId.IsValid()) return true;
    if (FieldPulse)
    {
        auto* Field=NativeFields.Find(InstanceId);
        const auto* Definition=Field?NativeFieldDefinitions.Find(Field->DefinitionId):nullptr;
        if (!Field || !Definition || Definition->WorldPulseIntervalMilliseconds<=0)
        { Error=TEXT("The due field pulse lost its exact instance or authored World interval."); return false; }
        int64 Next=0;
        if (!OGCheckedCombatClock::TryAdd(Field->NextWorldPulseMilliseconds,Definition->WorldPulseIntervalMilliseconds,Next) ||
            (Field->ExpiresAtWorldMilliseconds>=0 && Next>Field->ExpiresAtWorldMilliseconds))
            Field->NextWorldPulseMilliseconds=-1;
        else Field->NextWorldPulseMilliseconds=Next;
        // The existing one-event due queue settles all consequences before
        // selecting another field/effect, including expiry at this timestamp.
        return PulseNativeField(InstanceId,TEXT("world_interval"),Error);
    }
    if (FieldExpiry)
    {
        if (!RemoveNativeField(InstanceId,TEXT("world_expired"),Error) || !RefreshNativeFields(Error)) return false;
        FlushTriggerRuntimeQueueToBattleQueue();
        return ResolveNativeReactions(Error) && ResolvePendingReplacementsMutating(Error);
    }
    auto* Target=FindMutableUnit(TargetId);
    auto* Stored=Target?Target->NativeEffects.FindByPredicate([&](const auto& I){return I.InstanceId==InstanceId;}):nullptr;
    if (!Stored) { Error=TEXT("World effect clock lost its selected instance."); return false; }
    const auto Instance=*Stored; const auto* D=NativeEffectDefinitions.Find(Instance.EffectId);
    if (!D || !ValidateNativeWorldEffectTiming(*D,Error))
    { if (Error.IsEmpty()) Error=TEXT("World effect lost its admitted mechanic."); return false; }
    if (Tick)
    {
        const int64 Interval=Instance.WorldTickIntervalMilliseconds;
        if (Interval<=0)
        { Error=TEXT("World periodic interval is invalid."); return false; }
        // Commit this due tick even when the next one is beyond expiry or
        // beyond the current clock representation. Keep the effect itself;
        // never saturate a successor into a duplicate at the clock endpoint.
        if (Stored->bUsesExactClock)
        {
            if (!ConsumeNativeEffectWorldPulse(*Stored,*D,Error)) return false;
        }
        else
        {
            int64 Next=0;
            if (!OGCheckedCombatClock::TryAdd(Instance.NextWorldTickMilliseconds,Interval,Next) ||
                (Instance.ExpiresAtWorldMilliseconds>=0 && Next>Instance.ExpiresAtWorldMilliseconds))
                Stored->NextWorldTickMilliseconds=-1;
            else Stored->NextWorldTickMilliseconds=Next;
        }
        if (Target->IsAlive() && Target->Presence!=EOGCombatPresence::Removed)
        {
            FOGLargeNumber Amount;
            if (!FOGLargeNumber::TryMultiplyByInt64Exact(Instance.MagnitudePerStack,Instance.Stacks,Amount))
            { Error=TEXT("Exact World periodic amount cannot be represented."); return false; }
            if (D->Mechanic==EOGNativeEffectMechanic::PeriodicDamage)
            {
                int32 Rank=10000;
                if (!ResolveRankSuppressionMultiplier(Instance.SourceUnitId,TargetId,OGRankSuppressionChannels::Damage(),Rank,Error)) return false;
                if (Rank!=10000) Amount=FOGLargeNumber::ScaleByBasisPoints(Amount,Rank);
                const auto* Source=FindUnit(Instance.SourceUnitId);
                if (!Source) { Error=TEXT("World periodic consequence lost its real effect source."); return false; }
                FOGResolvedCombatAction Due; Due.SourceUnitId=Source->UnitEntityId; Due.SkillId=Instance.SourceSkillId;
                Due.TargetUnitIds.Add(TargetId);
                if (!ApplyNativeDamageWithRules(Due,*Source,TargetId,Amount,EOGBaseDamageType::Physical,
                    D->Effect.RulePriority,Error,true,nullptr,true,Instance.EffectId)) return false;
            }
            else if (D->Mechanic==EOGNativeEffectMechanic::PeriodicHealing)
            { if (!ApplyHealingMutating(Instance.SourceUnitId,TargetId,Amount,Instance.SourceSkillId,Error)) return false; }
            else { Error=TEXT("A nonperiodic mechanic cannot own a World tick."); return false; }
            RecordNativeEffect(EOGCombatLogEventType::EffectTicked,Instance.SourceUnitId,TargetId,
                Instance.SourceSkillId,Instance,TEXT("world_interval"));
        }
    }
    else
    {
        Target->NativeEffects.RemoveAll([&](const auto& I){return I.InstanceId==InstanceId;});
        RecordNativeEffect(EOGCombatLogEventType::EffectRemoved,Instance.SourceUnitId,TargetId,
            Instance.SourceSkillId,Instance,TEXT("world_expired"));
    }
    FlushTriggerRuntimeQueueToBattleQueue();
    // Settle within the clock candidate; the public wrapper starts a new root.
    return ResolveNativeReactions(Error) && ResolvePendingReplacementsMutating(Error);
}
