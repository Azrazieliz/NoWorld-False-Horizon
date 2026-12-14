#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "World/OGWorldConstruction.h"
#include "World/OGWorldModeInterfaces.h"
#include "OGWorldConstructionComponent.generated.h"

class UInstancedStaticMeshComponent;
class AOGPackagedEcologySource;
class UOGWorldSurfaceComponent;
class UOGWorldSimulationLocationComponent;
class UOGWorldExplorationPoint;
class UOGGameCoreSubsystem;
struct FStreamableHandle;
struct FOGEcologyActivity;

UENUM(BlueprintType)
enum class EOGWorldConstructionResidency : uint8 { Inactive, Waiting, Loading, SemanticOnly, Ready, Unavailable, Realizing };

/** Realizes an already committed geographic construction beneath its actual
 * streamed parent frame. It never writes geography or substitutes source assets. */
UCLASS(ClassGroup=(OfflineGame),meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGWorldConstructionComponent : public UActorComponent, public IOGWorldEnvironmentProvider, public IOGWorldEntryProvider
{
    GENERATED_BODY()
public:
    UOGWorldConstructionComponent();
    UPROPERTY(EditInstanceOnly,BlueprintReadOnly) FOGEntityId ConstructionId;
    /** Native level composition declares this before source loading begins.
     * The retained source must also expressly provide environment entry. */
    UPROPERTY(EditInstanceOnly,BlueprintReadOnly,Category="World|Entry") bool bRequiredForWorldEntry=false;
    UPROPERTY(VisibleInstanceOnly,BlueprintReadOnly) EOGWorldConstructionResidency Residency=EOGWorldConstructionResidency::Inactive;
    /** Diagnostic detail; normal game presentation uses Residency. */
    UPROPERTY(VisibleInstanceOnly,BlueprintReadOnly) FString Status;
    /** Native scheduling budgets only. Every committed node is eventually
     * prepared; neither value changes population, geometry or game time. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="World|Scheduling",meta=(ClampMin="1"))
    int32 MaximumPreparationOperationsPerFrame=32;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="World|Scheduling",meta=(ClampMin="0.01"))
    double MaximumPreparationMillisecondsPerFrame=2.0;
    UFUNCTION(BlueprintCallable,Category="OfflineGame|World") bool RealizeConstruction(const FOGEntityId& Request,FString& Error);
    UFUNCTION(BlueprintCallable,Category="OfflineGame|World") void ReleaseConstruction();
    /** Resolves a genuine native instance contact to its stable canonical Location. */
    UFUNCTION(BlueprintPure,Category="OfflineGame|World") bool ResolveHitLocation(const FHitResult& Hit,FOGEntityId& Location) const;
    virtual bool HasAdmittedWorldContent() const override;
    virtual bool IsWorldContentReadyForEntry() const override;
    virtual bool CoversWorldPosition(const FVector& Position) const override;
    virtual bool ResolveRecoveryPosition(FVector& Out) const override;
    virtual bool TraceEnvironmentGround(const FVector& Position,FHitResult& OutHit) const override;
    virtual bool QueryEnvironmentWater(const FVector& Position,float& OutSurfaceZ) const override;
    virtual bool QueryEnvironmentWaterState(const FVector& Position,FOGWorldWaterState& Out) const override;
    virtual bool IsGroundStreaming() const override;
    bool RequiresWorldEntryReadiness() const;
    /** Exact source-native contact authority, not a generic spawned-Actor grant. */
    bool OwnsRealizedEcologySource(const AOGPackagedEcologySource* Actor,const FOGEntityId& Location) const;
protected:
    virtual void BeginPlay() override;
    virtual void TickComponent(float Delta,ELevelTick TickType,FActorComponentTickFunction* Tick) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void OnComponentDestroyed(bool bDestroyingHierarchy) override;
private:
    friend struct FOGEcologyActivity;
    friend class UOGWorldExplorationPoint;
    bool PrepareLandmarkStep(FString& Error);
    bool OwnsLandmark(const UOGWorldExplorationPoint& Point,bool Published) const;
    bool ProbeEcologyHabitat(const FOGEntityId& Parent,const FVector& Position,bool Water,
        FHitResult& Hit,double& Depth) const;
    UPROPERTY(Transient) TObjectPtr<UOGWorldConstructionDefinition> Definition;
    UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> Meshes;
    UPROPERTY(Transient) TArray<TObjectPtr<UOGWorldSimulationLocationComponent>> Frames;
    UPROPERTY(Transient) TArray<TObjectPtr<UOGWorldExplorationPoint>> Landmarks;
    UPROPERTY(Transient) TArray<TObjectPtr<UOGWorldSurfaceComponent>> Surfaces;
    UPROPERTY(Transient) TMap<FOGEntityId,TObjectPtr<AOGPackagedEcologySource>> EcologyActors;
    TArray<TArray<FOGEntityId>> InstanceLocations;
    TArray<TArray<FTransform>> PreparedInstanceTransforms;
    TWeakObjectPtr<UOGWorldSimulationLocationComponent> ParentFrame;
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    TUniquePtr<FOGDefinitionConsumerLease> Source;
    TSharedPtr<FStreamableHandle> Loading;
    FOGWorldConstructionSnapshot Snapshot;
    FDelegateHandle ReleaseHandle,EventHandle,DefinitionHandle;
    uint64 LoadGeneration=0,InteractionGeneration=0;
    enum class EPreparation : uint8 { None,Nodes,Frames,Meshes,Landmarks,EcologyActors,Commit };
    EPreparation Preparation=EPreparation::None;
    TMap<FName,int32> MeshGroups;
    TMap<FOGEntityId,int32> NativeNodeIndices;
    /** One native body or surface slot per existing frame. Avoid probing
     * every instance in a region for each moving ecological contact. */
    TArray<int32> SupportIndices;
    int32 NextNode=0,NextFrame=0,NextMesh=0,NextEcologyNode=0;
    int32 NextLandmarkNode=0,NextLandmarkReference=0;
    TArray<int32> NativeLandmarkNodes;
    TMap<FName,TArray<FOGContentId>> LandmarkDefinitions;
    bool bRefresh=false,bStarting=false,bClearing=false;
    void ObserveRuntime();
    void StopObservation();
    void ClearNative();
    void Fail(const FString& Detail);
    bool ReadCanonical(FString& Error,bool* LayoutChanged=nullptr);
    bool CheckNativePrerequisites(bool bAllowOwnFrames,FString& Error);
    void CompleteLoad(uint64 Generation);
    void AdvancePreparation();
    bool PrepareNode(const FOGConstructedWorldNode& Node,FString& Error);
    bool PrepareEcologyActor(const FOGConstructedWorldNode& Node,FString& Error);
    bool ValidatePreparedComponents(FString& Error) const;
    void CommitPreparedConstruction(uint64 Generation);
    void HandleEvents(const TArray<FOGWorldEvent>& Events);
    void HandleDefinitions(int64 Revision);
    void HandleRuntimeRelease();
    bool HasPublishedEnvironment() const;
};
