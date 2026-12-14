#include "World/OGWorldExplorationPoint.h"
#include "World/OGWorldExplorationService.h"
#include "World/OGWorldConstructionComponent.h"
#include "World/OGWorldSimulationReceiver.h"
#include "World/OGCharacterWorldStateService.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "World/OGPackagedWorldSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"

UOGWorldExplorationPoint::UOGWorldExplorationPoint()
{
    PrimaryComponentTick.bCanEverTick=false;
    InitBoxExtent(FVector::ZeroVector);
    SetCollisionEnabled(ECollisionEnabled::QueryOnly); SetCollisionResponseToAllChannels(ECR_Ignore);
    SetCollisionResponseToChannel(ECC_Pawn,ECR_Overlap); SetGenerateOverlapEvents(true);
}
void UOGWorldExplorationPoint::BeginPlay()
{
    Super::BeginPlay(); OnComponentBeginOverlap.AddDynamic(this,&ThisClass::Entered); OnComponentEndOverlap.AddDynamic(this,&ThisClass::Departed);
    if (bArrivalPoint && bActivateOnOverlap && GetWorld())
        if (auto* Registry=GetWorld()->GetSubsystem<UOGWorldSimulationBodyRegistry>()) Registry->RegisterArrival(*this);
    if (bActivateOnOverlap)
    {
        TArray<AActor*> Overlapping; GetOverlappingActors(Overlapping,APawn::StaticClass());
        for (auto* Actor:Overlapping) ActivateFor(Actor);
    }
}
void UOGWorldExplorationPoint::EndPlay(const EEndPlayReason::Type Reason)
{
    if (GetWorld())
        if (auto* Registry=GetWorld()->GetSubsystem<UOGWorldSimulationBodyRegistry>()) Registry->ForgetArrival(*this);
    Super::EndPlay(Reason);
}
void UOGWorldExplorationPoint::Entered(UPrimitiveComponent*,AActor* Actor,UPrimitiveComponent*,int32,bool,const FHitResult&)
{
    if (const auto* Pawn=Cast<APawn>(Actor); Pawn && Pawn->IsPlayerControlled())
    { Review={}; ++ContactRevision; }
    if (bActivateOnOverlap) ActivateFor(Actor);
}

void UOGWorldExplorationPoint::Departed(UPrimitiveComponent*,AActor* Actor,UPrimitiveComponent*,int32)
{
    if (!IsValid(Actor) || !IsRegistered() || IsOverlappingActor(Actor) || !GetWorld()) return;
    if (const auto* Pawn=Cast<APawn>(Actor); Pawn && Pawn->IsPlayerControlled())
    { Review={}; ++ContactRevision; }
    const FVector Local=GetComponentTransform().InverseTransformPosition(Actor->GetActorLocation()); const FVector Extent=GetUnscaledBoxExtent();
    if (FMath::Abs(Local.X)<=Extent.X && FMath::Abs(Local.Y)<=Extent.Y && FMath::Abs(Local.Z)<=Extent.Z) return;
    auto* Game=GetWorld()->GetGameInstance(); auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Packages=Game?Game->GetSubsystem<UOGPackagedWorldSubsystem>():nullptr;
    auto* Receiver=Actor->FindComponentByClass<UOGWorldSimulationReceiver>(); auto* Bodies=GetWorld()->GetSubsystem<UOGWorldSimulationBodyRegistry>();
    auto* Library=UOGDefinitionLibrary::Get(); const auto* D=Library?Cast<UOGWorldExplorationDefinition>(Library->Resolve(UOGWorldExplorationDefinition::SystemId(),DefinitionId)):nullptr;
    if (!Core || !Core->IsCoreReady() || !Core->GetWorldStore() || Core->GetWorldStore()->IsWriteTransactionActive() || !D ||
        !Receiver || !Receiver->IsBodyActive() || !Bodies || !Bodies->Owns(Receiver->BoundContext.EntityId,Receiver) ||
        !Packages || !Packages->OwnsReadyActor(GetOwner(),Landmark.Site.IsValid()?Landmark.Site:D->OriginLocationId)) return;
    if (Landmark.Site.IsValid() && (!Construction.IsValid() || !Construction->OwnsLandmark(*this,true) ||
        LandmarkAction.Get()!=D)) return;
    FOGWorldExplorationService(*Core->GetWorldStore()).DepartNativeContact(Receiver->BoundContext.EntityId,DefinitionId,
        Landmark.Site.IsValid()?Landmark.Origin:D->OriginLocationId,Core->GetCanonicalWorldTick(),Status,Landmark.Site);
}

bool UOGWorldExplorationPoint::ActivateFor(AActor* Participant)
{ return ActivateNative(Participant,nullptr); }

