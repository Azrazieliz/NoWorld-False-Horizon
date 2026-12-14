#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGCombatActionJournal.h"
#include "../Combat/OGCombatPersonalExperience.h"
#include "Combat/OGCanonicalCombatOperations.h"
#include "Persistence/OGWorldStore.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "World/OGDomainPowerExecution.h"

FOGCombatCanonicalOperationExecutor UOGGameCoreSubsystem::MakeCanonicalCombatOperationExecutor()
{
    const TWeakObjectPtr<UOGGameCoreSubsystem> Owner(this);
    const IOGWorldStore* Expected=WorldStore.Get();
    return [Owner,Expected](const FOGEntityId& BattleId,const FOGResolvedCombatAction& Action,
        const FOGCombatUnitState& Source,FOGCombatUnitState& Target,const FOGNativeAbilityEffectOperation& Op,
        int32 Index,FOGEntityId& Receipt,FString& Error)
    {
        Receipt=FOGEntityId();
        auto* Core=Owner.Get(); auto* Store=Core?Core->GetWorldStore():nullptr;
        if (!IsInGameThread() || !Core || !Core->IsCoreReady() || !Store || Store!=Expected ||
            !Core->bSubmittingNativeAction || !Core->bEvaluatingCanonicalCombatTransaction ||
            !Store->IsWriteTransactionActive())
        { Error=TEXT("Canonical operation is outside its owning action transaction."); return false; }
        return FOGCanonicalCombatOperations::ExecuteOwned(*Store,BattleId,Action,Source,Target,Op,Index,
            Core->GetCanonicalWorldTick(),Receipt,Error);
    };
}
bool UOGGameCoreSubsystem::AttachCanonicalCombatEvidence(const FOGTurnBattle& Candidate,int64 FirstSequence,
    FOGWorldEvent& Event,FString& Error) const
{
    if (!WorldStore || !WorldStore->IsWriteTransactionActive() || FirstSequence<0 ||
        FirstSequence>Candidate.GetLog().GetNextSequence())
    { Error=TEXT("Cannot attach combat evidence outside the owning action transaction."); return false; }
    TSet<FOGEntityId> Seen,SeenTerminals; TArray<TSharedPtr<FJsonValue>> Receipts,Applications,Terminals,ClockTransitions,EffectClockTransitions;
    for (const auto& Log:Candidate.GetLog().GetEvents())
    {
        if (Log.Sequence<FirstSequence) continue;
        if (Log.Type==EOGCombatLogEventType::EffectClockConverted)
        {
            TSharedPtr<FJsonObject> Clock; FString Schema;
            if (!Log.SourceUnitId.IsValid() || !Log.TargetUnitId.IsValid() || !Log.SkillId.IsValid() ||
                !Log.AcceptedSkillVersionId.IsValid() ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Log.PayloadJson),Clock) || !Clock ||
                !Clock->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.native_effect_clock.v1"))
            { Error=TEXT("Accepted effect clock transition has no actual original ownership witness."); return false; }
            Clock->SetStringField(TEXT("sequence_exact"),LexToString(Log.Sequence));
            Clock->SetStringField(TEXT("source_id"),Log.SourceUnitId.ToString());
            Clock->SetStringField(TEXT("holder_id"),Log.TargetUnitId.ToString());
            Clock->SetStringField(TEXT("skill_id"),Log.SkillId.ToString());
            Clock->SetStringField(TEXT("accepted_version_id"),Log.AcceptedSkillVersionId.ToString());
            EffectClockTransitions.Add(MakeShared<FJsonValueObject>(Clock));
            continue;
        }
        if (Log.Type==EOGCombatLogEventType::CooldownClockArmed || Log.Type==EOGCombatLogEventType::CooldownClockConverted)
        {
            TSharedPtr<FJsonObject> Clock; FString Schema;
            if (!Log.SourceUnitId.IsValid() || !Log.SkillId.IsValid() || !Log.AcceptedSkillVersionId.IsValid() ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Log.PayloadJson),Clock) || !Clock ||
                !Clock->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.native_cooldown_clock.v1"))
            { Error=TEXT("Accepted cooldown transition has no exact original source witness."); return false; }
            Clock->SetStringField(TEXT("sequence_exact"),LexToString(Log.Sequence));
            Clock->SetStringField(TEXT("source_id"),Log.SourceUnitId.ToString());
            Clock->SetStringField(TEXT("skill_id"),Log.SkillId.ToString());
            Clock->SetStringField(TEXT("accepted_version_id"),Log.AcceptedSkillVersionId.ToString());
            Clock->SetBoolField(TEXT("converted"),Log.Type==EOGCombatLogEventType::CooldownClockConverted);
            ClockTransitions.Add(MakeShared<FJsonValueObject>(Clock));
            continue;
        }
        if (Log.Type==EOGCombatLogEventType::ActionResolved && !Log.bInterrupt &&
            (Event.EventType.ToString().StartsWith(TEXT("combat.world_")) || Event.EventType==TEXT("combat.native_fields_observed") ||
             Event.EventType==TEXT("combat.earned_kits_admitted")))
        {
            TSharedPtr<FJsonObject> Terminal;
            if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Log.PayloadJson),Terminal) && Terminal &&
                Terminal->HasField(TEXT("world_terminal_cast_id")))
            {
                FString Text; FGuid Guid;
                bool Completed=false,Cancelled=false;
                Terminal->TryGetBoolField(TEXT("world_action_complete"),Completed);
                Terminal->TryGetBoolField(TEXT("world_cast_cancelled"),Cancelled);
                if (Completed==Cancelled || !Log.SourceUnitId.IsValid() || !Log.SkillId.IsValid() ||
                    !Terminal->TryGetStringField(TEXT("world_terminal_cast_id"),Text) ||
                    !FGuid::Parse(Text,Guid) || !Guid.IsValid())
                { Error=TEXT("Accepted World cast terminal is missing exact causality."); return false; }
                const FOGEntityId CastId(Guid);
                if (SeenTerminals.Contains(CastId))
                { Error=TEXT("One World cast cannot have two terminal outcomes."); return false; }
                SeenTerminals.Add(CastId);
                Terminal->SetStringField(TEXT("sequence_exact"),LexToString(Log.Sequence));
                Terminal->SetStringField(TEXT("source_id"),Log.SourceUnitId.ToString());
                Terminal->SetStringField(TEXT("skill_id"),Log.SkillId.ToString());
                Terminals.Add(MakeShared<FJsonValueObject>(Terminal));
                Event.RelatedEntities.AddUnique(Log.SourceUnitId);
            }
        }
        if (Log.Type==EOGCombatLogEventType::EffectApplied)
        {
            // New entries are taken from the accepted candidate only. Earlier
            // checkpoints can retain logs without these additive audit fields.
            TSharedPtr<FJsonObject> Application;
            FString ActionText; FGuid ActionId;
            if (!Log.SourceUnitId.IsValid() || !Log.TargetUnitId.IsValid() || !Log.SkillId.IsValid() ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Log.PayloadJson),Application) ||
                !Application || !Application->TryGetStringField(TEXT("application_action_id"),ActionText) ||
                !FGuid::Parse(ActionText,ActionId) || !ActionId.IsValid())
            { Error=TEXT("Accepted native effect application is missing causal evidence."); return false; }
            Application->SetStringField(TEXT("sequence_exact"),LexToString(Log.Sequence));
            Application->SetStringField(TEXT("source_id"),Log.SourceUnitId.ToString());
            Application->SetStringField(TEXT("target_id"),Log.TargetUnitId.ToString());
            Application->SetStringField(TEXT("skill_id"),Log.SkillId.ToString());
            Applications.Add(MakeShared<FJsonValueObject>(Application));
            continue;
        }
        if (Log.Type!=EOGCombatLogEventType::CanonicalOperationApplied) continue;
        FOGWorldEvent Child;
        if (!Log.CanonicalReceiptId.IsValid() || Seen.Contains(Log.CanonicalReceiptId))
        { Error=TEXT("Canonical operation receipt is missing or repeated."); return false; }
        if (!FOGCanonicalCombatOperations::ReadVerifiedReceipt(*WorldStore,Candidate.GetState().BattleId,Log,
            Event.WorldTick,Child,Error)) return false;
        if (Child.WorldTick!=Event.WorldTick)
        { Error=TEXT("Canonical operation receipt is outside its owning action tick."); return false; }
        Seen.Add(Log.CanonicalReceiptId);
        Receipts.Add(MakeShared<FJsonValueString>(Log.CanonicalReceiptId.ToString()));
        for (const auto& Related:Child.RelatedEntities)
            if (Related!=Candidate.GetState().BattleId) Event.RelatedEntities.AddUnique(Related);
    }
    TSharedPtr<FJsonObject> Payload;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) || !Payload)
    { Error=TEXT("Cannot extend the actual action receipt."); return false; }
    Payload->SetNumberField(TEXT("combat_receipt_chain_version"),1);
    TArray<FOGWorldProjectileView> ProjectileViews; Candidate.GetWorldProjectiles(ProjectileViews);
    TArray<TSharedPtr<FJsonValue>> ProjectileRows;
    const auto Coordinates=[](const FVector& Value)
    { return TArray<TSharedPtr<FJsonValue>>{MakeShared<FJsonValueNumber>(Value.X),
        MakeShared<FJsonValueNumber>(Value.Y),MakeShared<FJsonValueNumber>(Value.Z)}; };
    for (const auto& Projectile:ProjectileViews)
    {
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("projectile_id"),Projectile.ProjectileId.ToString());
        Row->SetStringField(TEXT("cast_id"),Projectile.CastId.ToString());
        Row->SetStringField(TEXT("source_unit_id"),Projectile.SourceUnitId.ToString());
        Row->SetStringField(TEXT("controlling_owner_id"),Projectile.GetControllingOwner().ToString());
        Row->SetStringField(TEXT("launch_payer_id"),Projectile.SourceUnitId.ToString());
        Row->SetStringField(TEXT("skill_id"),Projectile.SkillId.ToString());
        Row->SetStringField(TEXT("accepted_version_id"),Projectile.AcceptedVersion.ToString());
        Row->SetStringField(TEXT("accepted_native_ability_key"),Projectile.AcceptedAbilityKey);
        Row->SetNumberField(TEXT("step_index"),Projectile.StepIndex);
        Row->SetNumberField(TEXT("delivery_index"),Projectile.DeliveryIndex);
        Row->SetStringField(TEXT("launched_at_ms_exact"),LexToString(Projectile.LaunchedAtMilliseconds));
        Row->SetStringField(TEXT("expires_at_ms_exact"),LexToString(Projectile.ExpiresAtMilliseconds));
        Row->SetStringField(TEXT("launch_sequence_exact"),LexToString(Projectile.LaunchSequence));
        Row->SetArrayField(TEXT("launch_origin"),Coordinates(Projectile.LaunchOrigin));
        Row->SetArrayField(TEXT("launch_direction"),Coordinates(Projectile.LaunchDirection));
        ProjectileRows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Payload->SetArrayField(TEXT("active_world_projectiles"),MoveTemp(ProjectileRows));
    if (Event.EventType==TEXT("combat.encounter_started"))
    {
        if (Event.EventId!=FOGCombatActionJournal::EncounterOpeningReceiptId(Candidate.GetState().BattleId))
        { Error=TEXT("Combat receipt chain requires the exact canonical opening."); return false; }
    }
    else
    {
        if (!LastNativeBattleReceipt.IsValid() || LastNativeBattleReceipt==Event.EventId)
        { Error=TEXT("Combat receipt chain requires the actual previous committed receipt."); return false; }
        Payload->SetStringField(TEXT("previous_combat_receipt_id"),LastNativeBattleReceipt.ToString());
    }
    if (!Receipts.IsEmpty()) Payload->SetArrayField(TEXT("canonical_operation_receipts"),MoveTemp(Receipts));
    if (!Applications.IsEmpty()) Payload->SetArrayField(TEXT("native_effect_applications"),MoveTemp(Applications));
    if (!Terminals.IsEmpty()) Payload->SetArrayField(TEXT("world_cast_terminals"),MoveTemp(Terminals));
    if (!ClockTransitions.IsEmpty()) Payload->SetArrayField(TEXT("native_cooldown_clock_transitions"),MoveTemp(ClockTransitions));
    if (!EffectClockTransitions.IsEmpty()) Payload->SetArrayField(TEXT("native_effect_clock_transitions"),MoveTemp(EffectClockTransitions));
    if (!FOGCombatPersonalExperience::Seal(*WorldStore,Candidate,Event,*Payload,Error)) return false;
    FString Json;
    if (!FJsonSerializer::Serialize(Payload.ToSharedRef(),TJsonWriterFactory<>::Create(&Json)))
    { Error=TEXT("Cannot encode canonical combat evidence."); return false; }
    Event.PayloadJson=MoveTemp(Json);
    return FOGDomainPowerExecution::AttachCombatEvidence(Candidate,Event,Error);
}
