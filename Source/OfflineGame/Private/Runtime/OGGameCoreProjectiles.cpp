#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGNativeWorldProjectileSubsystem.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "World/OGStartingRegionPresentation.h"
#include "World/OGEquipmentGameplayService.h"
#include "Engine/World.h"
#include "Dom/JsonObject.h"
#include "Misc/Base64.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "UObject/Class.h"

namespace
{
TArray<TSharedPtr<FJsonValue>> Coordinates(const FVector& Value)
{
    return {MakeShared<FJsonValueNumber>(Value.X),MakeShared<FJsonValueNumber>(Value.Y),MakeShared<FJsonValueNumber>(Value.Z)};
}
TSharedPtr<FJsonObject> ProjectileWitness(const FOGWorldProjectileView& View,const AOGNativeWorldProjectile& Actor)
{
    auto Out=MakeShared<FJsonObject>();
    Out->SetStringField(TEXT("schema"),TEXT("noworld.native_projectile_evidence.v1"));
    Out->SetStringField(TEXT("projectile_id"),View.ProjectileId.ToString());
    Out->SetStringField(TEXT("cast_id"),View.CastId.ToString());
    Out->SetStringField(TEXT("source_unit_id"),View.SourceUnitId.ToString());
    Out->SetStringField(TEXT("controlling_owner_id"),View.GetControllingOwner().ToString());
    Out->SetStringField(TEXT("contribution_owner_id"),View.GetControllingOwner().ToString());
    Out->SetStringField(TEXT("skill_id"),View.SkillId.ToString());
    Out->SetStringField(TEXT("accepted_version_id"),View.AcceptedVersion.ToString());
    Out->SetStringField(TEXT("accepted_native_ability_key"),View.AcceptedAbilityKey);
    Out->SetNumberField(TEXT("step_index"),View.StepIndex);
    Out->SetNumberField(TEXT("delivery_index"),View.DeliveryIndex);
    Out->SetStringField(TEXT("launch_sequence_exact"),LexToString(View.LaunchSequence));
    Out->SetStringField(TEXT("launched_at_ms_exact"),LexToString(View.LaunchedAtMilliseconds));
    Out->SetStringField(TEXT("expires_at_ms_exact"),LexToString(View.ExpiresAtMilliseconds));
    Out->SetArrayField(TEXT("launch_origin"),Coordinates(View.LaunchOrigin));
    Out->SetArrayField(TEXT("launch_direction"),Coordinates(View.LaunchDirection));
    Out->SetStringField(TEXT("native_actor_path"),Actor.GetPathName());
    Out->SetStringField(TEXT("native_actor_class"),Actor.GetClass()->GetPathName());
    Out->SetArrayField(TEXT("native_position"),Coordinates(Actor.GetActorLocation()));
    return Out;
}
bool AttachHit(const FOGNativeProjectileHitWitness& Witness,TSharedPtr<FJsonObject>& Proof,FString& Error)
{
    auto Exact=Witness; TArray<uint8> Bytes; FMemoryWriter Memory(Bytes,true);
    FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    FOGNativeProjectileHitWitness::StaticStruct()->SerializeItem(Archive,&Exact,nullptr);
    if (Archive.IsError() || Memory.IsError() || Bytes.IsEmpty())
    { Error=TEXT("Cannot retain the exact issued physical projectile contact."); return false; }
    Proof->SetStringField(TEXT("hit_witness_base64"),FBase64::Encode(Bytes));
    Proof->SetStringField(TEXT("hit_actor_path"),Witness.ActorPath);
    Proof->SetStringField(TEXT("hit_actor_class"),Witness.ActorClassPath);
    Proof->SetBoolField(TEXT("hit_has_actor"),Witness.bHasActor);
    Proof->SetStringField(TEXT("hit_component_path"),Witness.ComponentPath);
    Proof->SetStringField(TEXT("hit_component_class"),Witness.ComponentClassPath);
    Proof->SetStringField(TEXT("hit_component"),Witness.ComponentName.ToString());
    Proof->SetStringField(TEXT("hit_unit_id"),Witness.UnitId.ToString());
    Proof->SetStringField(TEXT("hit_field_instance_id"),Witness.FieldInstanceId.ToString());
    Proof->SetStringField(TEXT("observed_world_ms_exact"),LexToString(Witness.ObservedWorldMilliseconds));
    Proof->SetStringField(TEXT("observation_ordinal_exact"),LexToString(Witness.ObservationOrdinal));
    Proof->SetArrayField(TEXT("hit_point"),Coordinates(Witness.ImpactPoint));
    Proof->SetArrayField(TEXT("hit_normal"),Coordinates(Witness.ImpactNormal));
    Proof->SetStringField(TEXT("hit_physical_material"),Witness.PhysicalMaterialPath);
    Proof->SetBoolField(TEXT("has_incoming_velocity"),Witness.bHasIncomingVelocity);
    Proof->SetBoolField(TEXT("hit_character_body"),Witness.bHasCharacterBody);
    Proof->SetArrayField(TEXT("incoming_velocity"),Coordinates(Witness.IncomingVelocity));
    Proof->SetBoolField(TEXT("blocking_hit"),Witness.bBlockingHit);
    Proof->SetBoolField(TEXT("line_of_sight_evaluated"),Witness.bLineOfSightEvaluated);
    Proof->SetBoolField(TEXT("line_of_sight_clear"),Witness.bLineOfSightClear);
    Proof->SetBoolField(TEXT("target_dodge_invulnerable_at_hit"),Witness.bTargetDodgeInvulnerable);
    return true;
}
}

