#pragma once
#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Core/OGEntityId.h"
#include "Content/OGContentId.h"
#include "UObject/SoftObjectPath.h"
#include "OGPackagedWorldSubsystem.generated.h"

class APawn;
class ULevel;
class ULevelStreamingDynamic;
class UOGGameCoreSubsystem;

/** Presentation residency for a canonical location, never World simulation
 * or travel authority. Holds the verified package closure until its level
 * has actually unloaded. The previous location remains persisted. */
UCLASS()
class OFFLINEGAME_API UOGPackagedWorldSubsystem : public UGameInstanceSubsystem
{
    GENERATED_BODY()
public:
    void Initialize(FSubsystemCollectionBase& Collection) override;
    void Deinitialize() override;
    /** false includes pending level streaming; caller stays in Ruler Mode. */
    bool PrepareForRuler(const FOGEntityId& Ruler,bool& bHandled,FString& Error);
    bool HasAdmittedRegion(const UWorld* World) const;
    bool IsRegionReady(const UWorld* World) const;
    /** Generic providers must not independently authorize our managed level, even during retirement. */
    bool TracksStreamedLevel(const ULevel* Level) const;
    /** Physical source must be in the admitted instance at its actual canonical
     * Location or explicitly contained within that Location. */
    bool OwnsReadyActor(const AActor* Actor, const FOGEntityId& ExpectedLocation) const;
    bool ReleaseRegion(FString& Error);
private:
    UPROPERTY(Transient)
    TObjectPtr<ULevelStreamingDynamic> StreamingLevel;
    TWeakObjectPtr<UWorld> StreamingWorld;
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    FOGEntityId OwnerId,LocationId;
    FOGContentId PackageId,DirectorFirstReleaseId;
    FSoftObjectPath LevelPath;
    FGuid Lease;
    int32 PackageVersion=0;
    FString PackageHash,PackageManifest,PackageInstallUri;
    bool bReleasing=false;
    // A failed unload remains a pending release, not an available region.
    bool bRegionReleasePending=false;
    // Placement evidence belongs to a specific local body and checkpoint,
    // not to the lifetime of the streamed level.
    TWeakObjectPtr<APawn> AppliedEntryPawn;
    int64 AppliedPresenceTick=-1;
    FVector AppliedPresencePosition=FVector::ZeroVector;
    void OnCanonicalRuntimeReleasing();
};
