#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGPlayerTurnTactics.h"
#include "Persistence/OGWorldStore.h"
#include "Misc/LexFromString.h"

#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
const FOGCombatUnitState* FindUnit(
    const FOGTurnBattleState& State,
    const FOGEntityId& UnitId)
{
    return State.Units.FindByPredicate(
        [&UnitId](const FOGCombatUnitState& Unit)
        {
            return Unit.UnitEntityId == UnitId;
        });
}

void AddOutcomeState(const FOGTurnBattleState& State,const TSharedRef<FJsonObject>& Payload)
{
    if (State.EncounterDefinitionId.IsValid()) Payload->SetStringField(TEXT("encounter_definition_id"),State.EncounterDefinitionId.ToString());
    Payload->SetNumberField(TEXT("battle_status_after"),static_cast<uint8>(State.Status));
    if (State.Status==EOGTurnBattleStatus::Completed)
        Payload->SetStringField(TEXT("terminal_reward_roster_proof"),FOGCombatActionJournal::TerminalRewardRosterProof(State));
    TArray<int32> Living;
    for (const auto& Unit:State.Units)
        if (State.KeepsTeamInContention(Unit)) Living.AddUnique(Unit.TeamIndex);
    Living.Sort(); TArray<TSharedPtr<FJsonValue>> Teams;
    for (const auto Team:Living) Teams.Add(MakeShared<FJsonValueNumber>(Team));
    Payload->SetArrayField(TEXT("living_team_indices_after"),MoveTemp(Teams));
}
bool AddUnitDelta(
    const FOGCombatUnitState& Before,
    const FOGCombatUnitState& After,
    TArray<TSharedPtr<FJsonValue>>& OutDeltas)
{
    if (Before.CurrentHp == After.CurrentHp && Before.Stats.MaxHp==After.Stats.MaxHp &&
        Before.Stats.Attack==After.Stats.Attack && Before.Stats.Defense==After.Stats.Defense &&
        Before.Stats.Speed==After.Stats.Speed && Before.DefaultActionDelay==After.DefaultActionDelay &&
        Before.SkillSet.CurrentForm==After.SkillSet.CurrentForm && Before.IdentityId==After.IdentityId &&
        Before.Presence == After.Presence &&
        Before.NextActionValue == After.NextActionValue &&
        Before.OccupiedLaneIndex == After.OccupiedLaneIndex &&
        Before.BattleResources == After.BattleResources && Before.NativeEffects == After.NativeEffects)
    {
        return false;
    }

    TSharedRef<FJsonObject> Delta = MakeShared<FJsonObject>();
    Delta->SetStringField(TEXT("unit_id"), After.UnitEntityId.ToString());
    Delta->SetStringField(TEXT("hp_before"), Before.CurrentHp.ToDebugString());
    Delta->SetStringField(TEXT("hp_after"), After.CurrentHp.ToDebugString());
    Delta->SetStringField(TEXT("hp_exact_before"),Before.CurrentHp.ToExactString());
    Delta->SetStringField(TEXT("hp_exact_after"),After.CurrentHp.ToExactString());
    Delta->SetStringField(TEXT("max_hp_before"),Before.Stats.MaxHp.ToDebugString());
    Delta->SetStringField(TEXT("max_hp_after"),After.Stats.MaxHp.ToDebugString());
    Delta->SetStringField(TEXT("max_hp_exact_before"),Before.Stats.MaxHp.ToExactString());
    Delta->SetStringField(TEXT("max_hp_exact_after"),After.Stats.MaxHp.ToExactString());
    Delta->SetStringField(TEXT("attack_exact_before"),Before.Stats.Attack.ToExactString());
    Delta->SetStringField(TEXT("attack_exact_after"),After.Stats.Attack.ToExactString());
    Delta->SetStringField(TEXT("defense_exact_before"),Before.Stats.Defense.ToExactString());
    Delta->SetStringField(TEXT("defense_exact_after"),After.Stats.Defense.ToExactString());
    Delta->SetNumberField(TEXT("speed_before"),Before.Stats.Speed);
    Delta->SetNumberField(TEXT("speed_after"),After.Stats.Speed);
    Delta->SetStringField(TEXT("default_action_delay_exact_before"),LexToString(Before.DefaultActionDelay));
    Delta->SetStringField(TEXT("default_action_delay_exact_after"),LexToString(After.DefaultActionDelay));
    Delta->SetStringField(TEXT("identity_id"),After.IdentityId.ToString());
    Delta->SetStringField(TEXT("version_before"),Before.SkillSet.CurrentForm.ToString());
    Delta->SetStringField(TEXT("version_after"),After.SkillSet.CurrentForm.ToString());
    Delta->SetNumberField(TEXT("presence_before"),
        static_cast<double>(static_cast<uint8>(Before.Presence)));
    Delta->SetNumberField(TEXT("presence_after"),
        static_cast<double>(static_cast<uint8>(After.Presence)));
    Delta->SetStringField(TEXT("next_action_before"),
        LexToString(Before.NextActionValue));
    Delta->SetStringField(TEXT("next_action_after"),
        LexToString(After.NextActionValue));
    Delta->SetNumberField(TEXT("lane_before"),
        static_cast<double>(Before.OccupiedLaneIndex));
    Delta->SetNumberField(TEXT("lane_after"),
        static_cast<double>(After.OccupiedLaneIndex));
    auto Resources=[](const TArray<FOGCombatResourceValue>& Values)
    {
        TArray<TSharedPtr<FJsonValue>> Rows;
        for (const auto& Value:Values)
        {
            auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("resource_id"),Value.ResourceId.ToString());
            Row->SetStringField(TEXT("value_exact"),LexToString(Value.Value));
            Row->SetStringField(TEXT("maximum_exact"),LexToString(Value.Maximum));
            Rows.Add(MakeShared<FJsonValueObject>(Row));
        }
        return Rows;
    };
    Delta->SetArrayField(TEXT("battle_resources_before"),Resources(Before.BattleResources));
    Delta->SetArrayField(TEXT("battle_resources_after"),Resources(After.BattleResources));
    auto Effects=[](const TArray<FOGNativeEffectInstance>& Values)
    {
        TArray<TSharedPtr<FJsonValue>> Rows;
        for (const auto& I:Values)
        {
            auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("instance_id"),I.InstanceId.ToString());
            Row->SetStringField(TEXT("effect_id"),I.EffectId.ToString());
            Row->SetStringField(TEXT("source_unit_id"),I.SourceUnitId.ToString());
            Row->SetStringField(TEXT("source_skill_id"),I.SourceSkillId.ToString());
            if (!I.SourceAbilityKey.IsEmpty())
            {
                Row->SetStringField(TEXT("source_version_id"),I.SourceVersionId.ToString());
                Row->SetStringField(TEXT("source_ability_key"),I.SourceAbilityKey);
            }
            I.ReturnedBy.WriteTo(*Row);
            TArray<TSharedPtr<FJsonValue>> ReturnedContributions;
            for (const auto& Share:I.StackContributions)
            {
                if (Share.ReturnedBy.Transfers.IsEmpty()) continue;
                auto Contribution=MakeShared<FJsonObject>();
                Share.ReturnedBy.WriteTo(*Contribution);
                Contribution->SetStringField(TEXT("source_unit_id"),Share.SourceUnitId.ToString());
                Contribution->SetStringField(TEXT("source_skill_id"),Share.SourceSkillId.ToString());
                Contribution->SetStringField(TEXT("source_version_id"),Share.SourceVersionId.ToString());
                Contribution->SetStringField(TEXT("source_ability_key"),Share.SourceAbilityKey);
                Contribution->SetNumberField(TEXT("stacks"),Share.Stacks);
                ReturnedContributions.Add(MakeShared<FJsonValueObject>(Contribution));
            }
            if (!ReturnedContributions.IsEmpty())
                Row->SetArrayField(TEXT("returned_contributions"),MoveTemp(ReturnedContributions));
            Row->SetStringField(TEXT("clock_unit_id"),I.ClockUnitId.ToString());
            Row->SetNumberField(TEXT("stacks"),I.Stacks);
            Row->SetStringField(TEXT("remaining_actions_exact"),LexToString(I.RemainingActions));
            if (I.NextOwnerPulseActions>0)
                Row->SetStringField(TEXT("next_owner_pulse_actions_exact"),LexToString(I.NextOwnerPulseActions));
            Row->SetStringField(TEXT("applied_at_owner_action_exact"),LexToString(I.AppliedAtOwnerAction));
            Row->SetStringField(TEXT("expires_world_ms_exact"),LexToString(I.ExpiresAtWorldMilliseconds));
            Row->SetStringField(TEXT("next_world_tick_ms_exact"),LexToString(I.NextWorldTickMilliseconds));
            Row->SetStringField(TEXT("world_tick_interval_ms_exact"),LexToString(I.WorldTickIntervalMilliseconds));
            Row->SetBoolField(TEXT("uses_exact_clock"),I.bUsesExactClock);
            Row->SetStringField(TEXT("clock_remaining_units_exact"),LexToString(I.ExactClockRemainingUnits));
            Row->SetStringField(TEXT("clock_next_pulse_units_exact"),LexToString(I.ExactClockNextPulseUnits));
            if (I.ExactClockPulseCarryUnits)
                Row->SetStringField(TEXT("clock_pulse_carry_units_exact"),LexToString(I.ExactClockPulseCarryUnits));
            Row->SetStringField(TEXT("clock_conversion_sequence_exact"),LexToString(I.ExactClockConversionSequence));
            Row->SetStringField(TEXT("magnitude_per_stack"),I.MagnitudePerStack.ToDebugString());
            Row->SetStringField(TEXT("barrier_remaining"),I.BarrierRemaining.ToDebugString());
            Row->SetStringField(TEXT("barrier_remaining_exact"),I.BarrierRemaining.ToExactString());
            Rows.Add(MakeShared<FJsonValueObject>(Row));
        }
        return Rows;
    };
    Delta->SetArrayField(TEXT("effects_before"),Effects(Before.NativeEffects));
    Delta->SetArrayField(TEXT("effects_after"),Effects(After.NativeEffects));
    OutDeltas.Add(MakeShared<FJsonValueObject>(Delta));
    return true;
}