bool UOGGameCoreSubsystem::LaunchNativeWorldProjectile(UOGNativeWorldProjectileSubsystem& Owner,
    AOGNativeWorldProjectile& Actor,FString& Error)
{
    Error.Reset();
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime ||
        bNativeRecoveryAwaitingWorld || !OwnedLuminousTurnBattle || !GetWorld() ||
        Owner.GetWorld()!=GetWorld() || GetWorld()->GetSubsystem<UOGNativeWorldProjectileSubsystem>()!=&Owner ||
        Owner.Core.Get()!=this || !IsValid(&Actor) || Actor.GetWorld()!=GetWorld())
    { Error=TEXT("Native projectile launch requires its owning live physical World and staged source actor."); return false; }
    if (!AdvanceOwnedWorldCombatTime(Error) || !RequireNativeCombatHandoffReady(Error)) return false;
    FOGResolvedCombatAction Cause; int32 Step=INDEX_NONE,Delivery=INDEX_NONE; FVector Origin,Direction;
    if (!Owner.ReadLaunchWitness(Actor,*OwnedLuminousTurnBattle,Cause,Step,Delivery,Origin,Direction,Error)) return false;
    TGuardValue<bool> Submission(bSubmittingNativeAction,true);
    FNativeProjectileCommitEvidence Evidence;
    return ExecuteWorldCombatMutation(TEXT("combat.world_projectile_launched"),&Cause,Step,false,
        [&](FOGTurnBattle& Candidate,FString& Failure)
        {
            FOGResolvedCombatAction Current; int32 CurrentStep=INDEX_NONE,CurrentDelivery=INDEX_NONE; FVector CurrentOrigin,CurrentDirection;
            if (!Owner.ReadLaunchWitness(Actor,Candidate,Current,CurrentStep,CurrentDelivery,CurrentOrigin,CurrentDirection,Failure) ||
                Current.ActionId!=Cause.ActionId || Current.SourceUnitId!=Cause.SourceUnitId || Current.SkillId!=Cause.SkillId || CurrentStep!=Step || CurrentDelivery!=Delivery)
            { if (Failure.IsEmpty()) Failure=TEXT("Field observation changed the staged projectile's original source action."); return false; }
            if (!Candidate.LaunchWorldProjectile(Cause.ActionId,Step,CurrentOrigin,CurrentDirection,Failure,Delivery) ||
                !Candidate.ReadWorldProjectile(FOGTurnBattle::WorldProjectileId(Cause.ActionId,Step,Delivery),Evidence.Projectile)) return false;
            if (!FOGEquipmentGameplayService(*WorldStore,GetOptionalPackageHost()).CaptureProjectileUse(
                Candidate.GetState(),Evidence.Projectile,GetCanonicalWorldTick(),Evidence.EquipmentUse,Failure)) return false;
            Evidence.PhysicalWitness=ProjectileWitness(Evidence.Projectile,Actor);
            Evidence.PhysicalWitness->SetStringField(TEXT("operation"),TEXT("launch"));
            return true;
        },Error,nullptr,&Evidence);
}

