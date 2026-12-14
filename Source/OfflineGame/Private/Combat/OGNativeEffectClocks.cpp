#include "Combat/OGTurnBattle.h"
#include "Math/OGCheckedCombatClock.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
int64 NativeDelay(int64 Units,int64 PerBoundary)
{
    return Units/PerBoundary+(Units%PerBoundary!=0?1:0);
}
bool IsPeriodic(const FOGNativeEffectDefinition& D)
{
    return D.Mechanic==EOGNativeEffectMechanic::PeriodicDamage || D.Mechanic==EOGNativeEffectMechanic::PeriodicHealing;
}
}

bool FOGTurnBattle::ProjectNativeEffectClock(FOGNativeEffectInstance& I,const FOGNativeEffectDefinition& D,
    EOGCombatExecutionMode Mode,int64 Frontier,FString& Error) const
{
    int64 WorldUnits=0,ActionUnits=0;
    if (!I.bUsesExactClock || !D.HasClockConversion() || !D.ReadClockUnits(WorldUnits,ActionUnits,Error) ||
        Frontier<0 || I.ExactClockRemainingUnits< -1 || I.ExactClockNextPulseUnits< -1)
    { if (Error.IsEmpty()) Error=TEXT("Effect projection lost its exact source clock."); return false; }
    I.RemainingActions=I.ExactClockRemainingUnits<0?-1:NativeDelay(I.ExactClockRemainingUnits,ActionUnits);
    I.ExpiresAtWorldMilliseconds=-1; I.NextWorldTickMilliseconds=-1; I.WorldTickIntervalMilliseconds=0;
    if (Mode==EOGCombatExecutionMode::Turn) return true;
    if (Mode!=EOGCombatExecutionMode::World)
    { Error=TEXT("Unsupported native effect clock destination."); return false; }
    if (I.ExactClockRemainingUnits>=0 &&
        !OGCheckedCombatClock::TryAdd(Frontier,NativeDelay(I.ExactClockRemainingUnits,WorldUnits),I.ExpiresAtWorldMilliseconds))
    { Error=TEXT("The converted finite effect deadline cannot be represented."); return false; }
    I.WorldTickIntervalMilliseconds=D.WorldTickIntervalMilliseconds;
    if (I.ExactClockNextPulseUnits>=0 &&
        (I.ExactClockRemainingUnits<0 || I.ExactClockNextPulseUnits<=I.ExactClockRemainingUnits))
    {
        int64 Next=0;
        if (OGCheckedCombatClock::TryAdd(Frontier,NativeDelay(I.ExactClockNextPulseUnits,WorldUnits),Next))
            I.NextWorldTickMilliseconds=Next;
        // An encounter-long clock at its final representable frontier keeps
        // its true phase; it cannot fabricate another pulse at MAX_int64.
    }
    return true;
}

