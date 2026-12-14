#include "Objects/OGObjectOfferDefinition.h"
#include "Objects/OGObjectActionService.h"
#include "Objects/OGStandingSupplyProfile.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Combat/OGTurnBattle.h"
#include "GameFramework/PlayerController.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "World/OGStartingRegionPresentation.h"
#include "World/OGWorldModeInterfaces.h"
#include "World/OGWorldSimulationReceiver.h"
#include "UObject/StrongObjectPtr.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

bool UOGObjectOfferDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("object_offers") || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || Offers.IsEmpty())
    { Error=TEXT("An object offer set requires sourced allocations."); return false; }
    TSet<FOGContentId> Actions,Publications;
    for (const auto& Offer:Offers)
    {
        if (!Offer.ActionId.IsValid() || !Offer.PublicationId.IsValid() || Actions.Contains(Offer.ActionId) ||
            Publications.Contains(Offer.PublicationId) || Offer.RemainingUses < -1 || Offer.OpensTick<0 ||
            (Offer.ClosesTick!=-1 && Offer.ClosesTick<=Offer.OpensTick))
        { Error=TEXT("Offer allocations need distinct real action/publication IDs and explicit count/time bounds."); return false; }
        Actions.Add(Offer.ActionId); Publications.Add(Offer.PublicationId);
    }
    TSet<FOGContentId> RestockIds;
    TSet<FString> StockKeys;
    for (const auto& Rule:RestockRules)
    {
        const auto* Offer=Offers.FindByPredicate([&](const auto& Row){return Row.ActionId==Rule.OfferActionId;});
        const FString StockKey=Rule.ObjectId.ToString()+TEXT("|")+Rule.RankId.ToString()+TEXT("|")+Rule.QualityId.ToString();
        if (!Offer || Offer->RemainingUses!=-1 || !Rule.RestockId.IsValid() || RestockIds.Contains(Rule.RestockId) ||
            StockKeys.Contains(StockKey) || !Rule.SupplierId.IsValid() || Rule.SupplierKind.IsNone() ||
            Rule.SupplierKind==TEXT("ruler") || !Rule.RouteId.IsValid() || !Rule.ObjectId.IsValid() ||
            (!Rule.RankId.IsEmpty() && !Rule.RankId.IsValid()) || (!Rule.QualityId.IsEmpty() && !Rule.QualityId.IsValid()) ||
            Rule.MaximumOnHand<=0 || Rule.MaximumPerDelivery<=0 || Rule.MaximumPerDelivery>Rule.MaximumOnHand ||
            Rule.DeliveryIntervalTicks<=0 || Rule.RouteLoadPerItem.GetSign()<=0)
        { Error=TEXT("Restock needs distinct exact stock, an open-ended stock-backed offer, source, route, load and delivery bounds."); return false; }
        RestockIds.Add(Rule.RestockId); StockKeys.Add(StockKey);
    }
    return true;
}
void UOGObjectOfferDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Offer:Offers)
    { FOGDefinitionReference Ref; Ref.System=TEXT("object_action"); Ref.Id=Offer.ActionId; Out.Add(Ref); }
}
bool UOGObjectOfferDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    for (const auto& Offer:Offers)
    {
        const auto* Action=Cast<UOGObjectActionDefinition>(Resolve(TEXT("object_action"),Offer.ActionId));
        if (!Action || !Action->UsesCounterparty())
        { Error=TEXT("Offer allocation must reference an installed counterparty action."); return false; }
    }
    for (const auto& Rule:RestockRules)
    {
        const auto* Action=Cast<UOGObjectActionDefinition>(Resolve(TEXT("object_action"),Rule.OfferActionId));
        if (!Action || Action->Kind!=EOGObjectActionKind::Exchange || !Action->Inputs.ContainsByPredicate([&](const auto& Input)
            { return Input.From==EOGObjectActionParty::Counterparty && Input.Disposition==EOGObjectInputDisposition::Transfer &&
                Input.ObjectId==Rule.ObjectId && Input.RankId==Rule.RankId && Input.QualityId==Rule.QualityId &&
                Input.InstanceCount<=Rule.MaximumOnHand; }))
        { Error=TEXT("Restock must supply the exact physical stock sold by an authored exchange."); return false; }
    }
    return true;
}
UOGObjectOfferDefinitionReceiver::UOGObjectOfferDefinitionReceiver()
{
    AcceptedSystem=TEXT("object_offers"); ExclusiveChannels.Add(TEXT("economy.object_offers"));
    PrimaryComponentTick.bCanEverTick=true; PrimaryComponentTick.bStartWithTickEnabled=false;
    PrimaryComponentTick.TickInterval = .25f;
}
bool UOGObjectOfferDefinitionReceiver::PrepareDefinition_Implementation(
    UDataAsset* Asset,const FOGDefinitionBindingContext& Context,FString& Error)
{
    auto* Definition=Cast<UOGObjectOfferDefinition>(Asset); auto* Library=UOGDefinitionLibrary::Get();
    if (Prepared || !Definition || !Definition->ValidateDefinition(Error) || !Library) return false;
    for (const auto& Offer:Definition->Offers)
    {
        const auto* Action=Cast<UOGObjectActionDefinition>(Library->Resolve(TEXT("object_action"),Offer.ActionId));
        if (!Action || Action->CounterpartyEntityKind!=Context.EntityKind)
        { Error=TEXT("Object offer set is incompatible with this real canonical entity kind."); return false; }
    }
    Prepared=Definition; return true;
}
void UOGObjectOfferDefinitionReceiver::ActivateDefinition_Implementation()
{ if (Prepared) SetComponentTickEnabled(true); }
void UOGObjectOfferDefinitionReceiver::ReleaseDefinition_Implementation()
{
    SetComponentTickEnabled(false);
    Prepared = nullptr;
    bOffersPublished = false;
    ActiveWorldOfferLease.Invalidate();
    WorldInteractionError.Reset();
    WorldFeedbackUntil = 0.0;
}
void UOGObjectOfferDefinitionReceiver::TickComponent(float Delta,ELevelTick Tick,FActorComponentTickFunction* Function)
{
    Super::TickComponent(Delta,Tick,Function);
    if (!Prepared)
    {
        SetComponentTickEnabled(false);
        return;
    }
    auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    if (!Core || !Core->IsCoreReady() || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive())
    {
        Status = TEXT("Waiting for canonical offer publication.");
        return;
    }

    const auto* Network=Cast<UOGStandingSupplyProfile>(Prepared.Get());
    auto* Execution=Core->GetWorldStrategicRuntime();
    if (Network && !Execution) { Status=TEXT("Waiting for the market's canonical lifecycle."); return; }
    SetComponentTickEnabled(false);
    FString Error;
    const FOGEntityId Merchant=BoundContext.EntityId;
    const TStrongObjectPtr<UOGObjectOfferDefinition> Exact(Prepared.Get());
    // Install provider registrations with the publication, not from Browse.
    // A residency release after this commit retires only the UI lease.
    const bool Published=Network?Execution->ExecuteGameplayAction(
        [&](int64 At,const FOGWorldStrategicEffectExecutor&,FString& Failure)
        {
            return Prepared.Get()==Exact.Get() && BoundContext.EntityId==Merchant &&
                FOGObjectActionService(*Store).PublishOffers(*Exact.Get(),Merchant,At,Failure);
        },Error):FOGObjectActionService(*Store).PublishOffers(*Prepared, BoundContext.EntityId,
            Core->GetCanonicalWorldTick(), Error);
    if (!IsValid(this) || Prepared.Get()!=Exact.Get() || BoundContext.EntityId!=Merchant) return;
    if (!Published)
    {
        Status = Error.IsEmpty() ? TEXT("Installed offer profile is unavailable.") : Error;
        UE_LOG(LogTemp, Warning, TEXT("%s"), *Status);
        return;
    }
    bOffersPublished = true;
    ActiveWorldOfferLease = FGuid::NewGuid();
    Status.Reset();
}

