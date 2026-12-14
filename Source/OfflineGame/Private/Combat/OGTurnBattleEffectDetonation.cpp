#include "Combat/OGTurnBattle.h"
#include "Combat/OGCombatMath.h"
#include "Random/OGDeterministicRng.h"
#include "Dom/JsonObject.h"

namespace
{
bool CountPulses(const FOGNativeAbilityEffectOperation& Op,const FOGNativeEffectInstance& I,
    const FOGNativeEffectDefinition& D,const FOGTurnBattleState& State,int64& Count,FString& Error)
{
    Count=0;
    if (Op.DetonationPulsePolicy==EOGNativeDetonationPulsePolicy::ExplicitCount)
    {
        Count=Op.DetonationPulseCount;
        if (Count>0) return true;
        Error=TEXT("Detonation lost its positive authored pulse count."); return false;
    }
    if (Op.DetonationPulsePolicy!=EOGNativeDetonationPulsePolicy::RemainingScheduled)
    { Error=TEXT("Detonation lost its authored pulse policy."); return false; }
    if (I.bUsesExactClock)
    {
        int64 WorldUnits=0,ActionUnits=0;
        if (!D.ReadClockUnits(WorldUnits,ActionUnits,Error) || ActionUnits<=0 ||
            I.ExactClockRemainingUnits<0 || I.ExactClockNextPulseUnits<0)
        { if (Error.IsEmpty()) Error=TEXT("Remaining-schedule detonation needs the actual finite duration and periodic phase."); return false; }
        if (I.ExactClockNextPulseUnits>I.ExactClockRemainingUnits) return true;
        const int64 Period=ActionUnits*D.OwnerPulseInterval();
        const auto Remaining=I.ExactClockRemainingUnits-I.ExactClockNextPulseUnits;
        if (I.ExactClockPulseCarryUnits<0 || I.ExactClockPulseCarryUnits>=WorldUnits ||
            (I.ExactClockPulseCarryUnits>0 && I.ExactClockNextPulseUnits!=0))
        { Error=TEXT("The retained pulse count has no admissible World carry."); return false; }
        int64 Later=Remaining/Period;
        if (Remaining%Period>=Period-I.ExactClockPulseCarryUnits) ++Later;
        if (Later==MAX_int64) { Error=TEXT("The exact remaining pulse count cannot be represented."); return false; }
        Count=Later+1; return true;
    }
    if (State.ExecutionMode==EOGCombatExecutionMode::Turn || D.bUseOwnerActionClockInWorld)
    {
        if (I.RemainingActions<=0)
        { Error=TEXT("Remaining-schedule detonation needs a finite retained owner-action lifetime."); return false; }
        const auto Interval=D.OwnerPulseInterval();
        const auto Next=Interval==1?1:I.NextOwnerPulseActions;
        if (Next<=0 || Next>Interval)
        { Error=TEXT("The retained owner-action pulse phase is not valid."); return false; }
        if (Next<=I.RemainingActions) Count=1+(I.RemainingActions-Next)/Interval;
        return true;
    }
    if (I.ExpiresAtWorldMilliseconds<0)
    { Error=TEXT("An encounter-long effect needs an explicit detonation pulse count."); return false; }
    if (I.WorldTickIntervalMilliseconds<=0 || I.ExpiresAtWorldMilliseconds<State.WorldElapsedMilliseconds)
    { Error=TEXT("Detonation lost its valid retained World periodic schedule."); return false; }
    if (I.NextWorldTickMilliseconds==-1) return true;
    if (I.NextWorldTickMilliseconds<State.WorldElapsedMilliseconds || I.NextWorldTickMilliseconds>I.ExpiresAtWorldMilliseconds)
    { Error=TEXT("Detonation has inconsistent retained periodic timing."); return false; }
    const int64 Later=(I.ExpiresAtWorldMilliseconds-I.NextWorldTickMilliseconds)/I.WorldTickIntervalMilliseconds;
    if (Later==MAX_int64)
    { Error=TEXT("Remaining detonation pulse count cannot be represented."); return false; }
    Count=Later+1; return true;
}
}

