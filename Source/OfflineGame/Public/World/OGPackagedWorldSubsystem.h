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
class UOGWorldSimulationReceiver;

UENUM(BlueprintType)
enum class EOGPackagedWorldLoadState : uint8 { Inactive, Loading, MakingVisible, Ready, Releasing, Unavailable };

/** Read-only snapshot of observed milestones, not estimated byte progress. */
struct OFFLINEGAME_API FOGPackagedWorldLoadProgress
{
    EOGPackagedWorldLoadState State=EOGPackagedWorldLoadState::Inactive;
    bool bContentAdmitted=false;
    bool bLocationLoaded=false;
    bool bSceneVisible=false;
    bool bEnvironmentMeasured=false;
    int32 RequiredAreas=0;
    int32 ReadyAreas=0;
    bool operator==(const FOGPackagedWorldLoadProgress& Other) const
    {
        return State==Other.State && bContentAdmitted==Other.bContentAdmitted &&
            bLocationLoaded==Other.bLocationLoaded && bSceneVisible==Other.bSceneVisible &&
            bEnvironmentMeasured==Other.bEnvironmentMeasured && RequiredAreas==Other.RequiredAreas &&
            ReadyAreas==Other.ReadyAreas;
    }
};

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
    /** Prepare the actual possessed body's canonical destination without changing
     * the Ruler's separate presence or placing a body outside its Location frame. */
    bool PrepareForControlledBody(UOGWorldSimulationReceiver* Receiver,bool& bHandled,FString& Error);
    bool HasAdmittedRegion(const UWorld* World) const;
    /** Actual admitted level visibility, before required procedural surfaces
     * finish. Environment providers use this to expose their streaming state. */
    bool IsRegionStreamVisible(const UWorld* World) const;
    bool IsRegionReady(const UWorld* World) const;
    /** Generic providers must not independently authorize our managed level, even during retirement. */
    bool TracksStreamedLevel(const ULevel* Level) const;
    /** Physical source must be in the admitted instance at its actual canonical
     * Location or explicitly contained within that Location. */
    bool OwnsReadyActor(const AActor* Actor, const FOGEntityId& ExpectedLocation) const;
    bool ReleaseRegion(FString& Error);
    /** Reports observed native streaming phases; never estimates completed bytes. */
    UFUNCTION(BlueprintPure,Category="World|Loading") EOGPackagedWorldLoadState GetLoadState() const;
    FOGPackagedWorldLoadProgress ReadLoadProgress() const;
private:
    bool ReadRequiredAreaReadiness(int32& Required,int32& Ready) const;
    friend class UOGWorldSimulationReceiver;
    bool PrepareForBodyPresence(UOGWorldSimulationReceiver* Receiver,const FOGEntityId& Entity,
        bool& bHandled,FString& Error);
    UPROPERTY(Transient)
    TObjectPtr<ULevelStreamingDynamic> StreamingLevel;
    TWeakObjectPtr<UWorld> StreamingWorld;
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    FOGEntityId OwnerId,LocationId,PresenceEntityId;
    FOGContentId PackageId,DirectorFirstReleaseId;
    FSoftObjectPath LevelPath;
    FGuid Lease;
    int32 PackageVersion=0;
    FString PackageHash,PackageManifest,PackageInstallUri;
    bool bReleasing=false;
    // A failed unload remains a pending release, not an available region.
    bool bRegionReleasePending=false;
    FDelegateHandle ResidencyTicker;
    bool PollResidency(float DeltaSeconds);
    bool ReleaseRegionInternal(bool bCanonicalTeardown,FString& Error);
    // Placement evidence belongs to a specific local body and checkpoint,
    // not to the lifetime of the streamed level.
    TWeakObjectPtr<APawn> AppliedEntryPawn;
    int64 AppliedPresenceTick=-1;
    FVector AppliedPresencePosition=FVector::ZeroVector;
    bool PrepareForPresence(const FOGEntityId& Ruler,const FOGEntityId& Entity,
        bool bPlaceEntry,bool& bHandled,FString& Error);
    void OnCanonicalRuntimeReleasing();
};