UOGObjectOfferDefinitionReceiver* UOGObjectOfferDefinitionReceiver::FindWorldInteraction(
    AActor* Target, const AOGWorldPrototypeCharacter* Interactor)
{
    if (!IsValid(Target) || !IsValid(Interactor) || Target == Interactor ||
        Target->GetWorld() != Interactor->GetWorld() || Target->IsActorBeingDestroyed() ||
        Target->IsHidden()) return nullptr;

    auto* Receiver = Target->FindComponentByClass<UOGObjectOfferDefinitionReceiver>();
    if (!Receiver || !Receiver->bOffersPublished || !Receiver->Prepared ||
        !Receiver->BoundContext.EntityId.IsValid() || !Interactor->IsLocallyControlled() ||
        !Interactor->IsFoundationWorldInputAllowed()) return nullptr;

    if (Target->GetClass()->ImplementsInterface(UOGWorldInteractable::StaticClass()) &&
        (Receiver->Prepared->WorldInteractionPrompt.IsEmpty() ||
         !IOGWorldInteractable::Execute_CanInteract(Target, const_cast<AOGWorldPrototypeCharacter*>(Interactor))))
        return nullptr;

    const auto* PC = Cast<APlayerController>(Interactor->GetController());
    const auto* Hud = PC ? Cast<AOGWorldPresentationHud>(PC->GetHUD()) : nullptr;
    const auto* Game = Target->GetGameInstance();
    const auto* Core = Game ? Game->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    const auto* Session = Game ? Game->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    const auto* Battle = Core ? Core->GetOwnedLuminousTurnBattle() : nullptr;
    if (!Hud || !Hud->IsGate12NativeRulerUMGEnabled() || !Core || !Core->IsCoreReady() ||
        !Session || !Session->IsBoundToStoredRuler() ||
        (Battle && Battle->GetState().Status == EOGTurnBattleStatus::Running))
        return nullptr;
    return Receiver;
}