bool UOGGameCoreSubsystem::ResolveNativeWorldProjectileContact(UOGNativeWorldProjectileSubsystem& Owner,
    AOGNativeWorldProjectile& Actor,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime ||
        bNativeRecoveryAwaitingWorld || !OwnedLuminousTurnBattle || !GetWorld() ||
        Owner.GetWorld()!=GetWorld() || GetWorld()->GetSubsystem<UOGNativeWorldProjectileSubsystem>()!=&Owner ||
        Owner.Core.Get()!=this || !IsValid(&Actor) || Actor.GetWorld()!=GetWorld())
    { Error=TEXT("Projectile settlement requires its exact live physical custodian and canonical encounter."); return false; }
    TGuardValue<bool> Settling(bSettlingNativeProjectile,true);
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    FNativeProjectileCommitEvidence Evidence; FOGResolvedCombatAction Original;
    FOGWorldAbilityStep Step; FOGNativeProjectileHitWitness HitWitness; FHitResult Hit;
    if (!Owner.ReadContactWitness(Actor,*OwnedLuminousTurnBattle,Evidence.Projectile,Original,Step,HitWitness,Hit,Error))
    {
        // A later issued collision can be waiting behind an earlier one.
        // Preserve it even when ordered settlement rejects this attempt.
        FOGEntityId Issued;
        for (const auto& Pair:Owner.Flights)
            if (Pair.Value && Pair.Value->Actor.Get()==&Actor) { Issued=Pair.Key; break; }
        if (Issued.IsValid()) CheckpointPendingNativeProjectileAfterFailure(Owner,Issued);
        return false;
    }
    const auto Accepted=Evidence.Projectile;
    bool Committed=false;
    ON_SCOPE_EXIT
    {
        // Runs after Submission has unwound. A failed gameplay transition
        // must not discard its issued physical observation while waiting.
        if (!Committed) CheckpointPendingNativeProjectileAfterFailure(Owner,Accepted.ProjectileId);
    };
    // A real pending hit already has its canonical frontier. Catch-up cannot
    // expire or replace it before settlement. Observe earlier field movement
    // separately, then resolve any raw field identity at that same frontier.
    TGuardValue<bool> Submission(bSubmittingNativeAction,true);
    if (!ObserveOwnedNativeFields(Error) || !RequireNativeCombatHandoffReady(Error)) return false;
    FOGWorldProjectileView StillLive;
    if (!OwnedLuminousTurnBattle->ReadWorldProjectile(Accepted.ProjectileId,StillLive)) { Committed=true; return true; }
    if (!Owner.CompletePendingPhysicalWitness(Actor,*OwnedLuminousTurnBattle,Error) ||
        !Owner.ReadContactWitness(Actor,*OwnedLuminousTurnBattle,Evidence.Projectile,Original,Step,HitWitness,Hit,Error) ||
        !HitWitness.bFieldIdentityResolved)
    { if (Error.IsEmpty()) Error=TEXT("The original projectile contact still requires its actual field identity."); return false; }
    auto Cause=Original; Cause.TargetUnitIds.Reset();
    Committed=ExecuteWorldCombatMutation(TEXT("combat.world_projectile_contact"),&Cause,Accepted.StepIndex,false,
        [&](FOGTurnBattle& Candidate,FString& Failure)
        {
            FOGWorldProjectileView Current; FOGResolvedCombatAction CurrentRoot;
            FOGWorldAbilityStep CurrentStep; FOGNativeProjectileHitWitness Witness; FHitResult CurrentHit;
            if (!Owner.ReadContactWitness(Actor,Candidate,Current,CurrentRoot,CurrentStep,Witness,CurrentHit,Failure) ||
                Current.ProjectileId!=Accepted.ProjectileId || Current.CastId!=Original.ActionId ||
                Current.SourceUnitId!=Original.SourceUnitId || Current.SkillId!=Original.SkillId ||
                !Witness.bFieldIdentityResolved || Witness.ObservedWorldMilliseconds!=Candidate.GetState().WorldElapsedMilliseconds)
            { if (Failure.IsEmpty()) Failure=TEXT("The exact pending physical contact lost its original accepted frontier."); return false; }
            Evidence.Projectile=Current; Evidence.PhysicalWitness=ProjectileWitness(Current,Actor);
            Evidence.PhysicalWitness->SetStringField(TEXT("operation"),TEXT("contact"));
            if (!AttachHit(Witness,Evidence.PhysicalWitness,Failure)) return false;
            bool Intercepted=false,Returned=false;
            if (Witness.FieldInstanceId.IsValid() &&
                !Candidate.SettleFieldInterception(Current.ProjectileId,Witness.FieldInstanceId,&Witness,Intercepted,Returned,Failure)) return false;
            Evidence.PhysicalWitness->SetBoolField(TEXT("field_intercepted"),Intercepted);
            Evidence.PhysicalWitness->SetBoolField(TEXT("field_returned"),Returned);
            if (Intercepted)
            {
                FOGWorldProjectileView Continued;
                if (Candidate.ReadWorldProjectile(Current.ProjectileId,Continued))
                    Evidence.PhysicalWitness->SetStringField(TEXT("next_controlling_owner_id"),Continued.GetControllingOwner().ToString());
                return true;
            }

            bool Deflected=false;
            if (Witness.bHasIncomingVelocity && !Witness.bStartPenetrating && !Witness.FieldInstanceId.IsValid() &&
                !Candidate.TryDeflectWorldProjectile(Current.ProjectileId,Witness.PhysicalMaterialPath,
                    Witness.UnitId.IsValid() || Witness.bHasCharacterBody,
                    Witness.IncomingVelocity,Witness.ImpactNormal,Witness.ObservationOrdinal,Deflected,Failure)) return false;
            Evidence.PhysicalWitness->SetBoolField(TEXT("surface_deflected"),Deflected);
            if (Deflected) return true;

            TArray<FOGEntityId> Physical,Eligible;
            if (Witness.UnitId.IsValid()) Physical.Add(Witness.UnitId);
            if (!Candidate.FilterWorldProjectileContacts(Current.ProjectileId,Physical,Eligible,Failure)) return false;
            if (CurrentStep.bRequireLineOfSight && !Eligible.IsEmpty())
            {
                if (!Witness.bLineOfSightEvaluated)
                { Failure=TEXT("Authored projectile visibility lacks its original physical observation."); return false; }
                if (!Witness.bLineOfSightClear) Eligible.Reset();
            }
            const auto& State=Candidate.GetState();
            const auto* Source=State.Units.FindByPredicate([&](const auto& Unit){return Unit.UnitEntityId==Current.GetControllingOwner();});
            if (Source && Candidate.IsWorldProjectileDamagingStep(Current.ProjectileId) && Witness.bTargetDodgeInvulnerable)
            {
                Eligible.RemoveAll([&](const auto& Id)
                {
                    const auto* Target=State.Units.FindByPredicate([&](const auto& Unit){return Unit.UnitEntityId==Id;});
                    if (!Target || Target->TeamIndex==Source->TeamIndex) return false;
                    if (auto* Body=Cast<AOGWorldPrototypeCharacter>(CurrentHit.GetActor()); Body &&
                        UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),State.BattleId,Id)==Body)
                        Evidence.PerfectDodgeBodies.Add(Id,Body);
                    return true;
                });
            }
            Cause.TargetUnitIds=Eligible;
            const int64 First=Candidate.GetLog().GetNextSequence();
            if (!Candidate.SettleWorldBodyContact(Current.ProjectileId,Eligible,&Witness,Failure)) return false;
            for (const auto& Event:Candidate.GetLog().GetEvents())
            {
                if (Event.Sequence<First || Event.Type!=EOGCombatLogEventType::ProjectileContact) continue;
                TSharedPtr<FJsonObject> Payload; FString Id,Reason;
                if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) && Payload &&
                    Payload->TryGetStringField(TEXT("projectile_id"),Id) && Id==Current.ProjectileId.ToString() &&
                    Payload->TryGetStringField(TEXT("reason"),Reason) && (Reason==TEXT("accepted_impact") || Reason==TEXT("accepted_body_pass")))
                    Evidence.bAcceptedBodyContact=!Eligible.IsEmpty();
            }
            Evidence.PhysicalWitness->SetNumberField(TEXT("prior_body_passes"),Current.BodyPasses.Num());
            FOGWorldProjectileView Continued;
            const bool Retained=Candidate.ReadWorldProjectile(Current.ProjectileId,Continued);
            Evidence.PhysicalWitness->SetBoolField(TEXT("continued_after_body"),Retained);
            if (Retained) Evidence.PhysicalWitness->SetNumberField(TEXT("remaining_body_capacity"),Continued.RemainingBodyCapacity(CurrentStep));
            Evidence.PhysicalWitness->SetBoolField(TEXT("accepted_body_contact"),Evidence.bAcceptedBodyContact);
            return true;
        },Error,nullptr,&Evidence);
    return Committed;
}

