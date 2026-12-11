#include "World/OGPersistentBodyHandoff.h"
#include "World/OGWorldSimulationReceiver.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGTurnContactActionComponent.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGOptionalPackageHost.h"
#include "Content/OGSystemBindingComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "UObject/UObjectGlobals.h"

bool UOGPersistentBodyHandoffComponent::PreserveForUnloadingLevel(UOGWorldSimulationReceiver& Receiver,
    const FOGContentId& Package,const FGuid& RegionLease,FString& Error)
{
    Error.Reset();
    auto* World=GetWorld(); auto* Pawn=Cast<APawn>(GetOwner());
    auto* Player=Pawn?Cast<APlayerController>(Pawn->GetController()):nullptr;
    auto* Runtime=World && World->GetGameInstance()?World->GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Registry=World?World->GetSubsystem<UOGWorldSimulationBodyRegistry>():nullptr;
    auto* Binding=Pawn?Pawn->FindComponentByClass<UOGSystemBindingComponent>():nullptr;
    auto* Host=Runtime?Runtime->GetOptionalPackageHost():nullptr;
    if (!IsInGameThread() || bTransferring || !bSupportsPersistentLifetime || !World || !World->PersistentLevel ||
        !Pawn || Pawn!=Receiver.GetOwner() || !Player || !Player->IsLocalController() ||
        Player->GetPawn()!=Pawn || !Runtime || !Runtime->IsCoreReady() || !Runtime->GetWorldStore() ||
        Runtime->GetWorldStore()->IsWriteTransactionActive() || !Host || !Registry || !Binding ||
        !Receiver.IsBodyActive() || !Receiver.IsControlledPresence() ||
        !Registry->Owns(Binding->CanonicalEntityId,&Receiver) || Binding->CanonicalEntityId!=Receiver.BoundContext.EntityId)
    { Error=TEXT("Persistent-body handoff requires its supported, exclusively owned and actually controlled native body."); Status=Error; return false; }
    if (Pawn->GetLevel()==World->PersistentLevel) return true;
    if (RetainedLease.IsValid())
    { Error=TEXT("The body already owns a different pending native lifetime transfer."); Status=Error; return false; }
    if (const auto* Battle=Runtime->GetOwnedLuminousTurnBattle(); Battle && Battle->GetState().Status==EOGTurnBattleStatus::Running)
    { Error=TEXT("Settle or disengage the actual encounter before unloading its physical bodies."); Status=Error; return false; }
    const auto* Participant=Pawn->FindComponentByClass<UOGInteractionParticipantComponent>();
    if (Participant && Participant->IsInInteractionPresentation())
    { Error=TEXT("The live multi-participant interaction must release the body before a Location unload."); Status=Error; return false; }
    auto* OldLevel=Pawn->GetLevel();
    TArray<AActor*> Actors{Pawn};
    Pawn->GetAttachedActors(Actors,false,true);
    Actors.AddUnique(Pawn);
    // Only the body's own actor attachment tree travels with it. Separate
    // participants, an external mount/anchor or a level-owned controller need
    // their own source-defined transport operation.
    for (auto* Actor:Actors)
    {
        if (!IsValid(Actor) || Actor->IsActorBeingDestroyed() || Actor->GetWorld()!=World || Actor->GetLevel()!=OldLevel)
        { Error=TEXT("Body attachments cross an independent native lifetime."); Status=Error; return false; }
        if (Actor!=Pawn)
        {
            if (const auto* Other=Actor->FindComponentByClass<UOGInteractionParticipantComponent>();
                Other && Other->GetBoundCanonicalEntityId().IsValid())
            { Error=TEXT("An attached independent participant needs an authored coordinated handoff."); Status=Error; return false; }
        }
        if (auto* Parent=Actor->GetAttachParentActor(); Parent && !Actors.Contains(Parent))
        { Error=TEXT("Detach through the authored transport mechanism before leaving an external staging anchor."); Status=Error; return false; }
        if (auto* Owner=Actor->GetOwner(); Owner && Owner!=Player && Owner->GetLevel()==OldLevel && !Actors.Contains(Owner))
        { Error=TEXT("A body-owned actor still depends on a nontravelling level owner."); Status=Error; return false; }
    }
    TArray<FOGContentPackageRecord> Before,Retained;
    FGuid Lease;
    if (!Host->DescribeLease(RegionLease,Before,Error) || !Host->AcquirePublishedConsumer(Package,Lease,Error))
    { Status=Error; return false; }
    const auto ReleaseUnadopted=[&]() { FString Ignored; Host->Release(Lease,Ignored); };
    if (!Host->DescribeLease(Lease,Retained,Error) || Before.Num()!=Retained.Num())
    { ReleaseUnadopted(); Status=Error; return false; }
    for (const auto& Row:Before)
        if (!Retained.ContainsByPredicate([&](const auto& Current)
        { return Row.PackageId==Current.PackageId && Row.Version==Current.Version && Row.ContentHash==Current.ContentHash; }))
        { Error=TEXT("The exact source residency changed while preserving the native body."); ReleaseUnadopted(); Status=Error; return false; }
    TGuardValue<bool> Transfer(bTransferring,true);
    TArray<FName> PreviousNames; TArray<FTransform> Transforms;
    for (auto* Actor:Actors) { PreviousNames.Add(Actor->GetFName()); Transforms.Add(Actor->GetActorTransform()); }
    int32 Moved=0;
    for (;Moved<Actors.Num();++Moved)
    {
        auto* Actor=Actors[Moved];
        const FName Name=MakeUniqueObjectName(World->PersistentLevel,Actor->GetClass(),Actor->GetFName());
        // ForceNoResetLoaders keeps streaming callbacks outside this native
        // transfer. No constructor, replacement skeleton or motion restart runs.
        if (!Actor->Rename(*Name.ToString(),World->PersistentLevel,
            REN_DontCreateRedirectors|REN_DoNotDirty|REN_ForceNoResetLoaders)) break;
        OldLevel->Actors.Remove(Actor); OldLevel->ActorsForGC.Remove(Actor);
        World->PersistentLevel->Actors.AddUnique(Actor); World->PersistentLevel->ActorsForGC.AddUnique(Actor);
        Actor->SetActorTransform(Transforms[Moved],false,nullptr,ETeleportType::TeleportPhysics);
    }
    if (Moved!=Actors.Num())
    {
        bool RolledBack=true;
        for (int32 Index=Moved-1;Index>=0;--Index)
        {
            auto* Actor=Actors[Index];
            if (!Actor->Rename(*PreviousNames[Index].ToString(),OldLevel,
                REN_DontCreateRedirectors|REN_DoNotDirty|REN_ForceNoResetLoaders)) { RolledBack=false; continue; }
            World->PersistentLevel->Actors.Remove(Actor); World->PersistentLevel->ActorsForGC.Remove(Actor);
            OldLevel->Actors.AddUnique(Actor); OldLevel->ActorsForGC.AddUnique(Actor);
            Actor->SetActorTransform(Transforms[Index],false,nullptr,ETeleportType::TeleportPhysics);
        }
        if (RolledBack) ReleaseUnadopted();
        else { Core=Runtime; RetainedLease=Lease; Runtime->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::HandleCanonicalRelease); }
        Error=TEXT("Native body migration did not settle; source level remains resident."); Status=Error; return false;
    }
    Core=Runtime; RetainedLease=Lease; PreservedEntity=Binding->CanonicalEntityId;
    for (auto* Actor:Actors) MigratedActors.Add(Actor);
    Runtime->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::HandleCanonicalRelease);
    if (Pawn->GetLevel()!=World->PersistentLevel || Player->GetPawn()!=Pawn ||
        !Registry->Owns(PreservedEntity,&Receiver))
    { Error=TEXT("The preserved body lost its canonical native ownership before destination residency."); Status=Error; return false; }
    Status.Reset(); return true;
}
void UOGPersistentBodyHandoffComponent::HandleCanonicalRelease()
{
    // A migrated body cannot outlive the canonical entity/definition session.
    // Its normal EndPlay releases appearance, motion and body bindings first.
    for (int32 Index=MigratedActors.Num()-1;Index>=0;--Index)
        if (auto* Actor=MigratedActors[Index].Get(); Actor && Actor!=GetOwner()) Actor->Destroy();
    if (auto* Actor=GetOwner(); Actor && !Actor->IsActorBeingDestroyed()) Actor->Destroy();
    ReleaseSourceResidency();
}
void UOGPersistentBodyHandoffComponent::ReleaseSourceResidency()
{
    if (Core.IsValid())
    {
        Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
        if (RetainedLease.IsValid())
        {
            FString Error;
            if (auto* Host=Core->GetOptionalPackageHost(); Host && Host->Release(RetainedLease,Error)) RetainedLease.Invalidate();
            else { Status=TEXT("Persistent native body source residency could not release: ")+Error; return; }
        }
    }
    Core.Reset(); MigratedActors.Reset(); PreservedEntity={};
}
void UOGPersistentBodyHandoffComponent::EndPlay(const EEndPlayReason::Type Reason)
{ ReleaseSourceResidency(); Super::EndPlay(Reason); }
