#include "World/OGPackagedEcologySource.h"
#include "World/OGWorldConstructionComponent.h"
#include "World/OGWorldEntityPresentation.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGEcologySourceState.h"
#include "World/OGEcologyActivity.h"
#include "World/OGInventoryStorageService.h"
#include "World/OGSovereigntyService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGWorldExplorationService.h"
#include "World/OGPackagedWorldSubsystem.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/LexFromString.h"

namespace
{
UOGGameCoreSubsystem* GetEcologyCore(const UWorld* World)
{
    auto* Game=World ? World->GetGameInstance() : nullptr;
    auto* Core=Game ? Game->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    return Core && Core->IsCoreReady() && Core->GetWorldStore() && Core->GetWorldStore()->IsOpen() ? Core : nullptr;
}

bool IsAdmittedSourceActor(const AActor* Actor,const FOGEntityId& ExpectedLocation)
{
    if (const auto* Ecology=Cast<AOGPackagedEcologySource>(Actor))
        if (Ecology->SourceIdentity.ToString().StartsWith(TEXT("ecology:constructed/"),ESearchCase::CaseSensitive))
        {
            const auto* Authority=Ecology->GetConstructionAuthority();
            return Authority && Authority->OwnsRealizedEcologySource(Ecology,ExpectedLocation);
        }
    auto* World=Actor ? Actor->GetWorld() : nullptr;
    auto* Game=World ? World->GetGameInstance() : nullptr;
    auto* Packages=Game ? Game->GetSubsystem<UOGPackagedWorldSubsystem>() : nullptr;
    return Packages && Packages->OwnsReadyActor(Actor,ExpectedLocation);
}

template <typename FMatches>
bool HasDuplicateAdmittedSource(const AOGPackagedEcologySource* Actor,
    const FOGEntityId& ExpectedLocation,FMatches Matches)
{
    // Foreign or retiring level instances have no veto over an actual
    // admitted source. Duplicate claims inside the admitted level still fail.
    for (TActorIterator<AOGPackagedEcologySource> It(Actor->GetWorld());It;++It)
    {
        const auto* Candidate=*It;
        if (Candidate!=Actor && IsValid(Candidate) && Matches(Candidate) &&
            IsAdmittedSourceActor(Candidate,ExpectedLocation))
            return true;
    }
    return false;
}

bool IsOwnedActive(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGEntityId& Unit,int64 Tick,FString& Error)
{
    if (Unit==Ruler) return true;
    bool Commandable=false;
    if (!FOGCharacterWorldStateService(Store).CanCommandIndividual(Ruler,Unit,Tick,NAME_None,Commandable,Error)) return false;
    if (Commandable) return true;
    Error=TEXT("The collecting character is not an active owned participant.");
    return false;
}

bool SameReceipt(IOGWorldStore& Store,const FOGWorldEvent& Event,const FOGEntityId& Ruler,const FOGEntityId& Unit,
    const FString& Source,const FOGEntityId& SourceId,const UOGEcologyHarvestDefinition& Rule,FString& Error)
{
    TSharedPtr<FJsonObject> Payload;
    if (Event.EventType!=TEXT("ecology.source_harvested") || Event.PrimaryEntity!=Ruler ||
        !Event.RelatedEntities.Contains(SourceId) || !Event.RelatedEntities.Contains(Unit) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) || !Payload) return false;
    const auto Match=[&](const TCHAR* Key,const FString& Expected)
    { FString Value; return Payload->TryGetStringField(Key,Value) && Value==Expected; };
    const auto LinkedId=[&](const TCHAR* Key)
    {
        FString Value; FGuid Id;
        return Payload->TryGetStringField(Key,Value) && FGuid::Parse(Value,Id) && Id.IsValid() &&
            Event.RelatedEntities.Contains(FOGEntityId(Id));
    };
    return (!Rule.RewardItem.IsValid() || (LinkedId(TEXT("item_id")) && LinkedId(TEXT("container_id")) &&
        FOGInventoryStorageService::CheckHarvestItemOrigin(Store,Event,*Payload,Rule.RewardItem,Error))) &&
        Match(TEXT("source_id"),Source) && Match(TEXT("source_entity_id"),SourceId.ToString()) &&
        Match(TEXT("unit_id"),Unit.ToString()) && Match(TEXT("harvest_rule_id"),Rule.DefinitionId.ToString()) &&
        Match(TEXT("amount_exact"),LexToString(Rule.RewardAmount)) &&
        Match(TEXT("resource_id"),Rule.RewardResource.ToString()) &&
        Match(TEXT("item_definition_id"),Rule.RewardItem.ToString()) &&
        Match(TEXT("container_type_id"),Rule.RewardContainerType.ToString());
}
}