bool UOGGameCoreSubsystem::RetireNativeWorldProjectile(UOGNativeWorldProjectileSubsystem& Owner,
    AOGNativeWorldProjectile& Actor,FName Reason,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime ||
        bNativeRecoveryAwaitingWorld || !OwnedLuminousTurnBattle || !GetWorld() ||
        Owner.GetWorld()!=GetWorld() || GetWorld()->GetSubsystem<UOGNativeWorldProjectileSubsystem>()!=&Owner ||
        Owner.Core.Get()!=this || !IsValid(&Actor) || Actor.GetWorld()!=GetWorld())
    { Error=TEXT("Projectile retirement requires its exact observed physical boundary and owning encounter."); return false; }
    TGuardValue<bool> Settling(bSettlingNativeProjectile,true);
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    FNativeProjectileCommitEvidence Evidence; FOGResolvedCombatAction Cause;
    if (!Owner.ReadRetirementWitness(Actor,*OwnedLuminousTurnBattle,Reason,Evidence.Projectile,Cause,Error))
    {
        FOGEntityId Issued;
        for (const auto& Pair:Owner.Flights)
            if (Pair.Value && Pair.Value->Actor.Get()==&Actor) { Issued=Pair.Key; break; }
        if (Issued.IsValid()) CheckpointPendingNativeProjectileAfterFailure(Owner,Issued);
        return false;
    }
    const auto Accepted=Evidence.Projectile; Cause.TargetUnitIds.Reset();
    bool Committed=false;
    ON_SCOPE_EXIT
    {
        if (!Committed) CheckpointPendingNativeProjectileAfterFailure(Owner,Accepted.ProjectileId);
    };
    TGuardValue<bool> Submission(bSubmittingNativeAction,true);
    if (!ObserveOwnedNativeFields(Error) || !RequireNativeCombatHandoffReady(Error)) return false;
    FOGWorldProjectileView StillLive;
    if (!OwnedLuminousTurnBattle->ReadWorldProjectile(Accepted.ProjectileId,StillLive)) { Committed=true; return true; }
    Committed=ExecuteWorldCombatMutation(TEXT("combat.world_projectile_retired"),&Cause,Accepted.StepIndex,false,
        [&](FOGTurnBattle& Candidate,FString& Failure)
        {
            FOGResolvedCombatAction CurrentRoot;
            if (!Owner.ReadRetirementWitness(Actor,Candidate,Reason,Evidence.Projectile,CurrentRoot,Failure) ||
                Evidence.Projectile.ProjectileId!=Accepted.ProjectileId || CurrentRoot.ActionId!=Cause.ActionId ||
                CurrentRoot.SourceUnitId!=Cause.SourceUnitId || CurrentRoot.SkillId!=Cause.SkillId) return false;
            const auto Flight=Owner.Flights.FindRef(Accepted.ProjectileId);
            if (!Flight || Flight->ObservedWorldMilliseconds!=Candidate.GetState().WorldElapsedMilliseconds)
            { Failure=TEXT("The original physical retirement cannot be moved to a later gameplay frontier."); return false; }
            Evidence.PhysicalWitness=ProjectileWitness(Evidence.Projectile,Actor);
            Evidence.PhysicalWitness->SetStringField(TEXT("operation"),TEXT("retirement"));
            Evidence.PhysicalWitness->SetStringField(TEXT("reason"),Reason.ToString());
            Evidence.PhysicalWitness->SetStringField(TEXT("observed_world_ms_exact"),LexToString(Flight->ObservedWorldMilliseconds));
            Evidence.PhysicalWitness->SetStringField(TEXT("observation_ordinal_exact"),LexToString(Flight->ObservationOrdinal));
            if (Flight->bHasPendingHit && !AttachHit(Flight->HitWitness,Evidence.PhysicalWitness,Failure)) return false;
            if (!Flight->Source || !Flight->Source->Specification.Steps.IsValidIndex(Accepted.StepIndex))
            { Failure=TEXT("Physical projectile retirement lost its exact accepted range definition."); return false; }
            Evidence.PhysicalWitness->SetNumberField(TEXT("authored_range_centimeters"),Flight->Source->Specification.Steps[Accepted.StepIndex].RangeCentimeters);
            return Candidate.RetireWorldProjectile(Accepted.ProjectileId,Reason,Failure);
        },Error,nullptr,&Evidence);
    return Committed;
}