bool FOGTurnBattle::InitializeNativeEffectClock(FOGNativeEffectInstance& I,const FOGNativeEffectDefinition& D,
    const FOGNativeAbilityEffectOperation& Op,const FOGNativeEffectInstance* Inherited,FString& Error)
{
    I.bUsesExactClock=false; I.ExactClockRemainingUnits=-1; I.ExactClockNextPulseUnits=-1;
    I.ExactClockPulseCarryUnits=0;
    I.ExactClockConversionSequence=-1;
    const bool InheritLifetime=Inherited && Op.LifetimeInheritance==EOGNativeEffectLifetimeInheritance::SourceRemainingCapped;
    if (!D.HasClockConversion())
    {
        if (InheritLifetime && Inherited->bUsesExactClock)
        { Error=TEXT("A retained fractional effect lifetime needs the destination's original conversion rule."); return false; }
        return true;
    }
    int64 WorldUnits=0,ActionUnits=0;
    if (!D.ReadClockUnits(WorldUnits,ActionUnits,Error)) return false;
    I.bUsesExactClock=true;
    if (D.Effect.Lifetime.Kind!=EOGEffectLifetimeKind::Encounter)
    {
        if (State.ExecutionMode==EOGCombatExecutionMode::World && I.ExpiresAtWorldMilliseconds<State.WorldElapsedMilliseconds)
        { Error=TEXT("An already expired effect cannot acquire another live clock."); return false; }
        const int64 NativeRemaining=State.ExecutionMode==EOGCombatExecutionMode::World?
            I.ExpiresAtWorldMilliseconds-State.WorldElapsedMilliseconds:I.RemainingActions;
        const int64 Scale=State.ExecutionMode==EOGCombatExecutionMode::World?WorldUnits:ActionUnits;
        if (NativeRemaining<0 || NativeRemaining>MAX_int64/Scale)
        { Error=TEXT("The actual inherited effect lifetime cannot be represented in its source clock."); return false; }
        I.ExactClockRemainingUnits=NativeRemaining*Scale;
    }
    I.ExactClockNextPulseUnits=IsPeriodic(D)?ActionUnits*D.OwnerPulseInterval():-1;
    if (InheritLifetime && Inherited->bUsesExactClock)
    {
        const auto* Original=NativeEffectDefinitions.Find(Inherited->EffectId);
        int64 OriginalWorld=0,OriginalAction=0;
        if (!Original || !Original->ReadClockUnits(OriginalWorld,OriginalAction,Error) ||
            OriginalWorld!=WorldUnits || OriginalAction!=ActionUnits)
        { Error=TEXT("Retained fractional lifetimes require the same explicitly authored source clock ratio."); return false; }
        if (I.ExactClockRemainingUnits>=0)
        {
            if (Inherited->ExactClockRemainingUnits<0)
            { Error=TEXT("A finite effect cannot inherit an unbounded lifetime."); return false; }
            I.ExactClockRemainingUnits=FMath::Min(I.ExactClockRemainingUnits,Inherited->ExactClockRemainingUnits);
        }
        if (Op.IsMovedApplication())
        {
            if (D.OwnerPulseInterval()!=Original->OwnerPulseInterval())
            { Error=TEXT("A moved status cannot silently change its retained pulse interval."); return false; }
            I.ExactClockNextPulseUnits=Inherited->ExactClockNextPulseUnits;
            I.ExactClockPulseCarryUnits=Inherited->ExactClockPulseCarryUnits;
        }
    }
    else if (Inherited && Op.IsMovedApplication())
    { Error=TEXT("Moving a converted status requires its original exact periodic and duration snapshot."); return false; }
    return ProjectNativeEffectClock(I,D,State.ExecutionMode,State.WorldElapsedMilliseconds,Error);
}

