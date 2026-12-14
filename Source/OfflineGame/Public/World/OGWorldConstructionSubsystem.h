#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "Core/OGEntityId.h"
#include "Runtime/OGApplicationLifecycleState.h"
#include "OGWorldConstructionSubsystem.generated.h"

class UOGGameCoreSubsystem;
class IOGWorldStore;
struct FOGWorldEvent;
struct FOGRunningWorldConstruction;
struct FOGConstructionRounds;

/** Work admission and consequences remain in WorldStore/the canonical runtime.
 * This host only schedules pure copied geographic calculations and resumes
 * their durable frontier. It owns neither a World clock nor geography. */
UCLASS(Config=Game)
class OFFLINEGAME_API UOGWorldConstructionSubsystem : public UGameInstanceSubsystem, public FTickableGameObject
{
    GENERATED_BODY()
public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;
    virtual void Tick(float DeltaTime) override;
    virtual bool IsTickable() const override;
    virtual TStatId GetStatId() const override;
    virtual UWorld* GetTickableGameObjectWorld() const override { return GetWorld(); }
    void SetWorkPaused(bool bPaused);
private:
    /** Resource budgets, never generation rules or limits on geographic scale. */
    UPROPERTY(Config) int32 MaximumNodesPerSlice=128;
    UPROPERTY(Config) int32 MaximumDiscoveryRowsPerFrame=32;
    /** A yield is a scheduling point, never a gameplay deadline. */
    UPROPERTY(Config) int32 MaximumSlicesPerTurn=4;
    /** Optional value-only cache; zero always reopens the durable pages. */
    UPROPERTY(Config) int32 MaximumParkedFrontierMiB=16;
    void RequestRunnablePass();
    void ChooseNextWork();
    void ActivateTurn(const TSharedPtr<FOGRunningWorldConstruction>& Candidate);
    void AdvanceReadAhead();
    void Observe(const TArray<FOGWorldEvent>& Events);
    void DefinitionsChanged(int64 Revision);
    void ReleaseWorld();
    void Background();
    void Foreground();
    void Deactivated();
    void Reactivated();
    void SuspendWorker();
    void ResumeWorker();
    void BeginSlice();
    void DrainCompleted();
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    IOGWorldStore* BoundStore=nullptr;
    TSharedPtr<FOGRunningWorldConstruction> Running;
    /** One bounded game-thread page reader. It never has a worker future. */
    TSharedPtr<FOGRunningWorldConstruction> Reading;
    TSharedPtr<FOGConstructionRounds> Rounds;
    FOGEntityId Cursor,InterruptedWork;
    TMap<FOGEntityId,uint64> AttemptEpoch;
    uint64 Generation=1,ContextEpoch=1;
    bool bInitialized=false,bBackground=false,bPaused=false,bNeedsScan=true,bWrapScan=false;
    bool bDeviceHold=true,bConserve=false,bInterrupted=false;
    FOGApplicationLifecycleState Lifecycle;
    FDelegateHandle DeactivateHandle,ReactivateHandle;
    FDelegateHandle DefinitionsHandle,BackgroundHandle,ForegroundHandle;
    FString TechnicalStatus;
};
