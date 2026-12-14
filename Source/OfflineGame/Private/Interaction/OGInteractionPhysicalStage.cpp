#include "Interaction/OGSystemicInteractionRuntime.h"
#include "Interaction/OGInteractionStagingVolume.h"

#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"

bool FOGSystemicInteractionRuntime::FActorRestore::StillOwnsPose(UWorld* World) const
{
    const auto* Body=Actor.Get();
    const auto* Root=NativeRoot.Get();
    if (!World || !Body || !Root || Body->GetWorld()!=World || Body->IsActorBeingDestroyed() ||
        Root!=Body->GetRootComponent() || !Root->IsRegistered() || Root->GetAttachParent() ||
        Root->Mobility!=EComponentMobility::Movable || !Body->GetActorTransform().Equals(OwnedTransform)) return false;
    if (const auto* Primitive=Cast<UPrimitiveComponent>(Root); Primitive && Primitive->IsSimulatingPhysics()) return false;
    if (const auto* Character=Cast<ACharacter>(Body))
    {
        const auto* Movement=FrozenMovement.Get();
        if (!Movement || Movement!=Character->GetCharacterMovement() || Movement->UpdatedComponent!=Root ||
            Movement->MovementMode!=MOVE_None) return false;
    }
    return true;
}

bool FOGSystemicInteractionRuntime::AcquireStagingControls(FString& Error)
{
    TGuardValue<bool> Stage(bStagingNativePresentation,true);
    if (!Restore.IsEmpty() || !bActive || IsHandingOffToCombat() ||
        !ValidateActualParticipants(Error) || !ValidateCombatAvailability(Entry,Error)) return false;
    // Capture the WHOLE original cast before the first movement callback.
    // Failed preparation has no movement claims or changed transforms.
    TArray<FActorRestore> Baseline;
    for (const auto& Participant:Participants)
    {
        if (Participant.Binding.Actor.IsExplicitlyNull()) continue;
        auto* Actor=Participant.Binding.Actor.Get();
        if (!Actor || Actor->IsActorBeingDestroyed() || !Actor->GetRootComponent() ||
            Actor->GetWorld()!=Entry.World.Get() || !Actor->GetActorTransform().IsValid())
        { Error=TEXT("A participant lost its native staging body during admission."); return false; }
        auto& Saved=Baseline.AddDefaulted_GetRef();
        Saved.Actor=Actor; Saved.NativeRoot=Actor->GetRootComponent();
        Saved.Transform=Saved.OwnedTransform=Actor->GetActorTransform();
        Saved.bHidden=Actor->IsHidden();
        Saved.bHasPresence=Participant.Character.bHasPresence;
        if (Saved.bHasPresence) Saved.Presence=Participant.Character.Presence;
        if (const auto* Character=Cast<ACharacter>(Actor))
        {
            auto* Movement=Character->GetCharacterMovement();
            if (!IsValid(Movement) || Movement->UpdatedComponent!=Actor->GetRootComponent() ||
                !Movement->Velocity.IsFinite())
            { Error=TEXT("A character lost its original movement component."); return false; }
            Saved.FrozenMovement=Movement;
            Saved.Velocity=Movement->Velocity;
            Saved.MovementMode=static_cast<uint8>(Movement->MovementMode);
            Saved.CustomMovementMode=Movement->CustomMovementMode;
        }
    }
    Restore=MoveTemp(Baseline);
    for (auto& Saved:Restore)
    {
        if (Saved.FrozenMovement.IsExplicitlyNull()) continue;
        auto* Character=Cast<ACharacter>(Saved.Actor.Get());
        auto* Movement=Saved.FrozenMovement.Get();
        if (!Character || !Movement || Movement!=Character->GetCharacterMovement() || IsHandingOffToCombat() ||
            !Saved.NativeRoot.IsValid() || Saved.NativeRoot.Get()!=Character->GetRootComponent() ||
            !Character->GetActorTransform().Equals(Saved.OwnedTransform) ||
            static_cast<uint8>(Movement->MovementMode)!=Saved.MovementMode || Movement->CustomMovementMode!=Saved.CustomMovementMode ||
            !Movement->Velocity.Equals(Saved.Velocity))
        { Error=TEXT("Native movement ownership changed before interaction staging."); return false; }
        if (Movement->MovementMode==MOVE_None) continue; // not ours to thaw
        Saved.bOwnsMovementFreeze=true;
        // SetMovementMode(None) also stops movement. Its callbacks must see
        // this exact baseline if combat is admitted synchronously.
        Movement->DisableMovement();
        if (!Saved.StillOwnsPose(Entry.World.Get()) || IsHandingOffToCombat())
        { Error=TEXT("Another native controller took the character during staging."); return false; }
    }
    return ValidateStagingControls(Error);
}