bool FOGTurnBattle::ValidateNativeEffectClock(const FOGCombatUnitState& Holder,const FOGNativeEffectInstance& I,
    const FOGNativeEffectDefinition& D,FString& Error) const
{
    int64 WorldUnits=0,ActionUnits=0;
    if (!I.bUsesExactClock || !D.HasClockConversion() || !D.ReadClockUnits(WorldUnits,ActionUnits,Error))
    { if (Error.IsEmpty()) Error=TEXT("The effect has no admitted exact conversion clock."); return false; }
    const bool Finite=D.Effect.Lifetime.Kind!=EOGEffectLifetimeKind::Encounter;
    if ((Finite?(I.ExactClockRemainingUnits<0 || I.ExactClockRemainingUnits>D.Effect.Lifetime.Magnitude*ActionUnits):
            I.ExactClockRemainingUnits!=-1) ||
        (IsPeriodic(D)?(I.ExactClockNextPulseUnits<0 || I.ExactClockNextPulseUnits>ActionUnits*D.OwnerPulseInterval()):
            I.ExactClockNextPulseUnits!=-1) ||
        I.ExactClockPulseCarryUnits<0 || I.ExactClockPulseCarryUnits>=WorldUnits ||
        (I.ExactClockPulseCarryUnits>0 && (State.ExecutionMode!=EOGCombatExecutionMode::World || I.ExactClockNextPulseUnits!=0)) ||
        (State.ExecutionMode==EOGCombatExecutionMode::Turn &&
            ((Finite && I.ExactClockRemainingUnits==0) || I.ExactClockNextPulseUnits==0)) ||
        I.SourceAbilityKey.IsEmpty() || !I.SourceVersionId.IsValid() ||
        I.ExactClockConversionSequence< -1 || I.ExactClockConversionSequence>=Log.GetNextSequence())
    { Error=TEXT("The retained effect duration, phase or original source witness is invalid."); return false; }
    auto Expected=I;
    if (!ProjectNativeEffectClock(Expected,D,State.ExecutionMode,State.WorldElapsedMilliseconds,Error)) return false;
    if (I.RemainingActions!=Expected.RemainingActions || I.ExpiresAtWorldMilliseconds!=Expected.ExpiresAtWorldMilliseconds ||
        I.NextWorldTickMilliseconds!=Expected.NextWorldTickMilliseconds || I.WorldTickIntervalMilliseconds!=Expected.WorldTickIntervalMilliseconds)
    { Error=TEXT("The native effect schedule differs from its exact retained progress."); return false; }
    if (I.ExactClockConversionSequence>=0)
    {
        const auto& Events=Log.GetEvents();
        const auto* Witness=Events.FindByPredicate([&](const auto& E){return E.Sequence==I.ExactClockConversionSequence;});
        if (!Witness)
        {
            if (!Events.IsEmpty() && I.ExactClockConversionSequence<Events[0].Sequence) return true;
            Error=TEXT("The effect clock lost its actual conversion event."); return false;
        }
        TSharedPtr<FJsonObject> Json;
        if (Witness->Type!=EOGCombatLogEventType::EffectClockConverted || Witness->SourceUnitId!=I.SourceUnitId ||
            Witness->TargetUnitId!=Holder.UnitEntityId || Witness->SkillId!=I.SourceSkillId ||
            Witness->AcceptedSkillVersionId!=I.SourceVersionId ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Witness->PayloadJson),Json) || !Json)
        { Error=TEXT("The effect clock conversion has inconsistent original ownership."); return false; }
        const auto Matches=[&](const TCHAR* Name,const FString& Value)
        { FString Text; return Json->TryGetStringField(Name,Text) && Text==Value; };
        if (!Matches(TEXT("schema"),TEXT("noworld.native_effect_clock.v1")) ||
            !Matches(TEXT("instance_id"),I.InstanceId.ToString()) || !Matches(TEXT("effect_id"),I.EffectId.ToString()) ||
            !Matches(TEXT("source_ability_key"),I.SourceAbilityKey) || !Matches(TEXT("clock_owner_id"),I.ClockUnitId.ToString()) ||
            !Matches(TEXT("units_per_world_ms_exact"),LexToString(WorldUnits)) ||
            !Matches(TEXT("units_per_owner_action_exact"),LexToString(ActionUnits)) ||
            (D.OwnerPulseInterval()>1 && !Matches(TEXT("pulse_interval_actions_exact"),LexToString(D.OwnerPulseInterval()))) ||
            !Matches(TEXT("after_mode"),State.ExecutionMode==EOGCombatExecutionMode::World?TEXT("world"):TEXT("turn")))
        { Error=TEXT("The effect clock conversion no longer matches its admitted rule or current mode."); return false; }
    }
    return true;
}

