#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "Core/OGEntityId.h"
#include "Content/OGContentId.h"
#include "Runtime/OGApplicationLifecycleState.h"
#include "OGGameIntelligenceSubsystem.generated.h"

class UOGGameCoreSubsystem;
class IOGWorldStore;
struct FOGWorldEvent;
struct FOGRunningIntelligenceJob;
struct FOGIntelligenceWorkSchedule;
struct FOGRunningCanonicalIdentityLink;
struct FOGCombatCandidateScenario;
struct FOGCombatCandidateGrant;
struct FOGCombatCandidateEvaluationResult;

/** Local cooperative host over installed responsibilities and the existing
 * canonical game runtime. Worker threads receive immutable JSON and copied
 * source locators, never WorldStore, Actors, UObjects or gameplay authority. */
UCLASS(Config=Game)
class OFFLINEGAME_API UOGGameIntelligenceSubsystem : public UGameInstanceSubsystem, public FTickableGameObject
{
    GENERATED_BODY()
public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;
    virtual void Tick(float DeltaTime) override;
    virtual bool IsTickable() const override;
    virtual TStatId GetStatId() const override;
    virtual UWorld* GetTickableGameObjectWorld() const override { return GetWorld(); }
    /** Host work policy; modifies scheduling only, never canonical World time. */
    void SetWorkPaused(bool bPaused);
    /** Canonical explicit cancellation; no completed gameplay is undone. */
    bool CancelJob(const FOGEntityId& Job,FString& Error);
    /** Read-only entry point for installed native planners. Uses the active
     * canonical encounter and the perspective's actual complete model belief. */
    bool EvaluateCombatCandidates(const FOGEntityId& Perspective,FName ModelFactKey,
        const TArray<FOGCombatCandidateScenario>& Scenarios,const FOGCombatCandidateGrant& Grant,
        FOGCombatCandidateEvaluationResult& Out,FString& Error) const;
    /** For isolated diagnostics; never normal player-facing status text. */
    const FString& GetTechnicalStatus() const { return LastTechnicalStatus; }
private:
    UPROPERTY(Config) int32 MaximumConcurrentJobs=1;
    UPROPERTY(Config) int32 MaximumReceiptEventsPerPump=32;
    UPROPERTY(Config) int32 MaximumSemanticAdmissionsPerPump=8;
    UPROPERTY(Config) int32 MaximumPendingJobsExaminedPerPump=64;
    UPROPERTY(Config) int64 MaximumProcessMemoryBytes=536870912;
    void Observe(const TArray<FOGWorldEvent>& Events);
    void DefinitionsChanged(int64 Revision);
    void ReleaseWorld();
    void Background();
    void Foreground();
    void Deactivated();
    void Reactivated();
    void PauseWorkers();
    void ResumeWorkers();
    void DrainCompleted();
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    IOGWorldStore* BoundStore=nullptr;
    TArray<TSharedPtr<FOGRunningIntelligenceJob>> Running;
    TArray<TSharedPtr<FOGRunningCanonicalIdentityLink>> RunningIdentities;
    TSharedPtr<FOGIntelligenceWorkSchedule> Schedule;
    UPROPERTY(Config) int32 MaximumIdentityCandidatesPerPump=4;
    TArray<FOGContentId> IdentityCandidates,DeferredIdentities;
    uint64 IdentityPassEpoch=0;
    uint64 IdentityDeviceEpoch=0;
    int32 IdentityCursor=0;
    bool bIdentityCatalogueDirty=true,bYieldToGameplay=false;
    FOGEntityId PendingScanAfter;
    uint64 SourceEpoch=1;
    bool bPendingScanComplete=false;
    uint64 Generation=1,ContextEpoch=1;
    int64 ProcessMemoryBytes=0;
    FOGEntityId SemanticAdmissionCursor;
    bool bInitialized=false,bBackground=false,bWorkPaused=false,bNeedsIngestion=true;
    bool bDeviceHold=true,bWaitingForDeviceIdentity=false;
    double NextDispatchAt=0;
    FOGApplicationLifecycleState Lifecycle;
    bool bNeedsContentReconciliation=true;
    FDelegateHandle DefinitionsHandle,BackgroundHandle,ForegroundHandle;
    FDelegateHandle DeactivateHandle,ReactivateHandle;
    FString LastTechnicalStatus;
};