bool AddNativeReactions(const FOGTurnBattleState& Before,const FOGTurnBattleState& After,
    const TArray<FOGNativeReactionRecord>& Reactions,const TSharedRef<FJsonObject>& Payload,
    TArray<FOGEntityId>& Related,FString& Error)
{
    TArray<TSharedPtr<FJsonValue>> Rows; TSet<int64> Queues;
    for (const auto& R:Reactions)
    {
        if (R.QueueSequence<0 || R.SourceSequence<0 || Queues.Contains(R.QueueSequence) ||
            !R.PassiveSkillId.IsValid() || !R.TriggerId.IsValid() || R.EventType.IsNone() || R.Outcome.IsEmpty() ||
            !FindUnit(Before,R.Action.SourceUnitId) || !FindUnit(After,R.Action.SourceUnitId) || !R.Action.SkillId.IsValid())
        { Error=TEXT("Native reaction receipt has invalid causal identity."); return false; }
        Queues.Add(R.QueueSequence);
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("queue_sequence_exact"),LexToString(R.QueueSequence));
        Row->SetStringField(TEXT("source_sequence_exact"),LexToString(R.SourceSequence));
        Row->SetStringField(TEXT("passive_skill_id"),R.PassiveSkillId.ToString());
        Row->SetStringField(TEXT("trigger_id"),R.TriggerId.ToString());
        Row->SetStringField(TEXT("event_type"),R.EventType.ToString());
        Row->SetStringField(TEXT("event_source_unit_id"),R.EventSourceUnitId.IsValid()?R.EventSourceUnitId.ToString():TEXT(""));
        Row->SetStringField(TEXT("event_target_unit_id"),R.EventTargetUnitId.IsValid()?R.EventTargetUnitId.ToString():TEXT(""));
        Row->SetStringField(TEXT("event_skill_id"),R.EventSkillId.ToString());
        Row->SetStringField(TEXT("source_unit_id"),R.Action.SourceUnitId.ToString());
        Row->SetStringField(TEXT("skill_id"),R.Action.SkillId.ToString());
        Row->SetStringField(TEXT("outcome"),R.Outcome); Row->SetBoolField(TEXT("executed"),R.bExecuted);
        if (R.bExecuted)
        {
            if (!R.Action.ActionId.IsValid() || R.Action.TargetUnitIds.IsEmpty() || R.Action.InterruptPriority<=0)
            { Error=TEXT("Executed native reaction has no concrete accepted action."); return false; }
            Row->SetStringField(TEXT("action_id"),R.Action.ActionId.ToString());
            Row->SetStringField(TEXT("resolution_json"),R.Action.ResolutionJson);
            Related.AddUnique(R.Action.SourceUnitId);
            TArray<TSharedPtr<FJsonValue>> Targets;
            for (const auto& Id:R.Action.TargetUnitIds)
            {
                if (!FindUnit(Before,Id) || !FindUnit(After,Id)) { Error=TEXT("Native reaction target is absent from recorded snapshots."); return false; }
                Related.AddUnique(Id); Targets.Add(MakeShared<FJsonValueString>(Id.ToString()));
            }
            Row->SetArrayField(TEXT("target_unit_ids"),MoveTemp(Targets));
        }
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Payload->SetArrayField(TEXT("native_reactions"),MoveTemp(Rows)); return true;
}
}

bool FOGCombatActionJournal::BuildResolvedActionEvent(
    const FOGTurnBattleState& Before,
    const FOGTurnBattleState& After,
    const FOGResolvedCombatAction& Action,
    const FOGEntityId& OwningRulerId,
    int64 WorldTick,
    FOGWorldEvent& OutEvent,
    FString& OutError)
{
    return BuildResolvedActionEvent(Before,After,Action,{},OwningRulerId,WorldTick,OutEvent,OutError);
}
namespace
{
bool BuildNativeTurnEvent(const FOGTurnBattleState& Before,const FOGTurnBattleState& After,const FOGResolvedCombatAction& Action,
    const TArray<FOGNativeReactionRecord>& Reactions,const FOGEntityId& OwningRulerId,int64 WorldTick,
    FOGWorldEvent& OutEvent,FString& OutError, bool bRulerCommand,EOGTurnCommandProvenance Provenance=EOGTurnCommandProvenance::Unknown,
    const FOGEntityId& PreviousReceipt=FOGEntityId(),bool bOpeningSetupReferencesMatch=false,bool bLiveSetupContinuity=false)
{
    OutEvent = FOGWorldEvent();
    OutError.Reset();

    if (!Before.BattleId.IsValid() ||
        After.BattleId != Before.BattleId ||
        !OwningRulerId.IsValid() ||
        WorldTick < 0 ||
        !Action.ActionId.IsValid() ||
        !Action.SourceUnitId.IsValid() ||
        Action.TargetUnitIds.IsEmpty() ||
        !Action.SkillId.IsValid())
    {
        OutError = TEXT("Canonical combat action event has incomplete identity.");
        return false;
    }

    if (bRulerCommand && (Action.SourceUnitId != OwningRulerId ||
        Before.ExecutionMode!=EOGCombatExecutionMode::Turn || After.ExecutionMode!=EOGCombatExecutionMode::Turn ||
        Before.ResolvedOrdinaryTurns!=After.ResolvedOrdinaryTurns ||
        Before.RulerCommandSlots!=After.RulerCommandSlots ||
        !Before.RulerCommandSlots.Contains(Action.SkillId) ||
        Before.RulerCommandUses.FindRef(Action.SkillId) >= MAX_int32 ||
        After.RulerCommandUses.FindRef(Action.SkillId) != Before.RulerCommandUses.FindRef(Action.SkillId) + 1))
    {
        OutError = TEXT("The receipt requires an executed Ruler Command from the saved encounter loadout.");
        return false;
    }
    if (!bRulerCommand && (!FindUnit(Before, Action.SourceUnitId) ||
        !FindUnit(After, Action.SourceUnitId)))
    {
        OutError = TEXT("Canonical combat action source is absent from the battle snapshots.");
        return false;
    }

    TSharedRef<FJsonObject> Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("battle_id"), Before.BattleId.ToString());
    AddOutcomeState(After,Payload);
    Payload->SetStringField(TEXT("action_id"), Action.ActionId.ToString());
    Payload->SetStringField(TEXT("source_unit_id"), Action.SourceUnitId.ToString());
    const TCHAR* CommandProvenance = nullptr;
    switch (Provenance)
    {
        case EOGTurnCommandProvenance::LocalPlayerContact:
            CommandProvenance = TEXT("local_player_turn_contact"); break;
        case EOGTurnCommandProvenance::LocalPlayerAutoContact:
            CommandProvenance = TEXT("local_player_auto_turn_contact"); break;
        case EOGTurnCommandProvenance::OwnedWithoutInputProof:
            CommandProvenance = TEXT("owned_turn_without_input_proof"); break;
        case EOGTurnCommandProvenance::NonPlayer:
            CommandProvenance = TEXT("non_player_turn"); break;
        default: break;
    }
    if (!bRulerCommand && CommandProvenance)
        Payload->SetStringField(TEXT("command_provenance"), CommandProvenance);
    if (!bRulerCommand && CommandProvenance && PreviousReceipt.IsValid() &&
        Before.ExecutionMode==EOGCombatExecutionMode::Turn && After.ExecutionMode==EOGCombatExecutionMode::Turn)
    {
        Payload->SetStringField(TEXT("previous_turn_receipt_id"), PreviousReceipt.ToString());
        Payload->SetStringField(TEXT("ordinary_turns_before_exact"), LexToString(Before.ResolvedOrdinaryTurns));
        Payload->SetStringField(TEXT("ordinary_turns_after_exact"), LexToString(After.ResolvedOrdinaryTurns));
        if (bOpeningSetupReferencesMatch)
        {
            Payload->SetBoolField(TEXT("opening_setup_references_match"),true);
            if (bLiveSetupContinuity) Payload->SetBoolField(TEXT("live_turn_setup_continuity_witness"),true);
        }
    }
    if (!bRulerCommand)
    {
        const auto* Source=FindUnit(Before,Action.SourceUnitId);
        if (Source->IdentityId.IsValid() && Source->SkillSet.CurrentForm.IsValid())
        {
            Payload->SetStringField(TEXT("source_identity_id"),Source->IdentityId.ToString());
            Payload->SetStringField(TEXT("source_version_id"),Source->SkillSet.CurrentForm.ToString());
        }
    }
    Payload->SetStringField(TEXT("skill_id"), Action.SkillId.ToString());
    if (bRulerCommand)
    {
        auto Clock=MakeShared<FJsonObject>();
        Clock->SetStringField(TEXT("ordinary_turn_exact"),LexToString(After.ResolvedOrdinaryTurns));
        Clock->SetStringField(TEXT("uses_exact"),LexToString(After.RulerCommandUses.FindRef(Action.SkillId)));
        Clock->SetStringField(TEXT("ready_at_exact"),LexToString(After.RulerCommandReadyAt.FindRef(Action.SkillId)));
        Payload->SetObjectField(TEXT("ruler_command_clock"),Clock);
    }
    Payload->SetStringField(TEXT("action_delay"), LexToString(Action.ActionDelay));
    Payload->SetNumberField(TEXT("interrupt_priority"),
        static_cast<double>(Action.InterruptPriority));
    Payload->SetStringField(TEXT("resolution_json"), Action.ResolutionJson);
    Payload->SetNumberField(TEXT("action_value_before"),
        static_cast<double>(Before.CurrentActionValue));
    Payload->SetNumberField(TEXT("action_value_after"),
        static_cast<double>(After.CurrentActionValue));
    // Preserve the legacy numeric display fields while retaining every int64 digit.
    Payload->SetStringField(TEXT("action_value_before_exact"), LexToString(Before.CurrentActionValue));
    Payload->SetStringField(TEXT("action_value_after_exact"), LexToString(After.CurrentActionValue));