bool FOGTurnBattle::ConvertNativeEffectClocks(EOGCombatExecutionMode Destination,FString& Error)
{
    if (Destination==State.ExecutionMode) return true;
    TArray<FOGEntityId> Holders;
    for (const auto& Holder:State.Units) Holders.Add(Holder.UnitEntityId);
    Holders.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& HolderId:Holders)
    {
        auto* Holder=FindMutableUnit(HolderId);
        TArray<FOGEntityId> Instances;
        for (const auto& I:Holder->NativeEffects) Instances.Add(I.InstanceId);
        Instances.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
        for (const auto& Id:Instances)
        {
            auto& I=*Holder->NativeEffects.FindByPredicate([&](const auto& V){return V.InstanceId==Id;});
            const auto* D=NativeEffectDefinitions.Find(I.EffectId);
            if (!D) { Error=TEXT("The changing effect clock lost its admitted source definition."); return false; }
            if (!D->HasClockConversion())
            {
                if (D->bUseOwnerActionClockInWorld)
                {
                    // This status retains one owner-action clock through
                    // either mode. A switch is not an eligible action.
                    if (I.bUsesExactClock || I.ExpiresAtWorldMilliseconds!=-1 || I.NextWorldTickMilliseconds!=-1 ||
                        I.WorldTickIntervalMilliseconds!=0 || I.AppliedAtOwnerAction>NativeOwnerActions.FindRef(I.ClockUnitId) ||
                        (D->OwnerPulseInterval()>1 && (I.NextOwnerPulseActions<=0 || I.NextOwnerPulseActions>D->OwnerPulseInterval())))
                    { Error=TEXT("The retained owner-action clock cannot be advanced by this mode change."); return false; }
                    continue;
                }
                if (D->OwnerPulseInterval()>1)
                { Error=TEXT("A multi-action phase requires the original timing rule before changing to another clock."); return false; }
                if (D->Effect.Lifetime.Kind!=EOGEffectLifetimeKind::Encounter)
                { Error=TEXT("This finite status has no original rule for carrying its remaining time between combat modes."); return false; }
                // The global due queue omits temporarily frozen effects. A
                // legacy encounter-long pulse at that frontier must not be
                // discarded by clearing its World deadline during conversion.
                if (State.ExecutionMode==EOGCombatExecutionMode::World &&
                    I.NextWorldTickMilliseconds>=0 && I.NextWorldTickMilliseconds<=State.WorldElapsedMilliseconds)
                { Error=TEXT("Settle the retained due World pulse before converting its clock."); return false; }
                const int64 Interval=Destination==EOGCombatExecutionMode::World?D->WorldTickIntervalMilliseconds:0;
                if (Interval>MAX_int64-State.WorldElapsedMilliseconds)
                { Error=TEXT("World effect interval exhausted."); return false; }
                I.WorldTickIntervalMilliseconds=Interval;
                I.NextWorldTickMilliseconds=Interval>0?State.WorldElapsedMilliseconds+Interval:-1;
                continue;
            }
            if (!ValidateNativeEffectClock(*Holder,I,*D,Error)) return false;
            if (I.ExactClockRemainingUnits==0 || I.ExactClockNextPulseUnits==0 || !Log.CanAppend())
            { Error=TEXT("Settle the retained due effect event before converting its clock."); return false; }
            const int64 Previous=I.ExactClockConversionSequence;
            if (!ProjectNativeEffectClock(I,*D,Destination,State.WorldElapsedMilliseconds,Error)) return false;
            I.AppliedAtOwnerAction=NativeOwnerActions.FindRef(I.ClockUnitId);
            I.ExactClockConversionSequence=Log.GetNextSequence();
            int64 WorldUnits=0,ActionUnits=0;
            if (!D->ReadClockUnits(WorldUnits,ActionUnits,Error)) return false;
            auto Json=MakeShared<FJsonObject>();
            Json->SetStringField(TEXT("schema"),TEXT("noworld.native_effect_clock.v1"));
            Json->SetStringField(TEXT("instance_id"),I.InstanceId.ToString());
            Json->SetStringField(TEXT("effect_id"),I.EffectId.ToString());
            Json->SetStringField(TEXT("source_ability_key"),I.SourceAbilityKey);
            Json->SetStringField(TEXT("clock_owner_id"),I.ClockUnitId.ToString());
            Json->SetStringField(TEXT("remaining_units_exact"),LexToString(I.ExactClockRemainingUnits));
            Json->SetStringField(TEXT("next_pulse_units_exact"),LexToString(I.ExactClockNextPulseUnits));
            Json->SetStringField(TEXT("units_per_world_ms_exact"),LexToString(WorldUnits));
            Json->SetStringField(TEXT("units_per_owner_action_exact"),LexToString(ActionUnits));
            if (D->OwnerPulseInterval()>1)
                Json->SetStringField(TEXT("pulse_interval_actions_exact"),LexToString(D->OwnerPulseInterval()));
            Json->SetStringField(TEXT("world_frontier_exact"),LexToString(State.WorldElapsedMilliseconds));
            Json->SetStringField(TEXT("owner_frontier_exact"),LexToString(NativeOwnerActions.FindRef(I.ClockUnitId)));
            Json->SetStringField(TEXT("previous_sequence_exact"),LexToString(Previous));
            Json->SetStringField(TEXT("before_mode"),State.ExecutionMode==EOGCombatExecutionMode::World?TEXT("world"):TEXT("turn"));
            Json->SetStringField(TEXT("after_mode"),Destination==EOGCombatExecutionMode::World?TEXT("world"):TEXT("turn"));
            FOGCombatLogEvent Event; Event.Type=EOGCombatLogEventType::EffectClockConverted;
            Event.SourceUnitId=I.SourceUnitId; Event.TargetUnitId=HolderId; Event.SkillId=I.SourceSkillId;
            Event.AcceptedSkillVersionId=I.SourceVersionId;
            Event.PayloadJson.Reset();
            if (!FJsonSerializer::Serialize(Json,TJsonWriterFactory<>::Create(&Event.PayloadJson)))
            { Error=TEXT("Cannot retain the actual effect clock conversion witness."); return false; }
            Log.Append(MoveTemp(Event));
        }
    }
    return true;
}