bool UOGWorldExplorationPoint::ActivateNative(AActor* Participant,const FOGEntityId* PresentedOperation,
    const FOGEntityId* DispatchOwner)
{
    auto* World=GetWorld(); auto* Game=World?World->GetGameInstance():nullptr;
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Packages=Game?Game->GetSubsystem<UOGPackagedWorldSubsystem>():nullptr;
    auto* Bodies=World?World->GetSubsystem<UOGWorldSimulationBodyRegistry>():nullptr;
    auto* Receiver=IsValid(Participant)?Participant->FindComponentByClass<UOGWorldSimulationReceiver>():nullptr;
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Definition=Library?Cast<UOGWorldExplorationDefinition>(Library->Resolve(UOGWorldExplorationDefinition::SystemId(),DefinitionId)):nullptr;
    const FVector Extent=GetScaledBoxExtent();
    if (!World || !World->IsGameWorld() || !Core || !Core->IsCoreReady() || !Core->GetWorldStore() ||
        Core->GetWorldStore()->IsWriteTransactionActive() || !IsRegistered() || !Participant || Participant->GetWorld()!=World ||
        !IsOverlappingActor(Participant) || !Extent.IsFinite() || Extent.X<=0 || Extent.Y<=0 || Extent.Z<=0 ||
        !Definition || !Receiver || !Receiver->IsBodyActive() || !Bodies || !Bodies->Owns(Receiver->BoundContext.EntityId,Receiver))
    { Status=TEXT("Exploration needs the actual admitted point and its overlapping canonical body."); return false; }
    const bool Generated=Landmark.Site.IsValid();
    // AI path following can enter a box before its final measured checkpoint.
    // Its owning receiver will rejoin the paid ticket from stationary contact.
    if (!DispatchOwner && bArrivalPoint && Receiver->bHasAccepted && Receiver->Accepted.Passage.Operation.IsValid() &&
        Receiver->Accepted.Passage.Action==DefinitionId) return false;
    if (Generated && (!Construction.IsValid() || !Construction->OwnsLandmark(*this,true) ||
        !Construction->Source->ValidateResidency(Status) || LandmarkAction.Get()!=Definition ||
        (!bActivateOnOverlap && !PresentedOperation)))
    { Status=TEXT("This contact is no longer the reviewed landmark."); return false; }
    const auto Location=Generated?Landmark.Destination:(bArrivalPoint && Definition->DestinationLocationId.IsValid()?
        Definition->DestinationLocationId:Definition->OriginLocationId);
    if (!Packages || !Packages->OwnsReadyActor(GetOwner(),Generated?Landmark.Site:Location))
    { Status=TEXT("The exploration point is not part of this location's admitted World source."); return false; }
    UOGWorldSimulationLocationComponent* Frame=nullptr;
    if (!Receiver->ResolveUniqueLocationFrame(Location,Frame,Status) || !Frame || !Frame->IsRegistered()) return false;
    if (Generated && (!Frame->IsAvailableForWorldPlacement() || Frame->GetOwner()!=GetOwner() ||
        !Frame->GetComponentScale().Equals(FVector::OneVector)))
    { Status=TEXT("The destination frame is not part of this active geographic source."); return false; }
    const auto Actor=Receiver->BoundContext.EntityId; FOGWorldIndividualView Individual;
    const int64 Tick=Core->GetCanonicalWorldTick();
    if (!FOGCharacterWorldStateService(*Core->GetWorldStore()).ReadIndividual(Actor,Tick,Individual,Status) || !Individual.bAvailable) return false;
    FOGEntityId Owner=Individual.ContractRulerId.IsValid()?Individual.ContractRulerId:Actor;
    if (DispatchOwner)
    {
        bool Permitted=false;
        if (!PresentedOperation || !PresentedOperation->IsValid() || !bActivateOnOverlap || !bArrivalPoint ||
            Generated || Receiver->IsControlledPresence() ||
            !FOGCharacterWorldStateService(*Core->GetWorldStore()).CanCommandIndividual(*DispatchOwner,Actor,Tick,NAME_None,Permitted,Status) ||
            !Permitted) return false;
        Owner=*DispatchOwner;
    }
    if (const auto* Pawn=Cast<APawn>(Participant); Pawn && Pawn->IsPlayerControlled())
    {
        const auto* Session=Game->GetSubsystem<UOGGate12RulerSessionSubsystem>();
        if (!Pawn->IsLocallyControlled() || !Session || !Session->IsBoundToStoredRuler())
        { Status=TEXT("The actual local Ruler session is unavailable."); return false; }
        Owner=Session->BoundRulerId;
    }
    FOGEntityId Operation;
    const FVector Local=Frame->GetComponentTransform().InverseTransformPosition(Participant->GetActorLocation());
    if (!FOGWorldExplorationService(*Core->GetWorldStore()).AdmitNativeContact(Owner,Actor,DefinitionId,Location,Local,
        bArrivalPoint,Tick,Operation,Status,Core->GetOptionalPackageHost(),Generated?&Landmark:nullptr,PresentedOperation)) return false;
    ApproachTick=-1;
    Status=bArrivalPoint?TEXT("Actual arrival recorded."):TEXT("Exploration action admitted."); return true;
}