    TArray<TSharedPtr<FJsonValue>> Targets;
    for (const FOGEntityId& TargetId : Action.TargetUnitIds)
    {
        if (!TargetId.IsValid() || !FindUnit(Before, TargetId) ||
            !FindUnit(After, TargetId))
        {
            OutError = TEXT("Canonical combat action target is absent from the battle snapshots.");
            return false;
        }
        Targets.Add(MakeShared<FJsonValueString>(TargetId.ToString()));
    }
    Payload->SetArrayField(TEXT("target_unit_ids"), MoveTemp(Targets));

    TArray<TSharedPtr<FJsonValue>> UnitDeltas;
    TArray<FOGEntityId> AffectedUnits;
    for (const FOGCombatUnitState& BeforeUnit : Before.Units)
    {
        const FOGCombatUnitState* AfterUnit = FindUnit(After, BeforeUnit.UnitEntityId);
        if (AfterUnit)
        {
            if (AddUnitDelta(BeforeUnit, *AfterUnit, UnitDeltas))
                AffectedUnits.AddUnique(AfterUnit->UnitEntityId);
        }
    }
    Payload->SetArrayField(TEXT("unit_deltas"), MoveTemp(UnitDeltas));

    TArray<FOGEntityId> ReactionSubjects;
    if (!AddNativeReactions(Before,After,Reactions,Payload,ReactionSubjects,OutError)) return false;
    FString PayloadJson;
    const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&PayloadJson);
    if (!FJsonSerializer::Serialize(Payload, Writer))
    {
        OutError = TEXT("Failed to serialize canonical combat action event.");
        return false;
    }

    OutEvent.EventId = FOGEntityId::NewId();
    OutEvent.EventType = FName(bRulerCommand ? TEXT("combat.ruler_command") : TEXT("combat.turn_action_resolved"));
    OutEvent.WorldTick = WorldTick;
    OutEvent.PrimaryEntity = OwningRulerId;
    OutEvent.RelatedEntities.Add(Before.BattleId);
    OutEvent.RelatedEntities.AddUnique(Action.SourceUnitId);
    for (const FOGEntityId& TargetId : Action.TargetUnitIds)
    {
        OutEvent.RelatedEntities.AddUnique(TargetId);
    }
    // Secondary field/passive/reaction/succession effects also supply factual
    // subject evidence to quests and systemic interactions, beyond selected targets.
    for (const FOGEntityId& UnitId : AffectedUnits) OutEvent.RelatedEntities.AddUnique(UnitId);
    for (const auto& Id:ReactionSubjects) OutEvent.RelatedEntities.AddUnique(Id);
    OutEvent.PayloadJson = MoveTemp(PayloadJson);
    OutEvent.bChronicleEligible = true;
    return true;
}

}

bool FOGCombatActionJournal::DeclaresCombatRoot(FName EventType)
{
    return EventType==TEXT("combat.turn_action_resolved") || EventType==TEXT("combat.ruler_command") ||
        EventType==TEXT("combat.world_cast_started");
}

bool FOGCombatActionJournal::IsEncounterReceipt(FName EventType)
{
    return DeclaresCombatRoot(EventType) || EventType==TEXT("combat.encounter_started") || EventType==TEXT("combat.native_fields_observed") ||
        EventType==TEXT("combat.earned_kits_admitted") ||
        EventType==TEXT("combat.world_projectile_launched") || EventType==TEXT("combat.world_projectile_contact") || EventType==TEXT("combat.world_projectile_retired") ||
        EventType==TEXT("combat.world_mode_changed") || EventType==TEXT("combat.world_impact_resolved") ||
        EventType==TEXT("combat.world_cast_cancelled") || (EventType==TEXT("combat.world_clock_advanced") || EventType==TEXT("combat.world_party_configured") || EventType==TEXT("combat.world_party_switched") || EventType==TEXT("combat.world_withdrawal_changed"));
}

FString FOGCombatActionJournal::TerminalRewardRosterProof(const FOGTurnBattleState& State)
{
    const auto Append=[](FString& Out,const FString& Value)
    { Out+=LexToString(Value.Len())+TEXT(":")+Value; };
    TArray<FString> Units;
    for (const auto& Unit:State.Units)
    {
        FString Row;
        for (const auto& Value:{Unit.UnitEntityId.ToString(),Unit.IdentityId.ToString(),
            Unit.SkillSet.CurrentForm.ToString(),LexToString(Unit.TeamIndex),
            LexToString(static_cast<int32>(Unit.Presence)),LexToString(static_cast<int32>(Unit.IsAlive()))})
            Append(Row,Value);
        Units.Add(MoveTemp(Row));
    }
    Units.Sort();
    FString Encoded=TEXT("combat.terminal_reward_roster.v1");
    Append(Encoded,LexToString(static_cast<int32>(State.ExecutionMode)));
    Append(Encoded,LexToString(Units.Num()));
    for (const auto& Row:Units) Append(Encoded,Row);
    return Encoded;
}

bool FOGCombatActionJournal::BuildResolvedActionEvent(const FOGTurnBattleState& Before,const FOGTurnBattleState& After,
    const FOGResolvedCombatAction& Action, const TArray<FOGNativeReactionRecord>& Reactions,
    const FOGEntityId& Ruler, int64 Tick, FOGWorldEvent& Out, FString& Error,EOGTurnCommandProvenance Provenance,
    const FOGEntityId& PreviousReceipt,bool bOpeningSetupReferencesMatch,bool bLiveSetupContinuity)
{
    return BuildNativeTurnEvent(Before, After, Action, Reactions, Ruler, Tick, Out, Error, false,Provenance,
        PreviousReceipt,bOpeningSetupReferencesMatch,bLiveSetupContinuity);
}

bool FOGCombatActionJournal::BuildRulerCommandEvent(const FOGTurnBattleState& Before, const FOGTurnBattleState& After,
    const FOGResolvedCombatAction& Action, const TArray<FOGNativeReactionRecord>& Reactions,
    const FOGEntityId& Ruler, int64 Tick, FOGWorldEvent& Out, FString& Error)
{
    return BuildNativeTurnEvent(Before, After, Action, Reactions, Ruler, Tick, Out, Error, true);
}

FOGEntityId FOGCombatActionJournal::EncounterOpeningReceiptId(const FOGEntityId& Battle)
{
    FGuid Id;
    FGuid::ParseExact(FMD5::HashAnsiString(*(TEXT("combat.encounter_started|")+Battle.ToString())),EGuidFormats::Digits,Id);
    return FOGEntityId(Id);
}

FOGEntityId FOGCombatActionJournal::EncounterRecoveryRecordId(const FOGEntityId& Ruler)
{
    FGuid Id;
    FGuid::ParseExact(FMD5::HashAnsiString(*(TEXT("native.encounter.recovery.v1|")+Ruler.ToString())),EGuidFormats::Digits,Id);
    return FOGEntityId(Id);
}

