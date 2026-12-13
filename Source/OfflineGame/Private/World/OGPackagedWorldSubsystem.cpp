#include "World/OGPackagedWorldSubsystem.h"
#include "World/OGWorldRegionManifest.h"
#include "World/OGWorldSimulationReceiver.h"
#include "World/OGWorldConstructionComponent.h"
#include "World/OGPersistentBodyHandoff.h"
#include "World/OGCharacterWorldStateService.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGOptionalPackageHost.h"
#include "Persistence/OGWorldStore.h"
#include "Engine/LevelStreamingDynamic.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Kismet/GameplayStatics.h"
#include "Containers/Ticker.h"

void UOGPackagedWorldSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    Core=Collection.InitializeDependency<UOGGameCoreSubsystem>();
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::OnCanonicalRuntimeReleasing);
    ResidencyTicker=FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this,&ThisClass::PollResidency));
}
void UOGPackagedWorldSubsystem::Deinitialize()
{
    FString Error;
    FTSTicker::GetCoreTicker().RemoveTicker(ResidencyTicker); ResidencyTicker.Reset();
    if (!ReleaseRegionInternal(true,Error)) UE_LOG(LogTemp,Error,TEXT("World residency retained: %s"),*Error);
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    Core.Reset();
    Super::Deinitialize();
}
void UOGPackagedWorldSubsystem::OnCanonicalRuntimeReleasing()
{
    FString Error;
    if (!ReleaseRegionInternal(true,Error)) UE_LOG(LogTemp,Error,TEXT("Canonical release could not release World residency: %s"),*Error);
}
bool UOGPackagedWorldSubsystem::PollResidency(float)
{
    if (bRegionReleasePending && !bReleasing)
    {
        FString Error;
        // Native unload is polled independently of canonical World time. No
        // new simulation tick, caller retry loop or synchronous frame stall.
        ReleaseRegionInternal(false,Error);
    }
    return true;
}
EOGPackagedWorldLoadState UOGPackagedWorldSubsystem::GetLoadState() const
{
    return ReadLoadProgress().State;
}
FOGPackagedWorldLoadProgress UOGPackagedWorldSubsystem::ReadLoadProgress() const
{
    FOGPackagedWorldLoadProgress Progress;
    if (IsValid(StreamingLevel) && StreamingLevel->GetLevelStreamingState()==ELevelStreamingState::FailedToLoad)
    { Progress.State=EOGPackagedWorldLoadState::Unavailable; return Progress; }
    if (bRegionReleasePending || bReleasing)
    { Progress.State=EOGPackagedWorldLoadState::Releasing; return Progress; }
    if (!Lease.IsValid() && !IsValid(StreamingLevel)) return Progress;
    Progress.bContentAdmitted=HasAdmittedRegion(GetWorld());
    if (!Progress.bContentAdmitted)
    { Progress.State=EOGPackagedWorldLoadState::Unavailable; return Progress; }
    Progress.bLocationLoaded=StreamingLevel->IsLevelLoaded();
    if (!Progress.bLocationLoaded)
    { Progress.State=EOGPackagedWorldLoadState::Loading; return Progress; }
    Progress.bSceneVisible=StreamingLevel->IsLevelVisible();
    if (!Progress.bSceneVisible)
    { Progress.State=EOGPackagedWorldLoadState::MakingVisible; return Progress; }
    Progress.bEnvironmentMeasured=ReadRequiredAreaReadiness(Progress.RequiredAreas,Progress.ReadyAreas);
    Progress.State=Progress.bEnvironmentMeasured && Progress.ReadyAreas==Progress.RequiredAreas ?
        EOGPackagedWorldLoadState::Ready : EOGPackagedWorldLoadState::Loading;
    return Progress;
}
bool UOGPackagedWorldSubsystem::HasAdmittedRegion(const UWorld* World) const
{
    if (!IsInGameThread()) return false;
    const bool bAdmittedStream=!bReleasing && !bRegionReleasePending && World &&
        StreamingWorld.Get()==World && IsValid(StreamingLevel) && Lease.IsValid() && LevelPath.IsValid();
    if (!bAdmittedStream) return false;
    auto* Host=Core.IsValid()?Core->GetOptionalPackageHost():nullptr;
    auto* Store=Core.IsValid()?Core->GetWorldStore():nullptr;
    if (!Host || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive()) return false;
    bool Found=false;
    FOGContentPackageRecord Current;
    FString Error;
    // The managed stream can outlive a canonical rollback or replacement.
    // Its exact lease protects the bytes, but does not confer gameplay authority
    // over a different or no-longer-active canonical installation.
    if (!Store->TryReadContentPackageRecord(PackageId,Found,Current,Error) ||
        !Found || !Current.bActivated || !Current.bInstalled || !Current.bValidated ||
        Current.DownloadState!=FName(TEXT("installed")) || Current.Version!=PackageVersion ||
        !Current.ContentHash.Equals(PackageHash,ESearchCase::CaseSensitive) ||
        !Current.ManifestJson.Equals(PackageManifest,ESearchCase::CaseSensitive) ||
        !Current.InstallUri.Equals(PackageInstallUri,ESearchCase::CaseSensitive)) return false;
    return FOGWorldRegionManifest::HasCommittedFirstRelease(*Store,DirectorFirstReleaseId,
               Core->GetCanonicalWorldTick(),Error) &&
           Host->ValidateAssetAccess(Lease,LevelPath,Error);
}
bool UOGPackagedWorldSubsystem::IsRegionStreamVisible(const UWorld* World) const
{
    return HasAdmittedRegion(World) && StreamingLevel->IsLevelLoaded() && StreamingLevel->IsLevelVisible();
}
bool UOGPackagedWorldSubsystem::IsRegionReady(const UWorld* World) const
{
    if (!IsRegionStreamVisible(World)) return false;
    int32 Required=0,Ready=0;
    return ReadRequiredAreaReadiness(Required,Ready) && Required==Ready;
}
bool UOGPackagedWorldSubsystem::ReadRequiredAreaReadiness(int32& Required,int32& Ready) const
{
    Required=0; Ready=0;
    if (!IsValid(StreamingLevel)) return false;
    const auto* Level=StreamingLevel->GetLoadedLevel();
    if (!Level) return false;
    for (const auto& ActorRef:Level->Actors)
    {
        auto* Actor=ActorRef.Get();
        if (!IsValid(Actor) || Actor->IsActorBeingDestroyed()) continue;
        TArray<UOGWorldConstructionComponent*> Constructions; Actor->GetComponents(Constructions);
        for (const auto* Construction:Constructions)
            if (IsValid(Construction) && Construction->RequiresWorldEntryReadiness())
            {
                ++Required;
                if (Construction->IsRegistered() && Construction->IsWorldContentReadyForEntry()) ++Ready;
            }
    }
    return true;
}
bool UOGPackagedWorldSubsystem::TracksStreamedLevel(const ULevel* Level) const
{
    return Level && IsValid(StreamingLevel) && StreamingLevel->GetLoadedLevel()==Level;
}
bool UOGPackagedWorldSubsystem::OwnsReadyActor(const AActor* Actor, const FOGEntityId& ExpectedLocation) const
{
    if (!IsInGameThread() || !ExpectedLocation.IsValid() || !LocationId.IsValid() || !IsValid(Actor) ||
        !IsRegionReady(Actor->GetWorld()) || Actor->GetLevel()!=StreamingLevel->GetLoadedLevel())
        return false;
    auto* Store=Core.IsValid()?Core->GetWorldStore():nullptr;
    if (!Store || !Store->IsOpen() || Store->IsWriteTransactionActive()) return false;
    // The streamed actor remains resident independently of its canonical
    // consumer. An interaction cannot rely on stale level ownership if the
    // Ruler has moved, been replaced, or has not yet committed presence.
    const auto* GI=Actor->GetWorld()->GetGameInstance();
    const auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=OwnerId) return false;
    const int64 WorldTick=Core->GetCanonicalWorldTick();
    bool bPresenceFound=false;
    FOGWorldPresenceRecord Presence;
    FString Error;
    const FOGEntityId PresenceOwner=PresenceEntityId.IsValid()?PresenceEntityId:OwnerId;
    if (!OwnerId.IsValid() || WorldTick<0 ||
        !Store->TryReadWorldPresence(PresenceOwner,bPresenceFound,Presence,Error) ||
        !bPresenceFound || Presence.EntityId!=PresenceOwner ||
        Presence.UpdatedWorldTick<0 || Presence.UpdatedWorldTick>WorldTick)
        return false;
    if (PresenceOwner!=OwnerId)
    {
        const auto* Player=UGameplayStatics::GetPlayerController(Actor->GetWorld(),0);
        const auto* Body=Player?Player->GetPawn():nullptr;
        const auto* Receiver=Body?Body->FindComponentByClass<UOGWorldSimulationReceiver>():nullptr;
        const auto* Registry=Actor->GetWorld()->GetSubsystem<UOGWorldSimulationBodyRegistry>();
        bool Commandable=false;
        if (!Player || !Player->IsLocalController() || !Receiver || !Receiver->IsBodyActive() ||
            !Receiver->IsControlledPresence() || Receiver->BoundContext.EntityId!=PresenceOwner ||
            !Registry || !Registry->Owns(PresenceOwner,Receiver) ||
            !FOGCharacterWorldStateService(*Store).CanCommandIndividual(OwnerId,PresenceOwner,WorldTick,
                NAME_None,Commandable,Error) || !Commandable) return false;
    }
    const auto IsWithinRegion=[&](FOGEntityId Cursor)
    {
        const FOGEntityId StartingLocation=Cursor;
        TSet<FOGEntityId> Seen;
        while (Cursor.IsValid() && !Seen.Contains(Cursor))
        {
            Seen.Add(Cursor);
            FOGLocationRecord Location;
            bool Found=false;
            if (!Store->TryReadLocation(Cursor,Found,Location,Error) || !Found || Location.LatestGeometryWorldTick>WorldTick ||
                ((Cursor==StartingLocation || Cursor==LocationId) && !Location.bPhysicallyAccessible))
                return false;
            if (Cursor==LocationId) return true;
            Cursor=Location.ParentLocationId;
        }
        return false;
    };
    return IsWithinRegion(Presence.LocationId) && IsWithinRegion(ExpectedLocation);
}