bool FOGSystemicInteractionRuntime::ValidateStagingControls(FString& Error) const
{
    if (!bActive || IsHandingOffToCombat())
    { Error=TEXT("Interaction staging no longer owns the active participants."); return false; }
    for (const auto& Saved:Restore)
        if (!Saved.StillOwnsPose(Entry.World.Get()))
        { Error=TEXT("A staged body changed placement, physical root or movement authority."); return false; }
    return true;
}

bool FOGSystemicInteractionRuntime::PlaceStagingBodies(TArray<FTransform>& Before,bool bSweep,FString& Error,
    const UPrimitiveComponent* MovingSupport)
{
    Before.Reset();
    TGuardValue<bool> Stage(bStagingNativePresentation,true);
    if (!ValidateStagingControls(Error) || !ValidateActualParticipants(Error) ||
        !ValidateCombatAvailability(Entry,Error)) return false;
    auto* World=Entry.World.Get();
    if (Restore.IsEmpty()) return true; // logical graph with no native bodies
    if (!World) { Error=TEXT("The interaction World was unloaded."); return false; }
    FComponentQueryParams Query; Query.TraceTag=TEXT("OGInteractionPublication");
    TMap<AActor*,FTransform> Targets;
    for (const auto& Participant:Participants) if (auto* Actor=Participant.Binding.Actor.Get())
    {
        Query.AddIgnoredActor(Actor);
        Targets.Add(Actor,Participant.StagingTransform);
    }
    if (Targets.Num()!=Restore.Num())
    { Error=TEXT("The admitted interaction cast has changed."); return false; }
    TArray<FOGInteractionStagingVolume> Bodies;
    Bodies.SetNum(Restore.Num());
    for (int32 I=0;I<Restore.Num();++I)
    {
        auto* Actor=Restore[I].Actor.Get();
        const auto* Target=Targets.Find(Actor);
        if (!Actor || !Target || !Bodies[I].Capture(*Actor,*World,Error) ||
            !Bodies[I].Clear(*World,*Target,Query,bSweep,MovingSupport))
        { if (Error.IsEmpty()) Error=TEXT("The native interaction geometry is obstructed."); return false; }
        Before.Add(Restore[I].OwnedTransform);
    }
    for (int32 I=0;I<Restore.Num();++I)
    {
        auto& Saved=Restore[I];
        if (!Saved.StillOwnsPose(World) || IsHandingOffToCombat())
        { Error=TEXT("Staging lost an actual body before publication."); return false; }
        auto* Actor=Saved.Actor.Get();
        const auto Target=Targets.FindChecked(Actor);
        if (Target.Equals(Saved.OwnedTransform)) continue;
        const bool Moved=Actor->SetActorTransform(Target,false,nullptr,ETeleportType::TeleportPhysics);
        Saved.OwnedTransform=Target;
        if (!Moved || !Saved.StillOwnsPose(World) || IsHandingOffToCombat())
        { Error=TEXT("The native body could not retain its approved staging pose."); return false; }
    }
    // A transform change can invoke arbitrary overlaps. Recheck the cast
    // and current shapes after the last callback, before starting its take.
    if (!ValidateStagingControls(Error) || !ValidateActualParticipants(Error) ||
        !ValidateCombatAvailability(Entry,Error)) return false;
    for (int32 I=0;I<Restore.Num();++I)
    {
        auto& Saved=Restore[I];
        FOGInteractionStagingVolume Current;
        if (!Saved.StillOwnsPose(World) || !Current.Capture(*Saved.Actor.Get(),*World,Error) ||
            !Current.Clear(*World,Saved.OwnedTransform,Query,false))
        { if (Error.IsEmpty()) Error=TEXT("A staged body's actual shape is no longer clear."); return false; }
    }
    return true;
}

void FOGSystemicInteractionRuntime::RollbackStagingBodies(const TArray<FTransform>& Before)
{
    if (Before.Num()!=Restore.Num()) return;
    TGuardValue<bool> Stage(bStagingNativePresentation,true);
    for (int32 I=Restore.Num()-1;I>=0;--I)
    {
        auto& Saved=Restore[I];
        if (Before[I].Equals(Saved.OwnedTransform) || !Saved.StillOwnsPose(Entry.World.Get())) continue;
        const auto* Participant=Participants.FindByPredicate([&](const auto& P){return P.Binding.Actor==Saved.Actor;});
        if (!Participant || IsCombatTakeoverBody(Participant->Binding.Character.EntityId)) continue;
        if (Saved.Actor->SetActorTransform(Before[I],false,nullptr,ETeleportType::TeleportPhysics))
            Saved.OwnedTransform=Before[I];
    }
}