void UOGGameCoreSubsystem::CheckpointPendingNativeProjectileAfterFailure(UOGNativeWorldProjectileSubsystem& Owner,
    const FOGEntityId& Projectile)
{
    if (!IsInGameThread() || bSubmittingNativeAction || bEvaluatingCanonicalCombatTransaction ||
        !bSettlingNativeProjectile || IsNativeCombatHandoffPending() || bNativeRecoveryAwaitingWorld ||
        !OwnedLuminousTurnBattle || Owner.Core.Get()!=this || !WorldStore || !WorldStore->IsOpen() ||
        WorldStore->IsWriteTransactionActive()) return;
    const auto Trigger=Owner.Flights.FindRef(Projectile); FOGWorldProjectileView Accepted;
    if (!Trigger || (!Trigger->bHasPendingHit && Trigger->PendingRetirement.IsNone()) ||
        !OwnedLuminousTurnBattle->ReadWorldProjectile(Projectile,Accepted)) return;
    struct FPendingSnapshot
    {
        FOGEntityId Id;
        TSharedPtr<UOGNativeWorldProjectileSubsystem::FFlight> Flight;
        int64 Ordinal;
        int64 ObservedMilliseconds;
        bool bHasHit;
        bool bFieldResolved;
        FOGEntityId Field;
        FName Retirement;
    };
    TArray<FPendingSnapshot> Pending;
    for (const auto& Pair:Owner.Flights)
    {
        const auto& Flight=Pair.Value;
        if (!Flight || Flight->bPendingWitnessCheckpointed ||
            (!Flight->bHasPendingHit && Flight->PendingRetirement.IsNone()) ||
            !OwnedLuminousTurnBattle->ReadWorldProjectile(Pair.Key,Accepted)) continue;
        Pending.Add({Pair.Key,Flight,Flight->ObservationOrdinal,Flight->ObservedWorldMilliseconds,
            Flight->bHasPendingHit,Flight->HitWitness.bFieldIdentityResolved,Flight->HitWitness.FieldInstanceId,
            Flight->PendingRetirement});
    }
    if (Pending.IsEmpty()) return;
    FString SnapshotError;
    if (CheckpointOwnedNativeEncounter(SnapshotError))
    {
        for (const auto& Saved:Pending)
        {
            const auto Flight=Owner.Flights.FindRef(Saved.Id);
            if (Flight!=Saved.Flight || !Flight || Flight->ObservationOrdinal!=Saved.Ordinal ||
                Flight->ObservedWorldMilliseconds!=Saved.ObservedMilliseconds || Flight->bHasPendingHit!=Saved.bHasHit ||
                Flight->HitWitness.bFieldIdentityResolved!=Saved.bFieldResolved ||
                Flight->HitWitness.FieldInstanceId!=Saved.Field || Flight->PendingRetirement!=Saved.Retirement) continue;
            Flight->bPendingWitnessCheckpointed=true;
        }
    }
    else if (!SnapshotError.IsEmpty())
        UE_LOG(LogTemp,Warning,TEXT("Pending physical projectile observation remains unsaved: %s"),*SnapshotError);
}