AOGPackagedEcologySource::AOGPackagedEcologySource()
{
    SourceMesh=CreateDefaultSubobject<UStaticMeshComponent>(TEXT("SourceMesh"));
    SetRootComponent(SourceMesh);
    PrimaryActorTick.bCanEverTick=true;
    // Technical projection refresh only; no ecology simulation runs here.
    PrimaryActorTick.TickInterval=.25f;
}

const UOGWorldConstructionComponent* AOGPackagedEcologySource::GetConstructionAuthority() const
{ return ConstructionAuthority.Get(); }

bool AOGPackagedEcologySource::HasAdmittedBinding(const FOGEntityId& Location) const
{ return IsInGameThread() && Location.IsValid() && IsAdmittedSourceActor(this,Location); }

const UOGEcologyHarvestDefinition* AOGPackagedEcologySource::ReadCanonicalBinding(FString& Error,FOGEntityId* OutLocation) const
{
    if (OutLocation) *OutLocation={};
    if (!IsInGameThread())
    { Error=TEXT("Ecology binding requires the native game thread."); return nullptr; }
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Rule=Library ? Cast<UOGEcologyHarvestDefinition>(Library->Resolve(
        UOGEcologyHarvestDefinition::SystemId(),HarvestDefinitionId)) : nullptr;
    auto* Core=GetEcologyCore(GetWorld()); FOGEntityId Location;
    if (!Core || !FOGEcologySourceState::IsQualifiedSource(SourceIdentity.ToString()) ||
        !Rule || !Rule->ValidateDefinition(Error) ||
        !Rule->ReadExactSite(*Core->GetWorldStore(),SourceIdentity.ToString(),Core->GetCanonicalWorldTick(),Location,Error) ||
        !HasAdmittedBinding(Location))
    {
        if (Error.IsEmpty()) Error=TEXT("The physical source has no exact admitted rule and canonical location binding.");
        return nullptr;
    }
    if (OutLocation) *OutLocation=Location;
    return Rule;
}
const UOGEcologyHarvestDefinition* AOGPackagedEcologySource::ReadBinding(FString& Error,FOGEntityId* OutLocation) const
{
    const auto* Rule=ReadCanonicalBinding(Error,OutLocation);
    if (!Rule || !IsValid(SourceMesh.Get()) || !SourceMesh->IsRegistered() || !SourceMesh->GetStaticMesh() ||
        Rule->SourceMesh.ToSoftObjectPath()!=FSoftObjectPath(SourceMesh->GetStaticMesh()))
    {
        if (Error.IsEmpty()) Error=TEXT("The physical source lacks its actual original harvest-contact mesh.");
        return nullptr;
    }
    return Rule;
}

