#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "World/OGWorldConstruction.h"
#include "OGWorldConstructionComponent.generated.h"

class UInstancedStaticMeshComponent;
class UOGWorldSimulationLocationComponent;
class UOGGameCoreSubsystem;
struct FStreamableHandle;

UENUM(BlueprintType)
enum class EOGWorldConstructionResidency : uint8 { Inactive, Waiting, Loading, SemanticOnly, Ready, Unavailable };

/** Realizes an already committed geographic construction beneath its actual
 * streamed parent frame. It never writes geography or substitutes source assets. */
UCLASS(ClassGroup=(OfflineGame),meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGWorldConstructionComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UOGWorldConstructionComponent();
    UPROPERTY(EditInstanceOnly,BlueprintReadOnly) FOGEntityId ConstructionId;
    UPROPERTY(VisibleInstanceOnly,BlueprintReadOnly) EOGWorldConstructionResidency Residency=EOGWorldConstructionResidency::Inactive;
    /** Diagnostic detail; normal game presentation uses Residency. */
    UPROPERTY(VisibleInstanceOnly,BlueprintReadOnly) FString Status;
    UFUNCTION(BlueprintCallable,Category="OfflineGame|World") bool RealizeConstruction(const FOGEntityId& Request,FString& Error);
    UFUNCTION(BlueprintCallable,Category="OfflineGame|World") void ReleaseConstruction();
    /** Resolves a genuine native instance contact to its stable canonical Location. */
    UFUNCTION(BlueprintPure,Category="OfflineGame|World") bool ResolveHitLocation(const FHitResult& Hit,FOGEntityId& Location) const;
protected:
    virtual void BeginPlay() override;
    virtual void TickComponent(float Delta,ELevelTick TickType,FActorComponentTickFunction* Tick) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void OnComponentDestroyed(bool bDestroyingHierarchy) override;
private:
    UPROPERTY(Transient) TObjectPtr<UOGWorldConstructionDefinition> Definition;
    UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> Meshes;
    UPROPERTY(Transient) TArray<TObjectPtr<UOGWorldSimulationLocationComponent>> Frames;
    TArray<TArray<FOGEntityId>> InstanceLocations;
    TWeakObjectPtr<UOGWorldSimulationLocationComponent> ParentFrame;
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    TUniquePtr<FOGDefinitionConsumerLease> Source;
    TSharedPtr<FStreamableHandle> Loading;
    FOGWorldConstructionSnapshot Snapshot;
    FDelegateHandle ReleaseHandle,EventHandle,DefinitionHandle;
    uint64 LoadGeneration=0;
    bool bRefresh=false,bStarting=false,bClearing=false;
    void ObserveRuntime();
    void StopObservation();
    void ClearNative();
    void Fail(const FString& Detail);
    bool ReadCanonical(FString& Error);
    bool CheckNativePrerequisites(bool bAllowOwnFrames,FString& Error);
    void CompleteLoad(uint64 Generation);
    void HandleEvents(const TArray<FOGWorldEvent>& Events);
    void HandleDefinitions(int64 Revision);
    void HandleRuntimeRelease();
};