TSharedPtr<FJsonObject> FOGCombatActionJournal::CaptureTurnOpeningSetupReferences(IOGWorldStore& Store,
    const FOGTurnBattleState& State,const FOGEntityId& Ruler,const FOGPlayerTurnTactics& Tactics,
    const FString& DefinitionPackageClosure,const FString& DefinitionSourceClosure)
{
    if (!Store.IsWriteTransactionActive() || State.ExecutionMode!=EOGCombatExecutionMode::Turn ||
        !State.EncounterDefinitionId.IsValid() || !Ruler.IsValid() ||
        DefinitionPackageClosure.IsEmpty() || DefinitionSourceClosure.IsEmpty()) return nullptr;

    FString Error;
    TOptional<int32> TeamIndex;
    TArray<const FOGCombatUnitState*> Owned;
    TMap<FOGEntityId,int32> ManifestationLevels;
    for (const auto& Unit:State.Units)
    {
        if (Unit.UnitEntityId!=Ruler)
        {
            FOGCharacterManifestationRecord Copy; bool bFound=false;
            if (!Store.TryReadCharacterManifestation(Unit.UnitEntityId,bFound,Copy,Error)) return nullptr;
            if (!bFound || Copy.OwningRulerId!=Ruler) continue;
            if (!Copy.IsLiveLifecycle() || Copy.IdentityId!=Unit.IdentityId ||
                Copy.ActiveVersionId!=Unit.SkillSet.CurrentForm) return nullptr;
            ManifestationLevels.Add(Unit.UnitEntityId,Copy.Level);
        }
        if (!Unit.IdentityId.IsValid() || !Unit.SkillSet.CurrentForm.IsValid() ||
            (TeamIndex.IsSet() && TeamIndex.GetValue()!=Unit.TeamIndex)) return nullptr;
        TeamIndex=Unit.TeamIndex;
        Owned.Add(&Unit);
    }
    if (Owned.IsEmpty()) return nullptr;
    Owned.Sort([](const auto& A,const auto& B){return A.UnitEntityId.ToString()<B.UnitEntityId.ToString();});
    TArray<FOGEntityId> TeamIds;
    TArray<TSharedPtr<FJsonValue>> Participants;
    auto SkillIds=[](const TArray<FOGContentId>& Skills)
    {
        TArray<TSharedPtr<FJsonValue>> Values;
        for (const auto& Skill:Skills) Values.Add(MakeShared<FJsonValueString>(Skill.ToString()));
        return Values;
    };
    for (const auto* Unit:Owned)
    {
        TeamIds.Add(Unit->UnitEntityId);
        auto Participant=MakeShared<FJsonObject>();
        Participant->SetStringField(TEXT("unit_id"),Unit->UnitEntityId.ToString());
        Participant->SetStringField(TEXT("identity_id"),Unit->IdentityId.ToString());
        Participant->SetStringField(TEXT("version_id"),Unit->SkillSet.CurrentForm.ToString());
        if (const auto* Level=ManifestationLevels.Find(Unit->UnitEntityId))
            Participant->SetNumberField(TEXT("manifestation_level"),*Level);
        Participant->SetStringField(TEXT("effective_rank_id"),Unit->RankProjection.RankId.ToString());
        Participant->SetNumberField(TEXT("effective_rank_level"),Unit->RankProjection.Level);
        Participant->SetBoolField(TEXT("using_effective_rank_override"),Unit->RankProjection.bUsingEffectiveOverride);
        Participant->SetArrayField(TEXT("active_skills"),SkillIds(Unit->SkillSet.ActiveSkills));
        Participant->SetArrayField(TEXT("passive_skills"),SkillIds(Unit->SkillSet.PassiveSkills));
        Participant->SetArrayField(TEXT("ultimate_skills"),SkillIds(Unit->SkillSet.GetUltimateSkills()));
        TArray<FOGEquipmentBindingRecord> Bindings;
        if (!Store.ListEquipmentBindings(Unit->UnitEntityId,Bindings,Error)) return nullptr;
        Bindings.Sort([](const auto& A,const auto& B){return A.SlotId.ToString()<B.SlotId.ToString();});
        TArray<TSharedPtr<FJsonValue>> Equipment;
        for (const auto& Binding:Bindings)
        {
            FOGItemInstanceRecord Item; bool bFound=false;
            if (Binding.WearerEntityId!=Unit->UnitEntityId || !Binding.SlotId.IsValid() ||
                !Store.TryReadItemInstance(Binding.ItemId,bFound,Item,Error) || !bFound ||
                !Item.DefinitionId.IsValid() ||
                (Item.OwnerEntityId!=Ruler && Item.OwnerEntityId!=Unit->UnitEntityId)) return nullptr;
            auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("slot_id"),Binding.SlotId.ToString());
            Row->SetStringField(TEXT("item_id"),Binding.ItemId.ToString());
            Row->SetStringField(TEXT("definition_id"),Item.DefinitionId.ToString());
            Row->SetStringField(TEXT("rank_id"),Item.CurrentRankId.ToString());
            Row->SetStringField(TEXT("quality_id"),Item.QualityId.ToString());
            // These are exact existing equipment inputs, not combat stats
            // to restore. Keep persisted strings exact rather than round JSON numbers.
            Row->SetStringField(TEXT("wearer_binding_state"),Binding.StateJson);
            Row->SetStringField(TEXT("durability_state"),Item.DurabilityStateJson);
            Row->SetStringField(TEXT("evolution_state"),Item.EvolutionStateJson);
            TArray<FOGItemModifierRecord> Modifiers;
            if (!Store.ListItemModifiers(Item.ItemId,Modifiers,Error)) return nullptr;
            Modifiers.Sort([](const auto& A,const auto& B)
            { return A.Ordinal==B.Ordinal?A.ModifierId.ToString()<B.ModifierId.ToString():A.Ordinal<B.Ordinal; });
            TArray<TSharedPtr<FJsonValue>> ModifierProof;
            for (const auto& Modifier:Modifiers)
            {
                if (Modifier.ItemId!=Item.ItemId || !Modifier.ModifierId.IsValid() || Modifier.Ordinal<0) return nullptr;
                auto Entry=MakeShared<FJsonObject>();
                Entry->SetStringField(TEXT("modifier_id"),Modifier.ModifierId.ToString());
                Entry->SetNumberField(TEXT("ordinal"),Modifier.Ordinal);
                Entry->SetStringField(TEXT("state"),Modifier.StateJson);
                ModifierProof.Add(MakeShared<FJsonValueObject>(Entry));
            }
            Row->SetArrayField(TEXT("ordered_modifiers"),MoveTemp(ModifierProof));
            Equipment.Add(MakeShared<FJsonValueObject>(Row));
        }
        Participant->SetArrayField(TEXT("equipment"),MoveTemp(Equipment));
        Participants.Add(MakeShared<FJsonValueObject>(Participant));
    }
    auto Proof=MakeShared<FJsonObject>();
    Proof->SetStringField(TEXT("schema"),TEXT("noworld.turn_opening_setup_references.v2"));
    Proof->SetStringField(TEXT("encounter_definition_id"),State.EncounterDefinitionId.ToString());
    Proof->SetNumberField(TEXT("team_index"),TeamIndex.GetValue());
    Proof->SetArrayField(TEXT("owned_participants"),MoveTemp(Participants));
    Proof->SetObjectField(TEXT("effective_tactics"),Tactics.EncodeApplicableRules(TeamIds));
    Proof->SetStringField(TEXT("definition_package_closure"),DefinitionPackageClosure);
    Proof->SetStringField(TEXT("definition_source_closure"),DefinitionSourceClosure);
    return Proof;
}

namespace
{
bool SameSetupObjects(const FJsonObject& A,const FJsonObject& B);

bool SameSetupValues(const TSharedPtr<FJsonValue>& A,const TSharedPtr<FJsonValue>& B)
{
    if (!A.IsValid() || !B.IsValid() || A->Type!=B->Type) return false;
    switch (A->Type)
    {
        case EJson::String: return A->AsString().Equals(B->AsString(),ESearchCase::CaseSensitive);
        case EJson::Number: return A->AsNumber()==B->AsNumber();
        case EJson::Boolean: return A->AsBool()==B->AsBool();
        case EJson::Null: return true;
        case EJson::Object:
        {
            const auto& Left=A->AsObject(); const auto& Right=B->AsObject();
            return Left.IsValid() && Right.IsValid() && SameSetupObjects(*Left,*Right);
        }
        case EJson::Array:
        {
            const auto& Left=A->AsArray(); const auto& Right=B->AsArray();
            if (Left.Num()!=Right.Num()) return false;
            for (int32 Index=0;Index<Left.Num();++Index)
                if (!SameSetupValues(Left[Index],Right[Index])) return false;
            return true;
        }
        default: return false;
    }
}

bool SameSetupObjects(const FJsonObject& A,const FJsonObject& B)
{
    if (A.Values.Num()!=B.Values.Num()) return false;
    for (const auto& Pair:A.Values)
    {
        const TSharedPtr<FJsonValue>* Other=nullptr;
        for (const auto& Entry:B.Values)
            if (Pair.Key.Equals(Entry.Key,ESearchCase::CaseSensitive))
            { Other=&Entry.Value; break; }
        if (!Other || !SameSetupValues(Pair.Value,*Other)) return false;
    }
    return true;
}
}