bool AOGPackagedEcologySource::ResolveEcologyHit(const FHitResult& Hit,FString& OutSource,FString& Error) const
{
    OutSource.Reset(); Error.Reset();
    if (!IsInGameThread())
    { Error=TEXT("Ecology contact requires the native game thread."); return false; }
    UWorld* World=GetWorld();
    if (!World || !World->IsGameWorld() ||
        Hit.GetActor()!=this || Hit.GetComponent()!=SourceMesh ||
        !Hit.bBlockingHit || !Hit.ImpactPoint.IsFinite() || !GetActorEnableCollision() || !SourceMesh ||
        !SourceMesh->Bounds.GetBox().ExpandBy(25.).IsInsideOrOn(Hit.ImpactPoint))
    { Error=TEXT("No current admitted physical ecology hit."); return false; }
    FOGEntityId Location;
    const auto* Rule=ReadBinding(Error,&Location);
    auto* Core=GetEcologyCore(World);
    if (!Rule || !Core || Core->GetWorldStore()->IsWriteTransactionActive()) return false;
    if (HasDuplicateAdmittedSource(this,Location,
        [&](const AOGPackagedEcologySource* Candidate){return Candidate->SourceIdentity==SourceIdentity;}))
    { Error=TEXT("Two admitted actors claim the same exact ecology source."); return false; }
    FOGEcologySourceState State;
    const FString Id=SourceIdentity.ToString();
    bool Found=false; FOGLocationRecord Place;
    auto& Store=*Core->GetWorldStore();
    if (!Store.TryReadLocation(Location,Found,Place,Error) || !Found || !Place.bPhysicallyAccessible ||
        Place.LatestGeometryWorldTick>Core->GetCanonicalWorldTick() ||
        !State.Read(Store,Id,Error) || !State.RequirePopulationStateAt(Core->GetCanonicalWorldTick(),Error) ||
        (ConstructedLocation.IsValid() && !State.bReadFound) || State.bRemoved ||
        (Activity && !Activity->Current(State)) ||
        (State.Location.IsValid() && (State.Location!=Location || State.HarvestRule!=Rule->DefinitionId))) return false;
    OutSource=Id;
    return true;
}