bool FOGTurnBattle::AdvanceNativeEffectTurnClock(FOGNativeEffectInstance& I,const FOGNativeEffectDefinition& D,
    bool& Pulse,FString& Error) const
{
    int64 WorldUnits=0,ActionUnits=0;
    if (!I.bUsesExactClock || !D.ReadClockUnits(WorldUnits,ActionUnits,Error) || ActionUnits<=0) return false;
    if (I.ExactClockNextPulseUnits==0 || I.ExactClockPulseCarryUnits!=0)
    { Error=TEXT("A due World phase has not settled before this owner action."); return false; }
    const auto Consumed=I.ExactClockRemainingUnits<0?ActionUnits:FMath::Min(ActionUnits,I.ExactClockRemainingUnits);
    Pulse=I.ExactClockNextPulseUnits>0 && I.ExactClockNextPulseUnits<=Consumed;
    if (I.ExactClockRemainingUnits>=0)
        I.ExactClockRemainingUnits-=Consumed;
    if (Pulse)
        I.ExactClockNextPulseUnits=ActionUnits*D.OwnerPulseInterval()-(Consumed-I.ExactClockNextPulseUnits);
    else if (I.ExactClockNextPulseUnits>0)
        I.ExactClockNextPulseUnits-=Consumed;
    return ProjectNativeEffectClock(I,D,EOGCombatExecutionMode::Turn,State.WorldElapsedMilliseconds,Error);
}

bool FOGTurnBattle::AdvanceNativeEffectWorldClock(FOGNativeEffectInstance& I,const FOGNativeEffectDefinition& D,
    int64 Elapsed,int64 Frontier,FString& Error) const
{
    int64 WorldUnits=0,ActionUnits=0;
    if (!I.bUsesExactClock || !D.ReadClockUnits(WorldUnits,ActionUnits,Error) || WorldUnits<=0 || Elapsed<0) return false;
    const auto Consume=[&](int64& Remaining)
    {
        if (Remaining<0) return;
        if (Elapsed>=NativeDelay(Remaining,WorldUnits)) Remaining=0;
        else Remaining-=Elapsed*WorldUnits; // Product is bounded by the retained amount.
    };
    if (Elapsed>0 && I.ExactClockNextPulseUnits>=0)
    {
        const auto Phase=I.ExactClockNextPulseUnits;
        if (Phase==0 || I.ExactClockPulseCarryUnits!=0)
        { Error=TEXT("The World clock cannot pass an unresolved status pulse."); return false; }
        if (I.ExactClockRemainingUnits>=0 && Phase>I.ExactClockRemainingUnits &&
            Elapsed>=NativeDelay(I.ExactClockRemainingUnits,WorldUnits))
        {
            // A later pulse and an earlier expiry may round to the same
            // native millisecond. Never turn that later pulse into a hit.
            I.ExactClockNextPulseUnits-=I.ExactClockRemainingUnits;
        }
        else
        {
            const auto Due=NativeDelay(Phase,WorldUnits);
            if (Elapsed>Due) { Error=TEXT("The World frontier passed a scheduled periodic event."); return false; }
            if (Elapsed==Due)
            {
                I.ExactClockPulseCarryUnits=(WorldUnits-Phase%WorldUnits)%WorldUnits;
                I.ExactClockNextPulseUnits=0;
            }
            else I.ExactClockNextPulseUnits-=Elapsed*WorldUnits; // strictly below the retained phase
        }
    }
    Consume(I.ExactClockRemainingUnits);
    return ProjectNativeEffectClock(I,D,EOGCombatExecutionMode::World,Frontier,Error);
}

bool FOGTurnBattle::ConsumeNativeEffectWorldPulse(FOGNativeEffectInstance& I,const FOGNativeEffectDefinition& D,FString& Error) const
{
    int64 WorldUnits=0,ActionUnits=0;
    if (!I.bUsesExactClock || !D.ReadClockUnits(WorldUnits,ActionUnits,Error) ||
        !IsPeriodic(D) || I.ExactClockNextPulseUnits!=0)
    { if (Error.IsEmpty()) Error=TEXT("The World pulse has no actual due exact phase."); return false; }
    if (I.ExactClockPulseCarryUnits<0 || I.ExactClockPulseCarryUnits>=WorldUnits)
    { Error=TEXT("The due status has no valid retained fractional carry."); return false; }
    I.ExactClockNextPulseUnits=ActionUnits*D.OwnerPulseInterval()-I.ExactClockPulseCarryUnits;
    I.ExactClockPulseCarryUnits=0;
    return ProjectNativeEffectClock(I,D,EOGCombatExecutionMode::World,State.WorldElapsedMilliseconds,Error);
}