bool UOGPackagedWorldSubsystem::ReleaseRegion(FString& Error)
{
    return ReleaseRegionInternal(false,Error);
}
bool UOGPackagedWorldSubsystem::ReleaseRegionInternal(bool bCanonicalTeardown,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || bReleasing)
    { Error=TEXT("World region release requires a non-reentrant game-thread operation."); return false; }
    TGuardValue<bool> Releasing(bReleasing,true);
    bRegionReleasePending=true;
    if (IsValid(StreamingLevel))
    {
        StreamingLevel->SetShouldBeVisible(false);
        StreamingLevel->SetShouldBeLoaded(false);
        StreamingLevel->SetIsRequestingUnloadAndRemoval(true);
        // Teardown must release native consumers before the package host and
        // Store disappear. Ordinary travel remains fully asynchronous.
        if (bCanonicalTeardown)
            if (UWorld* World=StreamingWorld.Get()) World->FlushLevelStreaming(EFlushLevelStreamingType::Full);
        const auto* NativeWorld=StreamingWorld.Get();
        if (IsValid(StreamingLevel) && (StreamingLevel->IsLevelLoaded() || StreamingLevel->IsLevelVisible() ||
            (NativeWorld && NativeWorld->GetStreamingLevels().Contains(StreamingLevel.Get()))))
        { Error=TEXT("The previous cooked World level is still resident."); return false; }
        StreamingLevel=nullptr;
    }
    if (Lease.IsValid())
    {
        auto* Host=Core.IsValid()?Core->GetOptionalPackageHost():nullptr;
        if (!Host || !Host->Release(Lease,Error))
        { if (Error.IsEmpty()) Error=TEXT("The previous World package lease could not be released."); return false; }
        Lease.Invalidate();
    }
    StreamingWorld.Reset(); OwnerId=FOGEntityId(); LocationId=FOGEntityId(); PresenceEntityId=FOGEntityId();
    PackageId=FOGContentId(); DirectorFirstReleaseId=FOGContentId(); LevelPath.Reset(); PackageVersion=0;
    PackageHash.Reset(); PackageManifest.Reset(); PackageInstallUri.Reset();
    AppliedEntryPawn.Reset(); AppliedPresenceTick=-1; bRegionReleasePending=false;
    return true;
}

