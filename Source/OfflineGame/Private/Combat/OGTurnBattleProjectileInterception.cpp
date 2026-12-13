#include "Combat/OGTurnBattle.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"

bool FOGTurnBattle::TryInterceptWorldProjectile(const FOGEntityId& ProjectileId,
    const FOGEntityId& FieldInstanceId,bool& Intercepted,FString& Error)
{
    bool Returned=false;
    return SettleFieldInterception(ProjectileId,FieldInstanceId,nullptr,Intercepted,Returned,Error);
}
bool FOGTurnBattle::SettleFieldInterception(const FOGEntityId& ProjectileId,const FOGEntityId& FieldInstanceId,
    const FOGNativeProjectileHitWitness* Hit,bool& Intercepted,bool& Returned,FString& Error)
{
    Intercepted=false; Returned=false;
    if (!CanBeginRootCombatMutation(Error)) return false;
    FOGWorldProjectileView Projectile;
    if (State.Status!=EOGTurnBattleStatus::Running || State.ExecutionMode!=EOGCombatExecutionMode::World ||
        !ReadWorldProjectile(ProjectileId,Projectile))
    { Error=TEXT("Field interception requires the actual accepted live World projectile."); return false; }
    const auto* Field=NativeFields.Find(FieldInstanceId);
    const auto* Specification=Field?NativeFieldDefinitions.Find(Field->DefinitionId):nullptr;
    if (!Field || !Specification || !Specification->bInterceptProjectiles) return true;
    const auto* Owner=FindUnit(Field->OwnerUnitId); const auto* Source=FindUnit(Projectile.GetControllingOwner());
    if (!Owner || !Source || !Field->ValidateGeometryWitnesses(*Specification,Error))
    { if (Error.IsEmpty()) Error=TEXT("The field or projectile lost its exact accepted canonical source."); return false; }
    bool SourceAllowed=false;
    if (!QueryWorldProjectileSource(Projectile,SourceAllowed,Error)) return false;
    if (!SourceAllowed ||
        (Specification->ProjectileSources==EOGNativeFieldRecipients::Owner && Owner->UnitEntityId!=Source->UnitEntityId) ||
        (Specification->ProjectileSources==EOGNativeFieldRecipients::Allies && Owner->TeamIndex!=Source->TeamIndex) ||
        (Specification->ProjectileSources==EOGNativeFieldRecipients::Enemies && Owner->TeamIndex==Source->TeamIndex)) return true;
    bool Eligible=false;
    if (!EvaluateNativeMechanicalCondition(Specification->ProjectileCondition,*Owner,*Source,Eligible,Error)) return false;
    if (!Eligible) return true;

    // Core has authenticated the blocking native collision against this exact
    // committed field volume. The field reaction and retirement share the
    // original delivery's finite activation budget and root transaction.
    const auto AcceptedField=*Field;
    FOGTurnBattle Candidate=*this; Candidate.LastNativeReactions.Reset();
    TGuardValue<bool> Mutation(Candidate.bCombatMutationCandidate,true);
    bool Redirected=false;
    if (Specification->bReturnByMaterialResponse)
    {
        if (!Hit || !Hit->bFieldIdentityResolved || Hit->FieldInstanceId!=FieldInstanceId || !Hit->bBlockingHit ||
            Hit->ObservedWorldMilliseconds!=State.WorldElapsedMilliseconds)
        { Error=TEXT("Field return needs its original issued native collision."); return false; }
        if (Hit->bHasIncomingVelocity && !Hit->bStartPenetrating &&
            !Candidate.DeflectInCandidate(ProjectileId,Hit->PhysicalMaterialPath,Hit->bHasCharacterBody,
                Hit->IncomingVelocity,Hit->ImpactNormal,Hit->ObservationOrdinal,Redirected,Error,
                Specification->bTransferReturnedProjectileOwnership?&AcceptedField:nullptr)) return false;
    }
    {
    TGuardValue<bool> Settlement(Candidate.bSettlingIndependentDelivery,true);
    const auto* OriginalDelivery=Candidate.FindWorldDeliveryCast(Projectile.CastId);
    if (!OriginalDelivery)
    { Error=TEXT("Field interception lost the original delivery's activation history."); return false; }
    auto Activations=OriginalDelivery->Activations;
    if (!Candidate.Log.CanAppend() || !Candidate.TryAdvanceNativeAbilityRevision())
    { if (Error.IsEmpty()) Error=TEXT("Projectile interception needs an available canonical lifecycle sequence."); return false; }
    auto Data=MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("field_id"),AcceptedField.DefinitionId.ToString());
    Data->SetStringField(TEXT("field_instance_id"),AcceptedField.InstanceId.ToString());
    Data->SetStringField(TEXT("field_owner_id"),AcceptedField.OwnerUnitId.ToString());
    Data->SetStringField(TEXT("field_anchor_id"),AcceptedField.AnchorUnitId.ToString());
    Data->SetStringField(TEXT("source_action_id"),AcceptedField.SourceActionId.ToString());
    Data->SetStringField(TEXT("source_target_id"),AcceptedField.SourceTargetId.ToString());
    Data->SetStringField(TEXT("source_version_id"),AcceptedField.SourceVersionId.ToString());
    Data->SetStringField(TEXT("source_ability_key"),AcceptedField.SourceAbilityKey);
    Data->SetNumberField(TEXT("source_operation_index"),AcceptedField.SourceOperationIndex);
    Data->SetStringField(TEXT("projectile_id"),Projectile.ProjectileId.ToString());
    Data->SetStringField(TEXT("projectile_cast_id"),Projectile.CastId.ToString());
    Data->SetStringField(TEXT("projectile_source_id"),Projectile.SourceUnitId.ToString());
    Data->SetStringField(TEXT("projectile_skill_id"),Projectile.SkillId.ToString());
    Data->SetStringField(TEXT("projectile_version_id"),Projectile.AcceptedVersion.ToString());
    Data->SetStringField(TEXT("projectile_ability_key"),Projectile.AcceptedAbilityKey);
    Data->SetNumberField(TEXT("projectile_step_index"),Projectile.StepIndex);
    Data->SetStringField(TEXT("projectile_launch_sequence_exact"),LexToString(Projectile.LaunchSequence));
    Data->SetStringField(TEXT("observed_world_ms_exact"),LexToString(State.WorldElapsedMilliseconds));
    Data->SetBoolField(TEXT("returned_by_material"),Redirected);
    FOGWorldProjectileView ReturnedView;
    const auto NextController=Redirected && Candidate.ReadWorldProjectile(ProjectileId,ReturnedView)?ReturnedView.GetControllingOwner():Projectile.GetControllingOwner();
    Data->SetStringField(TEXT("prior_controller_id"),Projectile.GetControllingOwner().ToString());
    Data->SetStringField(TEXT("next_controller_id"),NextController.ToString());
    Data->SetBoolField(TEXT("ownership_transferred"),NextController!=Projectile.GetControllingOwner());
    if (Hit) Data->SetStringField(TEXT("observation_ordinal_exact"),LexToString(Hit->ObservationOrdinal));
    Data->SetStringField(TEXT("reason"),TEXT("actual_blocking_native_field_contact"));
    FOGCombatLogEvent Event; Event.Type=EOGCombatLogEventType::FieldProjectileIntercepted;
    Event.SourceUnitId=AcceptedField.OwnerUnitId; Event.TargetUnitId=Projectile.GetControllingOwner();
    Event.SkillId=AcceptedField.SourceSkillId; Event.AcceptedSkillVersionId=AcceptedField.SourceVersionId;
    if (!FJsonSerializer::Serialize(Data,TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    { Error=TEXT("Cannot retain the exact native field interception event."); return false; }
    const int64 Sequence=Candidate.Log.GetNextSequence(); Candidate.Log.Append(MoveTemp(Event));
    Candidate.QueueTriggerEvent(TEXT("OnFieldProjectileIntercepted"),AcceptedField.OwnerUnitId,
        Projectile.GetControllingOwner(),AcceptedField.SourceSkillId,Sequence);
    Candidate.FlushTriggerRuntimeQueueToBattleQueue();
    {
        TGuardValue<TMap<FString,int32>*> Budget(Candidate.NativeRootActivationBudget,&Activations);
        if (!Candidate.ResolveNativeReactions(Error,&Activations)) return false;
    }
    // Reactions may have changed the source lifecycle. Re-find it rather than
    // retaining a map element pointer across authored mechanical execution.
    if (auto* Delivery=Candidate.FindMutableWorldDeliveryCast(Projectile.CastId)) Delivery->Activations=Activations;
    if ((!Redirected && !Candidate.RetireWorldProjectileMutating(ProjectileId,TEXT("field_intercepted"),Error)) ||
        !Candidate.ResolvePendingReplacementsMutating(Error)) return false;
    }
    if (!Candidate.ResolvePendingReplacementsMutating(Error) || !Candidate.ReconcileWorldProjectilesMutating(Error) ||
        !CommitCombatCandidate(MoveTemp(Candidate),Error)) return false;
    Intercepted=true; Returned=Redirected; return true;
}