FText UOGObjectOfferDefinitionReceiver::GetWorldInteractionPrompt() const
{
    return Prepared && !Prepared->WorldInteractionPrompt.IsEmpty()
        ? Prepared->WorldInteractionPrompt
        : NSLOCTEXT("NoWorldObjectOffers", "BrowseOffers", "Browse offers");
}

FText UOGObjectOfferDefinitionReceiver::GetWorldInteractionFeedback() const
{
    return GetWorld() && GetWorld()->GetTimeSeconds() < WorldFeedbackUntil
        ? FText::FromString(WorldInteractionError) : FText::GetEmpty();
}

bool UOGObjectOfferDefinitionReceiver::ReadActiveWorldOfferLease(
    const FOGEntityId& Counterparty, FGuid& OutLease, FOGEntityId* OutResidentSite) const
{
    OutLease.Invalidate();
    if (OutResidentSite) *OutResidentSite = FOGEntityId();
    const AActor* Source = GetOwner();
    if (!IsInGameThread() || !IsRegistered() || !IsValid(Source) || Source->IsActorBeingDestroyed() || Source->IsHidden() ||
        !bOffersPublished || !ActiveWorldOfferLease.IsValid() || !IsValid(Prepared.Get()) ||
        BoundDefinition.Get() != Prepared.Get() || !Counterparty.IsValid() || BoundContext.EntityId != Counterparty)
        return false;
    // A configured resident can leave, become absent or lose its exact
    // body while the offer component remains alive and allocated.
    if (const auto* Body = Source->FindComponentByClass<UOGWorldSimulationReceiver>();
        Body && !Body->IsControlledPresence())
    {
        FOGWorldPresenceRecord Resident;
        FString Error;
        if (!Body->TryReadResidentNpcPresence(Resident,Error) || Resident.EntityId != Counterparty ||
            !Resident.LocationId.IsValid())
            return false;
        if (OutResidentSite) *OutResidentSite = Resident.LocationId;
    }
    OutLease = ActiveWorldOfferLease;
    return true;
}