bool UOGPackagedWorldSubsystem::PrepareForRuler(const FOGEntityId& Ruler,bool& bHandled,FString& Error)
{
    auto* Player=GetWorld()?UGameplayStatics::GetPlayerController(GetWorld(),0):nullptr;
    auto* Body=Player?Player->GetPawn():nullptr;
    auto* Receiver=Body?Body->FindComponentByClass<UOGWorldSimulationReceiver>():nullptr;
    if (Receiver && Receiver->IsBodyActive() && Receiver->IsControlledPresence() &&
        Receiver->BoundContext.EntityId!=Ruler)
    {
        const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
        if (!Session || Session->BoundRulerId!=Ruler)
        { Error=TEXT("The World entry request does not match the actual controlled body's Ruler session."); return false; }
        return PrepareForControlledBody(Receiver,bHandled,Error);
    }
    return PrepareForPresence(Ruler,Ruler,true,bHandled,Error);
}

bool UOGPackagedWorldSubsystem::PrepareForControlledBody(UOGWorldSimulationReceiver* Receiver,
    bool& bHandled,FString& Error)
{
    bHandled=false;
    const auto* Registry=GetWorld()?GetWorld()->GetSubsystem<UOGWorldSimulationBodyRegistry>():nullptr;
    if (!Receiver || !Receiver->IsBodyActive() || !Receiver->IsControlledPresence() || !Registry ||
        !Registry->Owns(Receiver->BoundContext.EntityId,Receiver))
    { Error=TEXT("Destination residency requires its exclusively bound controlled body."); return false; }
    return PrepareForBodyPresence(Receiver,Receiver->BoundContext.EntityId,bHandled,Error);
}

