#include "World/OGPackagedWorldSubsystem.h"
#include "World/OGWorldRegionManifest.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGOptionalPackageHost.h"
#include "Persistence/OGWorldStore.h"
#include "Engine/LevelStreamingDynamic.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Kismet/GameplayStatics.h"

void UOGPackagedWorldSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    Core=Collection.InitializeDependency<UOGGameCoreSubsystem>();
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::OnCanonicalRuntimeReleasing);
}
void UOGPackagedWorldSubsystem::Deinitialize()
{
    FString Error;
    if (!ReleaseRegion(Error)) UE_LOG(LogTemp,Error,TEXT("World residency retained: %s"),*Error);
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    Core.Reset();
    Super::Deinitialize();
}
void UOGPackagedWorldSubsystem::OnCanonicalRuntimeReleasing()
{
    FString Error;
    if (!ReleaseRegion(Error)) UE_LOG(LogTemp,Error,TEXT("Canonical release could not release World residency: %s"),*Error);
}
bool UOGPackagedWorldSubsystem::HasAdmittedRegion(const UWorld* World) const
{
    return !bReleasing && World && StreamingWorld.Get()==World && IsValid(StreamingLevel) && Lease.IsValid();
}
bool UOGPackagedWorldSubsystem::IsRegionReady(const UWorld* World) const
{
    return HasAdmittedRegion(World) && StreamingLevel->IsLevelLoaded() && StreamingLevel->IsLevelVisible();
}
bool UOGPackagedWorldSubsystem::ReleaseRegion(FString& Error)
{
    Error.Reset(); TGuardValue<bool> Releasing(bReleasing,true);
    if (IsValid(StreamingLevel))
    {
        StreamingLevel->SetShouldBeVisible(false);
        StreamingLevel->SetShouldBeLoaded(false);
        StreamingLevel->SetIsRequestingUnloadAndRemoval(true);
        if (UWorld* World=StreamingWorld.Get()) World->FlushLevelStreaming(EFlushLevelStreamingType::Full);
        if (StreamingLevel->IsLevelLoaded() || StreamingLevel->IsLevelVisible())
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
    StreamingWorld.Reset(); OwnerId=FOGEntityId(); LocationId=FOGEntityId();
    PackageId=FOGContentId(); LevelPath.Reset(); PackageVersion=0; bEntryPositionApplied=false;
    return true;
}

bool UOGPackagedWorldSubsystem::PrepareForRuler(const FOGEntityId& Ruler,bool& bHandled,FString& Error)
{
    Error.Reset(); bHandled=false;
    if (!IsInGameThread() || bReleasing || !Ruler.IsValid() || !Core.IsValid() || !Core->IsCoreReady())
    { Error=TEXT("Canonical World preparation is unavailable."); return false; }
    auto* Store=Core->GetWorldStore(); auto* Host=Core->GetOptionalPackageHost();
    UWorld* World=GetWorld();
    if (!World || !Store || !Store->IsOpen() || !Host)
    { Error=TEXT("Canonical World, store and package host are required."); return false; }
    bool Found=false;
    FOGWorldPresenceRecord Presence;
    if (!Store->TryReadWorldPresence(Ruler,Found,Presence,Error)) return false;
    if (!Found)
    {
        if (Lease.IsValid() && !ReleaseRegion(Error)) return false;
        return true; // No canonical location to resolve; do not invent one.
    }

    TArray<FOGContentPackageRecord> Packages;
    if (!Store->ListContentPackageRecords(Packages,Error)) return false;
    FOGContentPackageRecord Selected; FOGPackagedWorldRegion Region;
    for (const auto& P:Packages)
    {
        if (!P.bInstalled || !P.bValidated || P.DownloadState!=FName(TEXT("installed")) ||
            P.InstallUri.IsEmpty() || P.InstallUri.StartsWith(TEXT("embedded:"))) continue;
        TArray<FOGPackagedWorldRegion> Regions;
        FString ParseError;
        if (!FOGWorldRegionManifest::Parse(P.ManifestJson,Regions,ParseError)) continue;
        for (const auto& Candidate:Regions)
            if (Candidate.LocationId==Presence.LocationId)
            {
                bHandled=true;
                if (Selected.PackageId.IsValid())
                { Error=TEXT("Multiple installed packages claim the same canonical World location."); return false; }
                Selected=P; Region=Candidate;
            }
    }
    if (!bHandled)
    {
        if (Lease.IsValid() && !ReleaseRegion(Error)) return false;
        return true; // Explicit historical/embedded providers may still be used.
    }

    FOGLocationRecord Location;
    if (!Store->TryReadLocation(Presence.LocationId,Found,Location,Error)) return false;
    if (!Found || !Location.bPhysicallyAccessible || Presence.LocalPosition.ContainsNaN())
    { Error=TEXT("The actual canonical World location is unavailable or inaccessible."); return false; }

    const bool Same=HasAdmittedRegion(World) && OwnerId==Ruler && LocationId==Presence.LocationId &&
        PackageId==Selected.PackageId && PackageVersion==Selected.Version && LevelPath==Region.Level;
    if (!Same)
    {
        if (Lease.IsValid() && !ReleaseRegion(Error)) return false;
        // DB metadata was only a lookup hint. Acquire verifies the native
        // installation receipt, exact bytes and complete dependency closure.
        FGuid NewLease;
        if (!Host->Acquire(Selected.PackageId,NewLease,Error)) return false;
        bool Loaded=false;
        auto* Level=ULevelStreamingDynamic::LoadLevelInstanceBySoftObjectPtr(
            World,TSoftObjectPtr<UWorld>(Region.Level),FVector::ZeroVector,FRotator::ZeroRotator,Loaded);
        if (!Loaded || !IsValid(Level))
        {
            FString ReleaseError; Host->Release(NewLease,ReleaseError);
            Error=TEXT("The verified cooked level could not begin streaming. ")+ReleaseError;
            return false;
        }
        StreamingLevel=Level; StreamingWorld=World; Lease=NewLease;
        OwnerId=Ruler; LocationId=Presence.LocationId; PackageId=Selected.PackageId;
        PackageVersion=Selected.Version; LevelPath=Region.Level; bEntryPositionApplied=false;
    }
    if (!IsRegionReady(World))
    { Error=TEXT("The selected World is loading. Remain in Ruler Mode until the level is ready."); return false; }

    if (!bEntryPositionApplied)
    {
        APlayerController* Controller=UGameplayStatics::GetPlayerController(World,0);
        APawn* Body=Controller?Controller->GetPawn():nullptr;
        if (!IsValid(Body) || !Controller->IsLocalController() ||
            !Body->SetActorLocation(Presence.LocalPosition,false,nullptr,ETeleportType::TeleportPhysics))
        { Error=TEXT("The existing local body could not be placed at its canonical location."); return false; }
        bEntryPositionApplied=true;
    }
    return true;
}