bool UOGObjectOfferDefinitionReceiver::HasActiveWorldOfferAction(const FOGEntityId& Counterparty,
    const FGuid& ExpectedLease, const FOGContentId& ActionId) const
{
    FGuid CurrentLease;
    return ActionId.IsValid() && ReadActiveWorldOfferLease(Counterparty, CurrentLease) && CurrentLease == ExpectedLease &&
        Prepared->Offers.ContainsByPredicate([&](const auto& Offer) { return Offer.ActionId == ActionId; });
}

bool UOGObjectOfferDefinitionReceiver::MatchesActiveWorldOfferQuote(const FOGEntityId& Counterparty,
    const FGuid& ExpectedLease, const FOGContentId& ActionId, const FString& OfferStateJson) const
{
    if (!HasActiveWorldOfferAction(Counterparty,ExpectedLease,ActionId)) return false;
    TSharedPtr<FJsonObject> Quote;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(OfferStateJson),Quote) || !Quote) return false;
    const auto* Spec=Prepared->Offers.FindByPredicate([&](const auto& Offer) { return Offer.ActionId==ActionId; });
    if (!Spec) return false;
    if (!Quote->HasField(TEXT("publication_event_id")))
    {
        auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
        auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        auto* Store=Core?Core->GetWorldStore():nullptr;
        return Store && Store->IsOpen() && FOGObjectActionService(*Store).MatchesLegacyAuthoredOfferQuote(Counterparty,*Spec,OfferStateJson,
            Core->GetCanonicalWorldTick());
    }
    const FOGEntityId ExpectedId=FOGObjectActionService::AuthoredPublicationId(Counterparty,Spec->PublicationId,ActionId);
    FString ClaimedId;
    return Quote->TryGetStringField(TEXT("publication_event_id"),ClaimedId) && ClaimedId==ExpectedId.ToString();
}

bool UOGObjectOfferDefinitionReceiver::OpenFromWorldInteraction(
    AOGWorldPrototypeCharacter& Interactor, FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || FindWorldInteraction(GetOwner(), &Interactor) != this ||
        Interactor.GetContextInteractableForHud() != GetOwner())
    {
        Error = TEXT("This merchant or station is outside the current World interaction.");
        return false;
    }

    auto* PC = Cast<APlayerController>(Interactor.GetController());
    auto* Hud = PC ? Cast<AOGWorldPresentationHud>(PC->GetHUD()) : nullptr;
    auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    const FOGEntityId Counterparty=BoundContext.EntityId;
    FGuid Lease,AfterRestock;
    const bool Admitted=ReadActiveWorldOfferLease(Counterparty,Lease);
    const TStrongObjectPtr<UOGObjectOfferDefinition> ExactProfile(Admitted?Prepared.Get():nullptr);
    auto* Execution=Core?Core->GetWorldStrategicRuntime():nullptr;
    const bool Ready=Store && ExactProfile.IsValid() && Execution && Execution->ExecuteGameplayAction(
        [&](int64 Tick,const FOGWorldStrategicEffectExecutor&,FString& Failure)
        { return FOGObjectActionService(*Store).RestockOffers(*ExactProfile.Get(),Counterparty,Tick,Failure); },Error);
    if (!Ready || !ReadActiveWorldOfferLease(Counterparty,AfterRestock) || AfterRestock!=Lease ||
        !IsValid(Hud) || !Hud->ShowNativeObjectOffers(Counterparty, this, Error))
    {
        if (Error.IsEmpty()) Error = TEXT("The native offers screen is unavailable.");
        WorldInteractionError = Error;
        if (const auto* World=GetWorld()) WorldFeedbackUntil = World->GetTimeSeconds() + 5.0;
        return false;
    }
    WorldInteractionError.Reset();
    WorldFeedbackUntil = 0.0;
    return true;
}