bool FOGCombatActionJournal::MatchesSavedTurnOpeningSetupReferences(IOGWorldStore& Store,
    const FOGEntityId& Battle,const FOGEntityId& Ruler,int64 WorldTick,const TSharedPtr<FJsonObject>& Current)
{
    if (!Store.IsWriteTransactionActive() || !Battle.IsValid() || !Ruler.IsValid() || WorldTick<0 || !Current.IsValid())
        return false;
    const auto OpeningId=EncounterOpeningReceiptId(Battle);
    FOGWorldEvent Opening; bool bFound=false; FString Error;
    TSharedPtr<FJsonObject> Payload;
    FString ReceiptBattle;
    const TSharedPtr<FJsonObject>* Saved=nullptr;
    if (!Store.TryReadWorldEvent(OpeningId,bFound,Opening,Error) || !bFound ||
        Opening.EventId!=OpeningId || Opening.EventType!=TEXT("combat.encounter_started") ||
        Opening.PrimaryEntity!=Ruler || Opening.WorldTick<0 || Opening.WorldTick>WorldTick ||
        !Opening.RelatedEntities.Contains(Battle) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Opening.PayloadJson),Payload) || !Payload.IsValid() ||
        !Payload->TryGetStringField(TEXT("battle_id"),ReceiptBattle) || ReceiptBattle!=Battle.ToString() ||
        !Payload->TryGetObjectField(TEXT("opening_setup_references"),Saved) || !Saved || !Saved->IsValid())
        return false;
    return SameSetupObjects(**Saved,*Current);
}

namespace
{
const FJsonObject* MatchingSetupFormation(const FJsonObject& Opening,const FJsonObject& Setup)
{
    double Team=-1;
    const TArray<TSharedPtr<FJsonValue>>* Formation=nullptr;
    if (!Setup.TryGetNumberField(TEXT("team_index"),Team) || !FMath::IsFinite(Team) ||
        Team<0 || Team>MAX_int32 || Team!=FMath::TruncToDouble(Team) ||
        !Opening.TryGetArrayField(TEXT("opening_formation"),Formation) || !Formation) return nullptr;
    const FJsonObject* Match=nullptr;
    for (const auto& Value:*Formation)
    {
        const TSharedPtr<FJsonObject>* Row=nullptr;
        double RowTeam=-1;
        if (!Value.IsValid() || !Value->TryGetObject(Row) || !Row || !Row->IsValid() ||
            !(*Row)->TryGetNumberField(TEXT("team_index"),RowTeam)) return nullptr;
        if (RowTeam!=Team) continue;
        if (Match) return nullptr;
        Match=Row->Get();
    }
    return Match;
}
}

bool FOGCombatActionJournal::PreviousManualTurnOpeningSetupMatches(IOGWorldStore& Store,
    const FOGWorldEvent& CurrentOpening,const FOGWorldEvent& PreviousVictory,const FOGEntityId& PreviousOpeningId,
    bool bRequireLiveContinuity)
{
    if (!Store.IsWriteTransactionActive() || CurrentOpening.EventType!=TEXT("combat.encounter_started") ||
        PreviousVictory.EventType!=TEXT("combat.victory_resolved") || !PreviousOpeningId.IsValid() ||
        CurrentOpening.EventId==PreviousOpeningId || PreviousVictory.PrimaryEntity!=CurrentOpening.PrimaryEntity ||
        PreviousVictory.WorldTick<0 || PreviousVictory.WorldTick>CurrentOpening.WorldTick ||
        !PreviousVictory.RelatedEntities.Contains(PreviousOpeningId)) return false;
    const auto Read=[](const FOGWorldEvent& Event,TSharedPtr<FJsonObject>& Payload)
    { return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) && Payload.IsValid(); };
    TSharedPtr<FJsonObject> Victory,Current,Prior,Terminal;
    FString PriorOpeningText,CompletionText,ExpectedEncounter,PreviousEncounter,Battle;
    FGuid CompletionGuid;
    if (!Read(PreviousVictory,Victory) || !Read(CurrentOpening,Current) ||
        !Current->TryGetStringField(TEXT("encounter_definition_id"),ExpectedEncounter) ||
        !FOGContentId(ExpectedEncounter).IsValid() ||
        !Victory->TryGetStringField(TEXT("encounter_definition_id"),PreviousEncounter) ||
        !PreviousEncounter.Equals(ExpectedEncounter,ESearchCase::CaseSensitive) ||
        !Victory->TryGetStringField(TEXT("battle_id"),Battle) ||
        !Victory->TryGetStringField(TEXT("opening_event_id"),PriorOpeningText) ||
        !PriorOpeningText.Equals(PreviousOpeningId.ToString(),ESearchCase::CaseSensitive) ||
        !Victory->TryGetStringField(TEXT("completion_event_id"),CompletionText) ||
        !FGuid::Parse(CompletionText,CompletionGuid) || !CompletionGuid.IsValid()) return false;
    const FOGEntityId CompletionId(CompletionGuid);
    if (!PreviousVictory.RelatedEntities.Contains(CompletionId)) return false;

    FOGWorldEvent PriorOpening,PriorCompletion;
    bool bFound=false; FString Error;
    if (!Store.TryReadWorldEvent(PreviousOpeningId,bFound,PriorOpening,Error) || !bFound ||
        PriorOpening.EventId!=PreviousOpeningId || PriorOpening.EventType!=TEXT("combat.encounter_started") ||
        PriorOpening.PrimaryEntity!=PreviousVictory.PrimaryEntity ||
        PriorOpening.WorldTick<0 || PriorOpening.WorldTick>PreviousVictory.WorldTick || !Read(PriorOpening,Prior))
        return false;
    if (!Store.TryReadWorldEvent(CompletionId,bFound,PriorCompletion,Error) || !bFound ||
        PriorCompletion.EventId!=CompletionId || PriorCompletion.EventType!=TEXT("combat.turn_action_resolved") ||
        PriorCompletion.PrimaryEntity!=PreviousVictory.PrimaryEntity ||
        PriorCompletion.WorldTick!=PreviousVictory.WorldTick || !Read(PriorCompletion,Terminal)) return false;

    FString TerminalBattle,TerminalOpening;
    bool bManual=false,bAllCommandsMatch=false;
    if (!Terminal->TryGetStringField(TEXT("battle_id"),TerminalBattle) ||
        !TerminalBattle.Equals(Battle,ESearchCase::CaseSensitive) ||
        !Terminal->TryGetStringField(TEXT("manual_turn_opening_receipt_id"),TerminalOpening) ||
        !TerminalOpening.Equals(PriorOpeningText,ESearchCase::CaseSensitive) ||
        !Terminal->HasTypedField<EJson::Boolean>(TEXT("manual_turn_participation_verified")) ||
        !Terminal->HasTypedField<EJson::Boolean>(TEXT("opening_setup_references_match_at_all_recorded_turn_commands")) ||
        !Terminal->TryGetBoolField(TEXT("manual_turn_participation_verified"),bManual) || !bManual ||
        !Terminal->TryGetBoolField(TEXT("opening_setup_references_match_at_all_recorded_turn_commands"),bAllCommandsMatch) ||
        !bAllCommandsMatch) return false;
    bool bContinuous=false;
    if (bRequireLiveContinuity &&
        (!Terminal->HasTypedField<EJson::Boolean>(TEXT("manual_turn_live_setup_continuity_verified")) ||
         !Terminal->TryGetBoolField(TEXT("manual_turn_live_setup_continuity_verified"),bContinuous) || !bContinuous))
        return false;

    const TSharedPtr<FJsonObject>* PriorSetup=nullptr;
    const TSharedPtr<FJsonObject>* CurrentSetup=nullptr;
    const auto* PriorCommands=Prior->Values.Find(TEXT("opening_ruler_command_slots"));
    const auto* CurrentCommands=Current->Values.Find(TEXT("opening_ruler_command_slots"));
    if (!Prior->TryGetObjectField(TEXT("opening_setup_references"),PriorSetup) || !PriorSetup || !PriorSetup->IsValid() ||
        !Current->TryGetObjectField(TEXT("opening_setup_references"),CurrentSetup) || !CurrentSetup || !CurrentSetup->IsValid() ||
        !SameSetupObjects(**PriorSetup,**CurrentSetup) || !PriorCommands || !PriorCommands->IsValid() ||
        (*PriorCommands)->Type!=EJson::Array || !CurrentCommands || !SameSetupValues(*PriorCommands,*CurrentCommands))
        return false;
    const auto* PriorFormation=MatchingSetupFormation(*Prior,**PriorSetup);
    const auto* CurrentFormation=MatchingSetupFormation(*Current,**CurrentSetup);
    if (!PriorFormation || !CurrentFormation || !SameSetupObjects(*PriorFormation,*CurrentFormation))
        return false;

    // A summary of a manual input chain is not a substitute for its retained
    // causal receipts. Bind the positive outcome to the actual owned setup
    // and its single surviving team, then rederive the manual evidence on a
    // detached copy. Failure withholds optional setup evidence only.
    double SetupTeam=-1,WinningTeam=-1;
    const TArray<TSharedPtr<FJsonValue>>* LivingTeams=nullptr;
    if (!(*PriorSetup)->HasTypedField<EJson::Number>(TEXT("team_index")) ||
        !(*PriorSetup)->TryGetNumberField(TEXT("team_index"),SetupTeam) ||
        !Victory->HasTypedField<EJson::Number>(TEXT("winning_team_index")) ||
        !Victory->TryGetNumberField(TEXT("winning_team_index"),WinningTeam) ||
        SetupTeam!=WinningTeam ||
        !Terminal->TryGetArrayField(TEXT("living_team_indices_after"),LivingTeams) || !LivingTeams ||
        LivingTeams->Num()!=1 || !(*LivingTeams)[0].IsValid() ||
        (*LivingTeams)[0]->Type!=EJson::Number || (*LivingTeams)[0]->AsNumber()!=WinningTeam)
        return false;

    Terminal->RemoveField(TEXT("manual_turn_participation_verified"));
    Terminal->RemoveField(TEXT("opening_setup_references_match_at_all_recorded_turn_commands"));
    Terminal->RemoveField(TEXT("manual_turn_live_setup_continuity_verified"));
    Terminal->RemoveField(TEXT("manual_turn_opening_receipt_id"));
    FOGWorldEvent Rechecked=PriorCompletion;
    if (!FJsonSerializer::Serialize(Terminal.ToSharedRef(),TJsonWriterFactory<>::Create(&Rechecked.PayloadJson)))
        return false;
    AnnotateManualTurnParticipation(Store,Rechecked);
    TSharedPtr<FJsonObject> RecheckedPayload;
    FString RecheckedOpening;
    bool bRecheckedManual=false,bRecheckedSetup=false,bRecheckedContinuity=false;
    if (!Read(Rechecked,RecheckedPayload) ||
        !RecheckedPayload->HasTypedField<EJson::Boolean>(TEXT("manual_turn_participation_verified")) ||
        !RecheckedPayload->TryGetBoolField(TEXT("manual_turn_participation_verified"),bRecheckedManual) || !bRecheckedManual ||
        !RecheckedPayload->HasTypedField<EJson::Boolean>(TEXT("opening_setup_references_match_at_all_recorded_turn_commands")) ||
        !RecheckedPayload->TryGetBoolField(TEXT("opening_setup_references_match_at_all_recorded_turn_commands"),bRecheckedSetup) || !bRecheckedSetup ||
        !RecheckedPayload->TryGetStringField(TEXT("manual_turn_opening_receipt_id"),RecheckedOpening) ||
        !RecheckedOpening.Equals(PriorOpeningText,ESearchCase::CaseSensitive))
        return false;
    return !bRequireLiveContinuity ||
        (RecheckedPayload->HasTypedField<EJson::Boolean>(TEXT("manual_turn_live_setup_continuity_verified")) &&
         RecheckedPayload->TryGetBoolField(TEXT("manual_turn_live_setup_continuity_verified"),bRecheckedContinuity) &&
         bRecheckedContinuity);
}