bool UOGPackagedWorldSubsystem::PrepareForBodyPresence(UOGWorldSimulationReceiver* Receiver,
    const FOGEntityId& Entity,bool& bHandled,FString& Error)
{
    bHandled=false; Error.Reset();
    auto* World=GetWorld(); auto* Store=Core.IsValid()?Core->GetWorldStore():nullptr;
    auto* Body=Receiver?Cast<APawn>(Receiver->GetOwner()):nullptr;
    auto* Player=Body?Cast<APlayerController>(Body->GetController()):nullptr;
    const auto* Binding=Body?Body->FindComponentByClass<UOGSystemBindingComponent>():nullptr;
    auto* Registry=World?World->GetSubsystem<UOGWorldSimulationBodyRegistry>():nullptr;
    auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !Core.IsValid() || !Core->IsCoreReady() || !Store || !Store->IsOpen() ||
        Store->IsWriteTransactionActive() || !Receiver || !Binding || Binding->CanonicalEntityId!=Entity ||
        Receiver->GetWorld()!=World || !Player ||
        !Player->IsLocalController() || Player->GetPawn()!=Body || !Registry ||
        !Registry->CanClaim(Entity,Receiver) || !Session || !Session->IsBoundToStoredRuler())
    { Error=TEXT("Destination residency requires the actual current locally possessed canonical body."); return false; }
    bool Commandable=false;
    if (!FOGCharacterWorldStateService(*Store).CanCommandIndividual(Session->BoundRulerId,
        Entity,Core->GetCanonicalWorldTick(),NAME_None,Commandable,Error)) return false;
    if (!Commandable)
    { Error=TEXT("The current Ruler cannot command this physical destination body."); return false; }
    bool Found=false; FOGWorldPresenceRecord Presence;
    if (!Store->TryReadWorldPresence(Entity,Found,Presence,Error)) return false;
    if (!Found) { Error=TEXT("The controlled body has no canonical destination checkpoint."); return false; }
    if (IsValid(StreamingLevel) && Body->GetLevel()==StreamingLevel->GetLoadedLevel() &&
        (StreamingWorld.Get()!=World || OwnerId!=Session->BoundRulerId || LocationId!=Presence.LocationId ||
        PresenceEntityId!=Entity))
    {
        auto* Handoff=Body->FindComponentByClass<UOGPersistentBodyHandoffComponent>();
        if (!Handoff || !Handoff->PreserveForUnloadingLevel(*Receiver,PackageId,Lease,Error))
        { if (Error.IsEmpty()) Error=TEXT("The controlled body's persistent lifetime adapter is unavailable."); return false; }
    }
    return PrepareForPresence(Session->BoundRulerId,Entity,false,bHandled,Error);
}