bool FOGTurnBattle::ExecuteNativeEffectDetonation(const FOGResolvedCombatAction& Action,
    const FOGNativeAbilityEffectOperation& Op,int32 Index,const FOGEntityId& TargetId,
    FOGDeterministicRng& Rng,FString& Error)
{
    const auto* D=NativeEffectDefinitions.Find(Op.Id);
    const auto* Holder=FindUnit(TargetId);
    if (!D || !Holder || !FindUnit(Action.SourceUnitId) || !Action.ActionId.IsValid() ||
        Op.Operation!=EOGNativeEffectOperation::DetonateEffect)
    { Error=TEXT("Detonation requires the actual accepted action, holder and exact installed effect."); return false; }
    if (D->Mechanic!=EOGNativeEffectMechanic::PeriodicDamage && D->Mechanic!=EOGNativeEffectMechanic::PeriodicHealing)
    { Error=TEXT("Detonation requires an installed periodic damage or healing mechanic."); return false; }
    if (!Holder->IsAlive() || Holder->Presence==EOGCombatPresence::Removed || !Op.CanRemoveEffect(*D) ||
        (Op.DispelSelection==EOGNativeDispelSelection::Beneficial && !D->bBeneficial) ||
        (Op.DispelSelection==EOGNativeDispelSelection::Harmful && D->bBeneficial) ||
        (Op.MinimumDispelPotencyTier>=0 && D->Effect.PotencyTier<Op.MinimumDispelPotencyTier) ||
        (Op.MaximumDispelPotencyTier>=0 && D->Effect.PotencyTier>Op.MaximumDispelPotencyTier) ||
        (!Op.AllowedDispelMechanics.IsEmpty() && !Op.AllowedDispelMechanics.Contains(D->Mechanic))) return true;

    struct FInput { FOGEntityId Instance; int64 Pulses=0; };
    TArray<FInput> Inputs;
    for (const auto& I:Holder->NativeEffects)
    {
        if (I.EffectId!=Op.Id || (Op.bOnlyOwnSource && !IsNativeEffectExclusivelyOwned(*D,I,Action.SourceUnitId))) continue;
        int64 Pulses=0;
        if (!CountPulses(Op,I,*D,State,Pulses,Error)) return false;
        if (Pulses>0) Inputs.Add({I.InstanceId,Pulses});
    }
    if (Inputs.IsEmpty() || !FOGCombatMath::RollBasisPoints(Op.ApplicationChanceBps,Rng)) return true;
    Inputs.Sort([](const auto& A,const auto& B){return A.Instance.ToString()<B.Instance.ToString();});
    for (int32 N=0;N<FMath::Min(Op.MaximumRemovals,Inputs.Num());++N)
    {
        auto* Current=FindMutableUnit(TargetId);
        if (!Current || !Current->IsAlive() || Current->Presence==EOGCombatPresence::Removed) break;
        const int32 At=Current->NativeEffects.IndexOfByPredicate([&](const auto& I){return I.InstanceId==Inputs[N].Instance;});
        if (At==INDEX_NONE) continue;
        const auto Snapshot=Current->NativeEffects[At];
        int64 Pulses=0;
        if (!CountPulses(Op,Snapshot,*D,State,Pulses,Error)) return false;
        if (Pulses<=0) continue;
        const bool Original=Op.DetonationCredit==EOGNativeDetonationCredit::OriginalEffectSource;
        if (!Original && Op.DetonationCredit!=EOGNativeDetonationCredit::ActingSource)
        { Error=TEXT("Detonation has no authored consequence credit."); return false; }
        const auto Credit=Original?Snapshot.SourceUnitId:Action.SourceUnitId;
        const auto CreditSkill=Original?Snapshot.SourceSkillId:Action.SkillId;
        const auto* CreditUnit=FindUnit(Credit);
        if (!CreditUnit || !CreditSkill.IsValid())
        { Error=TEXT("Detonation lost its actual credited source."); return false; }
        FOGLargeNumber PerPulse,Raw,Amount;
        if (!FOGLargeNumber::TryMultiplyByInt64Exact(Snapshot.MagnitudePerStack,Snapshot.Stacks,PerPulse) ||
            !FOGLargeNumber::TryMultiplyByInt64Exact(PerPulse,Pulses,Raw))
        { Error=TEXT("Exact aggregated detonation magnitude cannot be represented."); return false; }
        Amount=Raw;
        if (D->Mechanic==EOGNativeEffectMechanic::PeriodicDamage)
        {
            int32 Rank=10000;
            if (!ResolveRankSuppressionMultiplier(Credit,TargetId,OGRankSuppressionChannels::Damage(),Rank,Error)) return false;
            if (Rank!=10000) Amount=FOGLargeNumber::ScaleByBasisPoints(Amount,Rank);
        }
        auto Evidence=MakeShared<FJsonObject>();
        Evidence->SetStringField(TEXT("action_id"),Action.ActionId.ToString());
        Evidence->SetNumberField(TEXT("operation_index"),Index);
        Evidence->SetStringField(TEXT("original_source_id"),Snapshot.SourceUnitId.ToString());
        Evidence->SetStringField(TEXT("original_skill_id"),Snapshot.SourceSkillId.ToString());
        Evidence->SetStringField(TEXT("original_version_id"),Snapshot.SourceVersionId.ToString());
        Evidence->SetStringField(TEXT("original_ability_key"),Snapshot.SourceAbilityKey);
        Snapshot.ReturnedBy.WriteTo(*Evidence);
        Evidence->SetStringField(TEXT("credit_source_id"),Credit.ToString());
        Evidence->SetStringField(TEXT("credit_skill_id"),CreditSkill.ToString());
        Evidence->SetStringField(TEXT("pulse_count_exact"),LexToString(Pulses));
        Evidence->SetStringField(TEXT("raw_amount_exact"),Raw.ToExactString());
        Evidence->SetStringField(TEXT("packet_amount_exact"),Amount.ToExactString());
        // Detonation consumes the selected status in the same detached action
        // before applying its one aggregate consequence. No tick is replayed.
        // A failed executor rejects the complete candidate, including removal.
        Current->NativeEffects.RemoveAt(At);
        RecordNativeEffect(EOGCombatLogEventType::EffectRemoved,Action.SourceUnitId,TargetId,Action.SkillId,Snapshot,
            TEXT("detonated"),nullptr,INDEX_NONE,0,0,nullptr,Evidence);
        if (D->Mechanic==EOGNativeEffectMechanic::PeriodicDamage)
        {
            FOGResolvedCombatAction Due;
            Due.SourceUnitId=Credit; Due.SkillId=CreditSkill; Due.TargetUnitIds.Add(TargetId);
            if (!Original) Due.ActionId=Action.ActionId; // Do not assign another actor's accepted action to the original source.
            if (!ApplyNativeDamageWithRules(Due,*CreditUnit,TargetId,Amount,EOGBaseDamageType::Physical,
                D->Effect.RulePriority,Error,true,nullptr,true,Snapshot.EffectId)) return false;
        }
        else if (!ApplyHealingMutating(Credit,TargetId,Amount,CreditSkill,Error)) return false;
    }
    return true;
}