bool FOGCombatActionJournal::BuildEncounterStartedEvent(const FOGTurnBattleState& Before,const FOGTurnBattleState& After,
    const TArray<FOGNativeReactionRecord>& Reactions,const FOGEntityId& Ruler,int64 Tick,FOGWorldEvent& Out,FString& Error,
    const TSharedPtr<FJsonObject>& SetupReferences)
{
    Out=FOGWorldEvent(); Error.Reset();
    if (!Before.BattleId.IsValid() || Before.BattleId!=After.BattleId || !Ruler.IsValid() || Tick<0 ||
        Before.Units.IsEmpty() || Before.Units.Num()!=After.Units.Num())
    { Error=TEXT("Native encounter opening has incomplete canonical identity."); return false; }
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("battle_id"),After.BattleId.ToString());
    AddOutcomeState(After,Payload);
    TArray<TSharedPtr<FJsonValue>> Units; TArray<FOGEntityId> Related; TSet<FOGEntityId> Seen;
    for (const auto& Unit:After.Units)
    {
        const auto* Original=FindUnit(Before,Unit.UnitEntityId);
        if (!Original || !Unit.UnitEntityId.IsValid() || Seen.Contains(Unit.UnitEntityId))
        { Error=TEXT("Native opening changed participant identities."); return false; }
        Seen.Add(Unit.UnitEntityId); Related.Add(Unit.UnitEntityId);
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("unit_id"),Unit.UnitEntityId.ToString());
        Row->SetStringField(TEXT("identity_id"),Unit.IdentityId.ToString());
        Row->SetStringField(TEXT("version_id"),Unit.SkillSet.CurrentForm.ToString());
        Row->SetStringField(TEXT("hp_before"),Original->CurrentHp.ToDebugString());
        Row->SetStringField(TEXT("hp_after"),Unit.CurrentHp.ToDebugString());
        Row->SetStringField(TEXT("hp_exact_before"),Original->CurrentHp.ToExactString());
        Row->SetStringField(TEXT("hp_exact_after"),Unit.CurrentHp.ToExactString());
        Row->SetStringField(TEXT("max_hp_before"),Original->Stats.MaxHp.ToDebugString());
        Row->SetStringField(TEXT("max_hp_after"),Unit.Stats.MaxHp.ToDebugString());
        Row->SetStringField(TEXT("max_hp_exact_before"),Original->Stats.MaxHp.ToExactString());
        Row->SetStringField(TEXT("max_hp_exact_after"),Unit.Stats.MaxHp.ToExactString());
        Row->SetStringField(TEXT("version_before"),Original->SkillSet.CurrentForm.ToString());
        Row->SetStringField(TEXT("version_after"),Unit.SkillSet.CurrentForm.ToString());
        Row->SetStringField(TEXT("next_action_exact"),LexToString(Unit.NextActionValue));
        TArray<TSharedPtr<FJsonValue>> Resources;
        for (const auto& Value:Unit.BattleResources)
        {
            auto Resource=MakeShared<FJsonObject>(); Resource->SetStringField(TEXT("resource_id"),Value.ResourceId.ToString());
            Resource->SetStringField(TEXT("value_exact"),LexToString(Value.Value));
            Resource->SetStringField(TEXT("maximum_exact"),LexToString(Value.Maximum));
            Resources.Add(MakeShared<FJsonValueObject>(Resource));
        }
        Row->SetArrayField(TEXT("battle_resources"),MoveTemp(Resources)); Units.Add(MakeShared<FJsonValueObject>(Row));
    }
    Payload->SetArrayField(TEXT("opening_units"),MoveTemp(Units));
    // Opening reactions can change live placement. Provenance for the setup
    // must use the admitted pre-reaction formation, not that resulting state.
    if (Before.EncounterDefinitionId.IsValid())
        Payload->SetStringField(TEXT("encounter_definition_id"),Before.EncounterDefinitionId.ToString());
    TArray<TSharedPtr<FJsonValue>> Formation;
    for (const auto& Team:Before.Teams)
    {
        auto TeamRow=MakeShared<FJsonObject>();
        TeamRow->SetNumberField(TEXT("team_index"),Team.TeamIndex);
        if (Team.LeaderUnitId.IsValid())
            TeamRow->SetStringField(TEXT("leader_unit_id"),Team.LeaderUnitId.ToString());
        TArray<TSharedPtr<FJsonValue>> Lanes;
        for (const auto& Lane:Team.Lanes)
        {
            auto LaneRow=MakeShared<FJsonObject>();
            LaneRow->SetNumberField(TEXT("lane_index"),Lane.LaneIndex);
            TArray<TSharedPtr<FJsonValue>> OrderedUnits;
            for (const auto& UnitId:Lane.OrderedUnitIds)
                OrderedUnits.Add(MakeShared<FJsonValueString>(UnitId.ToString()));
            LaneRow->SetArrayField(TEXT("ordered_unit_ids"),MoveTemp(OrderedUnits));
            Lanes.Add(MakeShared<FJsonValueObject>(LaneRow));
        }
        TeamRow->SetArrayField(TEXT("lanes"),MoveTemp(Lanes));
        Formation.Add(MakeShared<FJsonValueObject>(TeamRow));
    }
    Payload->SetArrayField(TEXT("opening_formation"),MoveTemp(Formation));
    if (SetupReferences.IsValid())
        Payload->SetObjectField(TEXT("opening_setup_references"),SetupReferences);
    if (Before.ExecutionMode==EOGCombatExecutionMode::Turn && After.ExecutionMode==EOGCombatExecutionMode::Turn)
        Payload->SetStringField(TEXT("opening_ordinary_turns_exact"),LexToString(Before.ResolvedOrdinaryTurns));
    TArray<TSharedPtr<FJsonValue>> CommandSlots;
    for (const auto& Slot:Before.RulerCommandSlots)
        CommandSlots.Add(MakeShared<FJsonValueString>(Slot.ToString()));
    Payload->SetArrayField(TEXT("opening_ruler_command_slots"),MoveTemp(CommandSlots));
    if (!AddNativeReactions(Before,After,Reactions,Payload,Related,Error)) return false;
    if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Out.PayloadJson)))
    { Error=TEXT("Cannot serialize native encounter opening."); return false; }
    Out.EventId=EncounterOpeningReceiptId(Before.BattleId); Out.EventType=TEXT("combat.encounter_started"); Out.WorldTick=Tick;
    Out.PrimaryEntity=Ruler; Out.RelatedEntities=MoveTemp(Related); Out.RelatedEntities.AddUnique(Before.BattleId);
    Out.bChronicleEligible=true; return true;
}