bool AOGPackagedEcologySource::CommitEcologyHarvest(const FString& Source,const UOGEcologyHarvestDefinition& Rule,
    const FOGEntityId& Ruler,const FOGEntityId& Unit,const FOGEntityId& Request,const FOGEcologyPhysicalContactAuthority& Contact,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread())
    { Error=TEXT("Ecology harvest requires the native game thread."); return false; }
    auto* World=GetWorld();
    auto* Core=GetEcologyCore(World);
    auto* Game=World ? World->GetGameInstance() : nullptr;
    const auto* Session=Game ? Game->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    FOGEntityId Location;
    if (!World || !World->IsGameWorld() ||
        !Core || !Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=Ruler ||
        !Unit.IsValid() || !Request.IsValid() || Source!=SourceIdentity.ToString() || ReadBinding(Error,&Location)!=&Rule)
    { if (Error.IsEmpty()) Error=TEXT("The selected source or local World authority changed."); return false; }
    if (HasDuplicateAdmittedSource(this,Location,
        [&](const AOGPackagedEcologySource* Candidate){return Candidate->SourceIdentity==SourceIdentity;}))
    { Error=TEXT("Two admitted actors claim the same exact ecology source."); return false; }

    const auto& Hit=Contact.GetHit();
    if (!Hit.bBlockingHit || Hit.GetActor()!=this || Hit.GetComponent()!=SourceMesh || !Hit.ImpactPoint.IsFinite())
    { Error=TEXT("An ecological harvest needs the actual admitted mesh hit."); return false; }
    auto& Store=*Core->GetWorldStore();
    const int64 Tick=Core->GetCanonicalWorldTick();
    if (Tick<0 || Store.IsWriteTransactionActive() || !Store.BeginTransaction(Error)) return false;
    const auto Rollback=[&]() { FString Ignored; Store.RollbackTransaction(Ignored); return false; };
    FOGEcologySourceState State;
    if (!State.Read(Store,Source,Error)) return Rollback();
    bool Found=false; FOGWorldEvent Previous;
    if (!Store.TryReadWorldEvent(Request,Found,Previous,Error)) return Rollback();
    if (Found)
    {
        if (!SameReceipt(Store,Previous,Ruler,Unit,Source,State.Id,Rule,Error))
        { Error=TEXT("The harvest request belongs to a different committed action."); return Rollback(); }
        if (!Store.CommitTransaction(Error)) return Rollback();
        RefreshCanonicalPresence();
        return true;
    }
    if (!State.RequirePopulationStateAt(Tick,Error)) return Rollback();
    if (State.IsQuantified() && State.OccupationEpoch!=Contact.GetSelectedOccupation())
    { Error=TEXT("The selected population was replaced before physical contact."); return Rollback(); }
    FOGEntityId CurrentLocation;
    if (!Rule.ReadExactSite(Store,Source,Tick,CurrentLocation,Error) || CurrentLocation!=Location) return Rollback();
    bool LocationFound=false,Known=false; FOGLocationRecord Place;
    if (!Store.TryReadLocation(Location,LocationFound,Place,Error) ||
        !State.IsKnownTo(Store,Ruler,Tick,Known,Error) || !IsOwnedActive(Store,Ruler,Unit,Tick,Error)) return Rollback();
    if (!LocationFound || !Place.bPhysicallyAccessible || Place.LatestGeometryWorldTick>Tick || !Known || State.bRemoved || State.Location!=Location || State.HarvestRule!=Rule.DefinitionId)
    { Error=TEXT("The surveyed source is depleted or its exact binding changed."); return Rollback(); }
    FString Unmet;
    if (!Rule.ReadQualification(Store,Ruler,Unit,Tick,Unmet,Error)) return Rollback();
    if (Unmet.IsEmpty() && !Rule.ReadSourceQualification(Store,Source,Ruler,Unit,Tick,false,Unmet,Error,Core->GetOptionalPackageHost())) return Rollback();
    if (!Unmet.IsEmpty()) { Error=MoveTemp(Unmet); return Rollback(); }
    auto Payload=MakeShared<FJsonObject>();
    if (Activity && !Activity->Witness(State,Hit,Payload,Error)) return Rollback();
    FOGEntityId Item,Compartment;
    if (Rule.RewardItem.IsValid())
    {
        if (!FOGInventoryStorageService(Store).AcquireStowedItem(Ruler,Unit,Rule.RewardItem,
            Rule.RewardContainerType,static_cast<int32>(Rule.RewardAmount),Tick,Request,Item,Compartment,Error)) return Rollback();
    }
    else
    {
        bool BalanceFound=false; int64 Balance=0;
        if (!Store.TryReadResourceBalance(Ruler,Rule.RewardResource,BalanceFound,Balance,Error, Tick)) return Rollback();
        if (!BalanceFound) Balance=0;
        if (Balance<0 || Balance>MAX_int64-Rule.RewardAmount)
        { Error=TEXT("The canonical resource quantity would overflow."); return Rollback(); }
        if (!Store.SetResourceBalance(Ruler,Rule.RewardResource,Balance+Rule.RewardAmount,Error, Tick)) return Rollback();
    }
    const int64 MembersBefore=State.Count,EnergyBefore=State.Energy;
    if (!State.Write(Store,true,Tick,Error)) return Rollback();
    State.DescribeChange(Payload,MembersBefore,EnergyBefore);
    Payload->SetStringField(TEXT("source_id"),Source);
    Payload->SetStringField(TEXT("source_entity_id"),State.Id.ToString());
    Payload->SetStringField(TEXT("unit_id"),Unit.ToString());
    Payload->SetStringField(TEXT("harvest_rule_id"),Rule.DefinitionId.ToString());
    Payload->SetStringField(TEXT("amount_exact"),LexToString(Rule.RewardAmount));
    Payload->SetStringField(TEXT("resource_id"),Rule.RewardResource.ToString());
    Payload->SetStringField(TEXT("item_definition_id"),Rule.RewardItem.ToString());
    Payload->SetStringField(TEXT("container_type_id"),Rule.RewardContainerType.ToString());
    FOGWorldEvent Event;
    Event.EventId=Request; Event.EventType=TEXT("ecology.source_harvested");
    Event.WorldTick=Tick; Event.PrimaryEntity=Ruler;
    Event.RelatedEntities={State.Id,Location}; Event.RelatedEntities.AddUnique(Unit);
    if (Item.IsValid())
    {
        Event.RelatedEntities.AddUnique(Item); Event.RelatedEntities.AddUnique(Compartment);
        Payload->SetStringField(TEXT("harvest_stock_origin"),TEXT("v1"));
        Payload->SetStringField(TEXT("item_id"),Item.ToString());
        Payload->SetStringField(TEXT("container_id"),Compartment.ToString());
    }
    Event.bChronicleEligible=true;
    if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Event.PayloadJson)) ||
        !Store.AppendWorldEvent(Event,Error) ||
        !FOGWorldExplorationService(Store).ObserveEcologyReceipt(Event.EventId,Tick,Error,Core->GetOptionalPackageHost()) ||
        !Store.CommitTransaction(Error)) return Rollback();
    RefreshCanonicalPresence();
    return true;
}