bool UOGPackagedWorldSubsystem::PrepareForPresence(const FOGEntityId& Ruler,const FOGEntityId& Entity,
    bool bPlaceEntry,bool& bHandled,FString& Error)
{
    Error.Reset(); bHandled=false;
    if (!IsInGameThread() || bReleasing || !Ruler.IsValid() || !Entity.IsValid() || !Core.IsValid() || !Core->IsCoreReady())
    { Error=TEXT("Canonical World preparation is unavailable."); return false; }
    auto* Store=Core->GetWorldStore(); auto* Host=Core->GetOptionalPackageHost();
    UWorld* World=GetWorld();
    if (!World || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive() || !Host)
    { Error=TEXT("World entry requires a committed canonical store and package host."); return false; }
    const auto RetireRejectedRegion = [&]()
    {
        if (Lease.IsValid() || IsValid(StreamingLevel))
        {
            // The previous stream is not proof of current admission, even
            // when the same owner stayed at the same canonical site.
            FString ReleaseError;
            if (!ReleaseRegion(ReleaseError)) Error += TEXT(" Release pending: ") + ReleaseError;
        }
        return false;
    };

    bool Found=false;
    FOGWorldPresenceRecord Presence;
    if (!Store->TryReadWorldPresence(Entity,Found,Presence,Error)) return RetireRejectedRegion();
    if (!Found)
    {
        if (Lease.IsValid() && !ReleaseRegion(Error)) return false;
        return true; // No canonical location to resolve; do not invent one.
    }

    const int64 WorldTick=Core->GetCanonicalWorldTick();
    if (WorldTick<0 || Presence.EntityId!=Entity || !Presence.LocationId.IsValid() ||
        Presence.UpdatedWorldTick<0 || Presence.UpdatedWorldTick>WorldTick || Presence.LocalPosition.ContainsNaN())
    { Error=TEXT("The saved Ruler presence is not a causal World-entry checkpoint."); return RetireRejectedRegion(); }

    // A previous lease is not admission for another canonical owner/location.
    // Retire it even when the new location is still sealed or fails verification;
    // otherwise generic readiness and actor queries keep seeing the old region.
    if (Lease.IsValid() && (StreamingWorld.Get()!=World || OwnerId!=Ruler || PresenceEntityId!=Entity || LocationId!=Presence.LocationId) &&
        !ReleaseRegion(Error)) return false;

    TArray<FOGContentPackageRecord> Packages;
    if (!Store->ListContentPackageRecords(Packages,Error)) return RetireRejectedRegion();
    FOGContentPackageRecord Selected; FOGPackagedWorldRegion Region;
    FOGContentId SelectedFirstRelease;
    FString UntrustedClaim;
    for (const auto& P:Packages)
    {
        if (!P.bInstalled || !P.bValidated || P.DownloadState!=FName(TEXT("installed")) ||
            P.InstallUri.IsEmpty() || P.InstallUri.StartsWith(TEXT("embedded:"))) continue;
        TArray<FOGPackagedWorldRegion> Regions;
        FString ParseError;
        FOGContentId FirstRelease;
        if (!FOGWorldRegionManifest::Parse(P.ManifestJson,Regions,ParseError,&FirstRelease)) continue;
        for (const auto& Candidate:Regions)
            if (Candidate.LocationId==Presence.LocationId)
            {
                bHandled=true;
                // An imported save's manifest is only a lookup hint.
                // Authenticate declarations before counting competing claims.
                // Missing bytes still fail in Acquire, not by inventing a World.
                FString ProvenanceError;
                if (!Host->AuthenticateExternalDeclaration(P,ProvenanceError))
                { UntrustedClaim=MoveTemp(ProvenanceError); continue; }
                if (Selected.PackageId.IsValid())
                { Error=TEXT("Multiple authenticated packages claim the same canonical World location."); return RetireRejectedRegion(); }
                Selected=P; Region=Candidate; SelectedFirstRelease=FirstRelease;
            }
    }
    if (!bHandled)
    {
        if (Lease.IsValid() && !ReleaseRegion(Error)) return false;
        return true; // Explicit historical/embedded providers may still be used.
    }

    if (!Selected.PackageId.IsValid())
    {
        Error=TEXT("No authenticated package declaration for the canonical World location. ")+UntrustedClaim;
        return RetireRejectedRegion();
    }

    // First release is historical evidence; traversal and exact package
    // residency remain independently required below.
    if (!FOGWorldRegionManifest::HasCommittedFirstRelease(*Store,SelectedFirstRelease,WorldTick,Error))
        return RetireRejectedRegion();

    FOGLocationRecord Location;
    if (!Store->TryReadLocation(Presence.LocationId,Found,Location,Error)) return RetireRejectedRegion();
    if (!Found || Location.LatestGeometryWorldTick>WorldTick || !Location.bPhysicallyAccessible)
    { Error=TEXT("The actual canonical World location is unavailable or inaccessible."); return RetireRejectedRegion(); }

    const bool Same=HasAdmittedRegion(World) && OwnerId==Ruler && PresenceEntityId==Entity && LocationId==Presence.LocationId &&
        PackageId==Selected.PackageId && PackageVersion==Selected.Version && LevelPath==Region.Level &&
        PackageHash==Selected.ContentHash && PackageManifest==Selected.ManifestJson &&
        PackageInstallUri==Selected.InstallUri && Selected.bActivated;
    if (!Same)
    {
        if (Lease.IsValid() && !ReleaseRegion(Error)) return false;
        // DB metadata was only a lookup hint. Acquire verifies the native
        // installation receipt, exact bytes and complete dependency closure.
        FGuid NewLease;
        if (!Host->Acquire(Selected.PackageId,NewLease,Error,WorldTick)) return false;
        // Keep ownership even when initiating streaming or releasing it fails.
        Lease=NewLease; StreamingWorld=World;
        OwnerId=Ruler; PresenceEntityId=Entity; LocationId=Presence.LocationId; PackageId=Selected.PackageId;
        PackageVersion=Selected.Version; LevelPath=Region.Level;
        DirectorFirstReleaseId=SelectedFirstRelease;
        PackageHash=Selected.ContentHash; PackageManifest=Selected.ManifestJson;
        PackageInstallUri=Selected.InstallUri;
        AppliedEntryPawn.Reset(); AppliedPresenceTick=-1;
        if (!Host->ValidateAssetAccess(Lease,Region.Level,Error))
        {
            FString ReleaseError;
            if (!ReleaseRegion(ReleaseError)) Error+=TEXT(" Release pending: ")+ReleaseError;
            return false;
        }
        bool Loaded=false;
        auto* Level=ULevelStreamingDynamic::LoadLevelInstanceBySoftObjectPtr(
            World,TSoftObjectPtr<UWorld>(Region.Level),FVector::ZeroVector,FRotator::ZeroRotator,Loaded);
        StreamingLevel=Level;
        if (!Loaded || !IsValid(Level))
        {
            FString ReleaseError;
            Error=TEXT("The verified cooked level could not begin streaming.");
            if (!ReleaseRegion(ReleaseError)) Error+=TEXT(" Release pending: ")+ReleaseError;
            return false;
        }
    }
    if (IsValid(StreamingLevel) && StreamingLevel->GetLevelStreamingState()==ELevelStreamingState::FailedToLoad)
    {
        Error=TEXT("The selected World could not be opened from its installed content.");
        return RetireRejectedRegion();
    }
    if (!IsRegionReady(World))
    { Error=TEXT("The selected World is loading. Remain in Ruler Mode until the level is ready."); return false; }

    // Controlled travel is positioned by its existing receiver only after that
    // receiver has the admitted destination's unique Location-local frame.
    if (!bPlaceEntry) return true;

    APlayerController* Controller=UGameplayStatics::GetPlayerController(World,0);
    APawn* Body=Controller?Controller->GetPawn():nullptr;
    if (!IsValid(Body) || !Controller->IsLocalController())
    { Error=TEXT("World entry requires its current locally possessed body."); return false; }
    const auto* Binding=Body->FindComponentByClass<UOGSystemBindingComponent>();
    auto* Receiver=Body->FindComponentByClass<UOGWorldSimulationReceiver>();
    UOGWorldSimulationLocationComponent* Frame=nullptr;
    if (!Binding || Binding->CanonicalEntityId!=Entity || !Receiver ||
        !Receiver->ResolveUniqueLocationFrame(Presence.LocationId,Frame,Error))
    { if (Error.IsEmpty()) Error=TEXT("World entry requires the exact canonical body's authored Location frame."); return false; }
    if (!OwnsReadyActor(Frame->GetOwner(),Presence.LocationId))
    { Error=TEXT("The World entry frame is not owned by the admitted destination package."); return false; }
    if (AppliedEntryPawn.Get()!=Body || AppliedPresenceTick!=Presence.UpdatedWorldTick ||
        AppliedPresencePosition!=Presence.LocalPosition)
    {
        if (!Body->SetActorLocation(Frame->GetComponentTransform().TransformPosition(Presence.LocalPosition),
            false,nullptr,ETeleportType::TeleportPhysics))
        { Error=TEXT("The existing local body could not be placed at its canonical location."); return false; }
        AppliedEntryPawn=Body;
        AppliedPresenceTick=Presence.UpdatedWorldTick;
        AppliedPresencePosition=Presence.LocalPosition;
    }
    return true;
}