bool FOGCombatActionJournal::BuildWorldRuntimeEvent(const FOGTurnBattleState& Before,const FOGTurnBattleState& After,
    const TArray<FOGNativeReactionRecord>& Reactions,const FOGEntityId& Ruler,int64 Tick,FName Operation,
    const FOGResolvedCombatAction* Cause,int32 StepIndex,const TArray<FOGWorldAbilityCastView>& ActiveCasts,
    FOGWorldEvent& Out,FString& Error,const FOGCombatPhaseTransitionWitness* PhaseWitness)
{
    Out=FOGWorldEvent(); Error.Reset();
    if (!Before.BattleId.IsValid() || Before.BattleId!=After.BattleId || !Ruler.IsValid() || Tick<0 ||
        (Operation!=TEXT("combat.world_mode_changed") && Operation!=TEXT("combat.world_cast_started") &&
         Operation!=TEXT("combat.world_impact_resolved") && Operation!=TEXT("combat.world_cast_cancelled") &&
         Operation!=TEXT("combat.world_clock_advanced") && Operation!=TEXT("combat.world_party_configured") &&
         Operation!=TEXT("combat.world_party_switched") && Operation!=TEXT("combat.world_withdrawal_changed") &&
         Operation!=TEXT("combat.world_projectile_launched") && Operation!=TEXT("combat.world_projectile_contact") &&
         Operation!=TEXT("combat.world_projectile_retired") &&
         Operation!=TEXT("combat.native_fields_observed") && Operation!=TEXT("combat.earned_kits_admitted")))
    { Error=TEXT("World combat receipt requires exact encounter, owner, clock and operation."); return false; }
    if ((Operation==TEXT("combat.native_fields_observed") || Operation==TEXT("combat.earned_kits_admitted")) &&
        (Cause || StepIndex!=INDEX_NONE || Before.ExecutionMode!=After.ExecutionMode ||
         Before.WorldElapsedMilliseconds!=After.WorldElapsedMilliseconds))
    { Error=TEXT("A field observation or earned-kit admission cannot invent an action, contact, mode change or elapsed combat time."); return false; }
    const bool Projectile=Operation==TEXT("combat.world_projectile_launched") || Operation==TEXT("combat.world_projectile_contact") ||
        Operation==TEXT("combat.world_projectile_retired");
    if (Projectile && (!Cause || StepIndex<0 || Before.ExecutionMode!=After.ExecutionMode ||
        Before.WorldElapsedMilliseconds!=After.WorldElapsedMilliseconds ||
        (Operation!=TEXT("combat.world_projectile_retired") && Before.ExecutionMode!=EOGCombatExecutionMode::World)))
    { Error=TEXT("A projectile receipt needs its original accepted action and step without inventing a phase or elapsed time."); return false; }
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("battle_id"),After.BattleId.ToString());
    Payload->SetNumberField(TEXT("mode_before"),static_cast<uint8>(Before.ExecutionMode));
    Payload->SetNumberField(TEXT("mode_after"),static_cast<uint8>(After.ExecutionMode));
    Payload->SetStringField(TEXT("world_milliseconds_before_exact"),LexToString(Before.WorldElapsedMilliseconds));
    Payload->SetStringField(TEXT("world_milliseconds_after_exact"),LexToString(After.WorldElapsedMilliseconds));
    AddOutcomeState(After,Payload); Payload->SetNumberField(TEXT("step_index"),StepIndex);
    TArray<FOGEntityId> Related; Related.Add(After.BattleId);
    if ((Operation==TEXT("combat.world_mode_changed"))!=bool(PhaseWitness))
    { Error=TEXT("Exactly a hybrid phase transition requires its accepted boss skill evidence."); return false; }
    if (PhaseWitness)
    {
        const auto& W=*PhaseWitness;
        if (Cause || !Before.EncounterDefinitionId.IsValid() || Before.EncounterDefinitionId!=After.EncounterDefinitionId ||
            Before.ExecutionMode==After.ExecutionMode || !W.EdgeId.IsValid() || !W.CompletedSkillId.IsValid() || !W.BossCompletedVersionId.IsValid() ||
            !FindUnit(Before,W.BossUnitId) || !FindUnit(After,W.BossUnitId) || W.PreviousPhaseStartSequence<0 ||
            W.BossCompletionSequence<W.PreviousPhaseStartSequence || W.BossCompletionSequence>=W.NextPhaseStartSequence)
        { Error=TEXT("Hybrid transition receipt contradicts its authored phase and boss completion."); return false; }
        auto Proof=MakeShared<FJsonObject>();
        Proof->SetStringField(TEXT("edge_id"),W.EdgeId.ToString());
        Proof->SetStringField(TEXT("boss_unit_id"),W.BossUnitId.ToString());
        Proof->SetStringField(TEXT("boss_skill_id"),W.CompletedSkillId.ToString());
        Proof->SetStringField(TEXT("boss_completed_version_id"),W.BossCompletedVersionId.ToString());
        Proof->SetStringField(TEXT("boss_completed_skill_sequence_exact"),LexToString(W.BossCompletionSequence));
        Proof->SetStringField(TEXT("previous_phase_start_sequence_exact"),LexToString(W.PreviousPhaseStartSequence));
        Proof->SetStringField(TEXT("next_phase_start_sequence_exact"),LexToString(W.NextPhaseStartSequence));
        if (W.bRequestedByNamedSkillCompletion)
        {
            if (!W.RequestReceiptId.IsValid() || W.RequestFirstSequence<W.PreviousPhaseStartSequence ||
                W.RequestFirstSequence>W.BossCompletionSequence)
            { Error=TEXT("Authored phase request lacks its accepted completion receipt."); return false; }
            Proof->SetBoolField(TEXT("requested_by_named_skill_completion"),true);
            Proof->SetStringField(TEXT("request_receipt_id"),W.RequestReceiptId.ToString());
            Proof->SetStringField(TEXT("request_first_sequence_exact"),LexToString(W.RequestFirstSequence));
        }
        Payload->SetObjectField(TEXT("phase_transition"),Proof);
        Related.AddUnique(W.BossUnitId);
    }
    if (Cause)
    {
        const auto* Source=FindUnit(Before,Cause->SourceUnitId);
        if (!Cause->ActionId.IsValid() || !Source || !Cause->SkillId.IsValid())
        { Error=TEXT("World action cause has no actual admitted source."); return false; }
        Payload->SetStringField(TEXT("action_id"),Cause->ActionId.ToString());
        Payload->SetStringField(TEXT("source_unit_id"),Cause->SourceUnitId.ToString());
        Payload->SetStringField(TEXT("skill_id"),Cause->SkillId.ToString()); Related.AddUnique(Cause->SourceUnitId);
        if (Operation==TEXT("combat.world_impact_resolved"))
        {
            Payload->SetStringField(TEXT("source_identity_id"),Source->IdentityId.ToString());
            Payload->SetStringField(TEXT("source_version_id"),Source->SkillSet.CurrentForm.ToString());
            Payload->SetStringField(TEXT("resolution_json"),Cause->ResolutionJson);
        }
        TArray<TSharedPtr<FJsonValue>> Targets;
        for (const auto& Id:Cause->TargetUnitIds)
        { if (!FindUnit(Before,Id)) { Error=TEXT("World receipt target was not admitted."); return false; } Targets.Add(MakeShared<FJsonValueString>(Id.ToString())); Related.AddUnique(Id); }
        Payload->SetArrayField(TEXT("target_unit_ids"),MoveTemp(Targets));
    }
    TArray<TSharedPtr<FJsonValue>> Deltas,Casts;
    for (const auto& Unit:After.Units)
    {
        const auto* Previous=FindUnit(Before,Unit.UnitEntityId);
        if (!Previous) { Error=TEXT("World action cannot invent a new combat participant."); return false; }
        if (AddUnitDelta(*Previous,Unit,Deltas)) Related.AddUnique(Unit.UnitEntityId);
    }
    Payload->SetArrayField(TEXT("unit_deltas"),MoveTemp(Deltas));
    if (!After.WorldPartyMembers.IsEmpty())
    {
        auto Party=MakeShared<FJsonObject>();
        Party->SetStringField(TEXT("ruler_id"),After.WorldPartyRulerId.ToString());
        Party->SetStringField(TEXT("controlled_before"),Before.WorldPartyControlledId.ToString());
        Party->SetStringField(TEXT("controlled_after"),After.WorldPartyControlledId.ToString());
        Party->SetBoolField(TEXT("protagonist_defeat_terminal"),After.bWorldPartyRulerDefeatTerminal);
        TArray<TSharedPtr<FJsonValue>> Members,Assists;
        for (const auto& Id:After.WorldPartyMembers)
        { Members.Add(MakeShared<FJsonValueString>(Id.ToString())); Related.AddUnique(Id); }
        TArray<FOGEntityId> AssistIds; After.WorldPartyAssistCasts.GetKeys(AssistIds);
        AssistIds.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
        for (const auto& Id:AssistIds)
        {
            auto Assist=MakeShared<FJsonObject>(); Assist->SetStringField(TEXT("member_id"),Id.ToString());
            Assist->SetStringField(TEXT("cast_id"),After.WorldPartyAssistCasts.FindChecked(Id).ToString());
            Assists.Add(MakeShared<FJsonValueObject>(Assist));
        }
        Party->SetArrayField(TEXT("members"),MoveTemp(Members)); Party->SetArrayField(TEXT("assists"),MoveTemp(Assists));
        Payload->SetObjectField(TEXT("world_party"),Party);
    }
    for (const auto& Cast:ActiveCasts)
    {
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("cast_id"),Cast.CastId.ToString());
        Row->SetStringField(TEXT("source_unit_id"),Cast.SourceUnitId.ToString()); Row->SetStringField(TEXT("skill_id"),Cast.SkillId.ToString());
        Row->SetStringField(TEXT("started_ms_exact"),LexToString(Cast.StartedAtMilliseconds));
        Row->SetStringField(TEXT("ends_ms_exact"),LexToString(Cast.EndsAtMilliseconds));
        Row->SetNumberField(TEXT("completed_steps"),Cast.CompletedSteps); Row->SetBoolField(TEXT("costs_paid"),Cast.bCostsPaid);
        Casts.Add(MakeShared<FJsonValueObject>(Row));
    }
    Payload->SetArrayField(TEXT("active_world_casts"),MoveTemp(Casts));
    TArray<TSharedPtr<FJsonValue>> Withdrawals;
    TArray<FOGEntityId> WithdrawalIds; After.WorldWithdrawalRequests.GetKeys(WithdrawalIds);
    WithdrawalIds.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Id:WithdrawalIds)
    {
        const auto& Request=After.WorldWithdrawalRequests.FindChecked(Id);
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("initiator_id"),Id.ToString());
        Row->SetStringField(TEXT("rule_id"),Request.Rule.RuleId.ToString());
        Row->SetStringField(TEXT("eligible_since_ms_exact"),LexToString(Request.EligibleSinceMilliseconds));
        TArray<TSharedPtr<FJsonValue>> Units;
        for (const auto& Unit:Request.WithdrawingUnits) Units.Add(MakeShared<FJsonValueString>(Unit.ToString()));
        Row->SetArrayField(TEXT("participants"),MoveTemp(Units)); Withdrawals.Add(MakeShared<FJsonValueObject>(Row));
    }
    Payload->SetArrayField(TEXT("pending_world_withdrawals"),MoveTemp(Withdrawals));
    if (!AddNativeReactions(Before,After,Reactions,Payload,Related,Error)) return false;
    Out.EventId=FOGEntityId::NewId(); Out.EventType=Operation; Out.PrimaryEntity=Ruler; Out.RelatedEntities=MoveTemp(Related);
    Out.WorldTick=Tick; Out.bChronicleEligible=After.Status==EOGTurnBattleStatus::Completed;
    Out.PayloadJson.Reset(); return FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Out.PayloadJson));
}

