#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "World/OGWorldConstruction.h"
#include "OGWorldSurfaceComponent.generated.h"

class UProceduralMeshComponent;
class UOGWorldSimulationLocationComponent;
struct FStreamableHandle;
struct FOGWorldSurfaceBuildJob;

/** Native surface adapter created by the existing geographic construction.
 * It builds from immutable source values off the game thread, stages exact
 * geometry/collision in bounded sections and replaces only the changed surface.
 * Canonical Location frames and controlled bodies are never reconstructed by it. */
UCLASS(ClassGroup=(OfflineGame))
class OFFLINEGAME_API UOGWorldSurfaceComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UOGWorldSurfaceComponent();
    bool Prepare(const FOGWorldConstructionSnapshot& Construction,const FOGConstructedWorldNode& Node,
        UOGWorldSimulationLocationComponent* Root,UOGWorldSimulationLocationComponent* Location,FString& Error);
    bool Refresh(FString& Error);
    bool IsPrepared() const;
    bool IsPublished() const { return bPublished && !bRefreshing; }
    bool IsUnavailable() const { return !Failure.IsEmpty(); }
    const FString& GetFailure() const { return Failure; }
    bool Publish(FString& Error,bool bPublishLocation=true);
    bool NotifyPublished(FString& Error);
    bool ResolveHit(const FHitResult& Hit,FOGEntityId& Location,int32& SourceFace) const;
    /** Queries only current published native collision, retaining its real
     * component/face identity for canonical contact resolution. */
    bool TracePublishedSurface(const FVector& Start,const FVector& End,FHitResult& OutHit) const;
    FName GetArchetypeKey() const { return Node.Archetype; }
    void Release();
    int32 MaximumSectionsPerFrame=1;
    double MaximumPreparationMillisecondsPerFrame=2.0;
protected:
    virtual void TickComponent(float Delta,ELevelTick TickType,FActorComponentTickFunction* Tick) override;
    virtual void OnComponentDestroyed(bool bDestroyingHierarchy) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
    UPROPERTY(Transient) TObjectPtr<UOGWorldConstructionDefinition> Definition;
    UPROPERTY(Transient) TArray<TObjectPtr<UProceduralMeshComponent>> CurrentMeshes;
    UPROPERTY(Transient) TArray<TObjectPtr<UProceduralMeshComponent>> StagedMeshes;
    TArray<TArray<int32>> CurrentFaces,StagedFaces;
    TArray<FOGWorldSurfaceSection> StagedGeometry;
    TWeakObjectPtr<UOGWorldSimulationLocationComponent> RootFrame,LocationFrame;
    FOGWorldConstructionSnapshot Snapshot;
    FOGConstructedWorldNode Node;
    FOGWorldSurfaceState RequestedState;
    TUniquePtr<FOGDefinitionConsumerLease> Source;
    TSharedPtr<FStreamableHandle> Loading;
    TSharedPtr<FOGWorldSurfaceBuildJob,ESPMode::ThreadSafe> Build;
    uint64 Generation=0;
    int32 NextSection=0;
    bool bPublished=false,bRefreshing=false,bCanAutoPublish=false,bClearing=false,bGeometryReady=false;
    FString Failure;
    bool ReadSourceAndState(FOGWorldSurfaceState& State,FString& Error);
    bool BeginBuild(FString& Error);
    bool BuildNativeSection(const FOGWorldSurfaceSection& Section,FString& Error);
    void AssetsReady(uint64 Expected);
    void DiscardStaged();
    void Fail(const FString& Error);
};