void AOGPackagedEcologySource::BeginPlay()
{
    Super::BeginPlay();
    if (auto* Library=UOGDefinitionLibrary::Get())
        DefinitionHandle=Library->OnDefinitionsChanged.AddUObject(this,&ThisClass::DefinitionsChanged);
    ObserveRuntime(); RefreshCanonicalPresence();
}
void AOGPackagedEcologySource::EndPlay(const EEndPlayReason::Type Reason)
{
    if (auto* Library=UOGDefinitionLibrary::Get()) Library->OnDefinitionsChanged.Remove(DefinitionHandle);
    if (SourceFeed) SourceFeed->Remove(SourceHandle);
    if (LocationFeed) LocationFeed->Remove(LocationHandle);
    SourceFeed.Reset(); LocationFeed.Reset();
    if (ObservedCore.IsValid()) ObservedCore->OnCanonicalRuntimeReleasing.Remove(RuntimeHandle);
    ObservedCore.Reset(); Super::EndPlay(Reason);
}
void AOGPackagedEcologySource::ReleaseRuntime()
{
    bPresenceDirty=true; SetActorEnableCollision(false); SetActorHiddenInGame(true);
    if (ConstructedLocation.IsValid() && SourceMesh) SourceMesh->SetCanEverAffectNavigation(false);
}
void AOGPackagedEcologySource::Invalidate(const TArray<FOGWorldEvent>& Events)
{
    // A surviving population must not visibly vanish and reappear every
    // upkeep interval. A new revision cannot settle a hit until the next
    // canonical read. Actual vacancy or unknown changes retire immediately.
    if (Activity && !Events.IsEmpty())
    {
        const auto Known=FOGEcologySourceState::SourceId(SourceIdentity.ToString());
        bool Surviving=true;
        for (const auto& Event:Events)
        {
            TSharedPtr<FJsonObject> P; FString Remaining; int64 Count=0;
            if (Event.EventType!=TEXT("ecology.population_changed") || Event.PrimaryEntity!=Known ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),P) ||
                !P || !P->TryGetStringField(TEXT("population_after_exact"),Remaining) ||
                !LexTryParseString(Count,*Remaining) || Count<=0 || LexToString(Count)!=Remaining)
            { Surviving=false; break; }
        }
        if (Surviving) { bPresenceDirty=true; return; }
    }
    ReleaseRuntime();
}
void AOGPackagedEcologySource::DefinitionsChanged(int64)
{
    ObservedLocation=FOGEntityId(); ReleaseRuntime();
}
void AOGPackagedEcologySource::ObserveRuntime()
{
    auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    auto* Current=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    if (Current!=ObservedCore.Get())
    {
        if (SourceFeed) SourceFeed->Remove(SourceHandle);
        if (LocationFeed) LocationFeed->Remove(LocationHandle);
        SourceFeed.Reset(); LocationFeed.Reset(); ObservedLocation=FOGEntityId();
        if (ObservedCore.IsValid()) ObservedCore->OnCanonicalRuntimeReleasing.Remove(RuntimeHandle);
        ObservedCore=Current; ReleaseRuntime();
        if (Current)
        {
            RuntimeHandle=Current->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::ReleaseRuntime);
            if (FOGEcologySourceState::IsQualifiedSource(SourceIdentity.ToString()))
            {
                SourceFeed=Current->GetEntityEventFeed(FOGEcologySourceState::SourceId(SourceIdentity.ToString()));
                SourceHandle=SourceFeed->AddUObject(this,&ThisClass::Invalidate);
            }
        }
    }
    if (!Current || ObservedLocation.IsValid()) return;
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Rule=Library?Cast<UOGEcologyHarvestDefinition>(Library->Resolve(
        UOGEcologyHarvestDefinition::SystemId(),HarvestDefinitionId)):nullptr;
    FOGEntityId Location; FString Error;
    auto* Store=Current->GetWorldStore();
    if (!Current->IsCoreReady() || !Store || Store->IsWriteTransactionActive() || !Rule ||
        !Rule->ReadExactSite(*Store,SourceIdentity.ToString(),Current->GetCanonicalWorldTick(),Location,Error) ||
        !Location.IsValid()) return;
    if (LocationFeed) LocationFeed->Remove(LocationHandle);
    ObservedLocation=Location; LocationFeed=Current->GetEntityEventFeed(Location);
    LocationHandle=LocationFeed->AddUObject(this,&ThisClass::Invalidate);
}
void AOGPackagedEcologySource::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds); ObserveRuntime();
    const auto* Projection=FindComponentByClass<UOGWorldEntityPresentationComponent>();
    const bool Ready=Projection && Projection->IsPresentationReady();
    if (Ready!=bProjectionWasReady) { bProjectionWasReady=Ready; bPresenceDirty=true; }
    if (bPresenceDirty) RefreshCanonicalPresence();
    if (Activity && !bPresenceDirty && GetActorEnableCollision() && ObservedCore.IsValid())
    {
        // A sweep may synchronously trigger native teardown. Retain only
        // the non-UObject sample state until that call has returned.
        const auto Current=Activity;
        if (!Current->Step(*this,*ObservedCore.Get()) && IsValid(this) && !IsActorBeingDestroyed()) ReleaseRuntime();
    }
}
void AOGPackagedEcologySource::RefreshCanonicalPresence()
{
    FString Error;
    auto* Core=GetEcologyCore(GetWorld());
    FOGEntityId Location;
    const auto* Rule=ReadCanonicalBinding(Error,&Location);
    bool Available=false,CanonicalReady=false;
    if (Core && Rule && !Core->GetWorldStore()->IsWriteTransactionActive())
    {
        FOGEcologySourceState State;
        bool Found=false; FOGLocationRecord Place;
        auto& Store=*Core->GetWorldStore();
        CanonicalReady=Store.TryReadLocation(Location,Found,Place,Error) && Found && Place.bPhysicallyAccessible &&
            Place.LatestGeometryWorldTick<=Core->GetCanonicalWorldTick() &&
            State.Read(Store,SourceIdentity.ToString(),Error) && State.RequirePopulationStateAt(Core->GetCanonicalWorldTick(),Error) &&
            (!ConstructedLocation.IsValid() || State.bReadFound) &&
            (!State.Location.IsValid() || (State.Location==Location && State.HarvestRule==Rule->DefinitionId));
        Available=CanonicalReady && !State.bRemoved;
        if (Available && Activity)
        {
            const auto* Authority=GetConstructionAuthority();
            const auto* Root=SourceMesh?SourceMesh->GetAttachParent():nullptr;
            if (!Authority || !IsValid(Root) || SourceMesh->IsSimulatingPhysics() ||
                !Activity->Admit(State,*Authority,Root->GetComponentTransform(),SourceMesh->GetComponentLocation()))
            { Available=false; CanonicalReady=false; }
        }
    }
    const bool bContactReady=Available && ReadBinding(Error);
    const auto* Projection=FindComponentByClass<UOGWorldEntityPresentationComponent>();
    if (Projection)
    {
        const bool Ready=CanonicalReady && Projection->IsPresentationReady() && Rule &&
            Projection->OwnsEcologySource(SourceIdentity,HarvestDefinitionId,Location);
        SetActorHiddenInGame(!Ready);
        // Source-authored depleted remnants may still have real collision;
        // the harvest provider separately requires its original mesh and an
        // available canonical population member on every actual contact.
        SetActorEnableCollision(Ready && (!Available || bContactReady));
    }
    else
    {
        SetActorHiddenInGame(!bContactReady); SetActorEnableCollision(bContactReady);
    }
    if (ConstructedLocation.IsValid() && SourceMesh)
        SourceMesh->SetCanEverAffectNavigation(bConstructionAffectsNavigation && GetActorEnableCollision());
    // Native package readiness has no canonical receipt; keep retrying while
    // admission is unavailable. Resident sources refresh only on actual events.
    // A non-projected original mesh can register after the canonical
    // location is ready; retry that missing native contact, not the reward.
    bPresenceDirty=!CanonicalReady || (Available && !bContactReady && !Projection);
}