void FOGCombatActionJournal::AnnotateManualTurnParticipation(IOGWorldStore& Store,FOGWorldEvent& Terminal)
{
    // This optional positive evidence must not block victory when a legacy,
    // mixed or incompletely supported encounter cannot prove its full input.
    if (!Store.IsWriteTransactionActive() || Terminal.EventType != TEXT("combat.turn_action_resolved") ||
        !Terminal.EventId.IsValid() || !Terminal.PrimaryEntity.IsValid()) return;

    const auto ReadPayload=[](const FOGWorldEvent& Event,TSharedPtr<FJsonObject>& Payload)
    { return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) && Payload.IsValid(); };
    const auto ReadId=[](const FJsonObject& Payload,const TCHAR* Key,FOGEntityId& Id)
    {
        FString Text; FGuid Guid;
        if (!Payload.TryGetStringField(Key,Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid()) return false;
        Id=FOGEntityId(Guid); return true;
    };
    const auto ReadCount=[](const FJsonObject& Payload,const TCHAR* Key,int64& Count)
    {
        FString Text;
        return Payload.TryGetStringField(Key,Text) && LexTryParseString(Count,*Text) &&
            Count >= 0 && Text == LexToString(Count);
    };
    TSharedPtr<FJsonObject> TerminalPayload;
    FOGEntityId BattleId;
    FString Encounter;
    double TerminalStatus=-1;
    int64 ExpectedAfter=0;
    if (!ReadPayload(Terminal,TerminalPayload) || !ReadId(*TerminalPayload,TEXT("battle_id"),BattleId) ||
        !TerminalPayload->TryGetStringField(TEXT("encounter_definition_id"),Encounter) || !FOGContentId(Encounter).IsValid() ||
        !TerminalPayload->TryGetNumberField(TEXT("battle_status_after"),TerminalStatus) ||
        TerminalStatus != static_cast<uint8>(EOGTurnBattleStatus::Completed) ||
        !ReadCount(*TerminalPayload,TEXT("ordinary_turns_after_exact"),ExpectedAfter)) return;

    const FOGEntityId OpeningId=EncounterOpeningReceiptId(BattleId);
    FOGWorldEvent Current=Terminal;
    TSharedPtr<FJsonObject> Payload=TerminalPayload;
    TSet<FOGEntityId> Seen;
    bool bHasManualOrdinaryAction=false;
    bool bAllRecordedSetupReferencesMatch=true,bContinuousSetup=true;
    for (;;)
    {
        FOGEntityId ReceiptBattle;
        FString ReceiptEncounter;
        if (!Current.EventId.IsValid() || Seen.Contains(Current.EventId) || Current.WorldTick < 0 ||
            Current.PrimaryEntity != Terminal.PrimaryEntity || !Current.RelatedEntities.Contains(BattleId) ||
            !ReadId(*Payload,TEXT("battle_id"),ReceiptBattle) || ReceiptBattle != BattleId ||
            !Payload->TryGetStringField(TEXT("encounter_definition_id"),ReceiptEncounter) || ReceiptEncounter != Encounter)
            return;
        Seen.Add(Current.EventId);
        double ReceiptStatus=-1;
        if (Current.EventId != Terminal.EventId &&
            (!Payload->TryGetNumberField(TEXT("battle_status_after"),ReceiptStatus) ||
             ReceiptStatus != static_cast<uint8>(EOGTurnBattleStatus::Running))) return;
        if (Current.EventId == OpeningId)
        {
            int64 OpeningCount=-1;
            if (Current.EventType != TEXT("combat.encounter_started") || !bHasManualOrdinaryAction ||
                ExpectedAfter != 0 || !ReadCount(*Payload,TEXT("opening_ordinary_turns_exact"),OpeningCount) ||
                OpeningCount != 0) return;
            break;
        }
        FString Provenance;
        FOGEntityId PreviousId;
        int64 TurnOrdinal=-1, BeforeOrdinal=-1;
        if (Current.EventType != TEXT("combat.turn_action_resolved") ||
            !Payload->TryGetStringField(TEXT("command_provenance"),Provenance) ||
            (Provenance != TEXT("local_player_turn_contact") && Provenance != TEXT("non_player_turn")) ||
            !ReadId(*Payload,TEXT("previous_turn_receipt_id"),PreviousId) ||
            !ReadCount(*Payload,TEXT("ordinary_turns_before_exact"),BeforeOrdinal) ||
            !ReadCount(*Payload,TEXT("ordinary_turns_after_exact"),TurnOrdinal) ||
            TurnOrdinal != ExpectedAfter || BeforeOrdinal > TurnOrdinal || TurnOrdinal - BeforeOrdinal > 1)
            return;
        bHasManualOrdinaryAction |= Provenance == TEXT("local_player_turn_contact") && TurnOrdinal > BeforeOrdinal;
        bool bMatches=false;
        bAllRecordedSetupReferencesMatch &=
            Payload->HasTypedField<EJson::Boolean>(TEXT("opening_setup_references_match")) &&
            Payload->TryGetBoolField(TEXT("opening_setup_references_match"),bMatches) && bMatches;
        bool bContinuous=false;
        bContinuousSetup &= Payload->HasTypedField<EJson::Boolean>(TEXT("live_turn_setup_continuity_witness")) &&
            Payload->TryGetBoolField(TEXT("live_turn_setup_continuity_witness"),bContinuous) && bContinuous;
        ExpectedAfter=BeforeOrdinal;

        FString ReadError; bool bFound=false; FOGWorldEvent Previous;
        TSharedPtr<FJsonObject> PreviousPayload;
        if (!Store.TryReadWorldEvent(PreviousId,bFound,Previous,ReadError) || !bFound ||
            Previous.EventId != PreviousId || Previous.WorldTick > Current.WorldTick ||
            !ReadPayload(Previous,PreviousPayload)) return;
        Current=MoveTemp(Previous);
        Payload=MoveTemp(PreviousPayload);
    }

    TerminalPayload->SetBoolField(TEXT("manual_turn_participation_verified"),true);
    if (bAllRecordedSetupReferencesMatch)
        TerminalPayload->SetBoolField(TEXT("opening_setup_references_match_at_all_recorded_turn_commands"),true);
    if (bAllRecordedSetupReferencesMatch && bContinuousSetup)
        TerminalPayload->SetBoolField(TEXT("manual_turn_live_setup_continuity_verified"),true);
    TerminalPayload->SetStringField(TEXT("manual_turn_opening_receipt_id"),OpeningId.ToString());
    FString VerifiedJson;
    if (FJsonSerializer::Serialize(TerminalPayload.ToSharedRef(),TJsonWriterFactory<>::Create(&VerifiedJson)))
        Terminal.PayloadJson=MoveTemp(VerifiedJson);
}
