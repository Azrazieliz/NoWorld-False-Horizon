#pragma once

#include "CoreMinimal.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Content/OGDefinitionLibrary.h"
#include "Subsystems/WorldSubsystem.h"
#include "UObject/StrongObjectPtr.h"
#include "OGNativeWorldProjectileSubsystem.generated.h"

class IOGWorldStore;
class UStaticMesh;
struct FOGTurnBattleState;

/** Native custody for accepted independent deliveries. This subsystem owns
 * physical actors and source residency; the existing combat runtime alone
 * owns costs, packets, lifetimes and retirement. */
UCLASS()
class OFFLINEGAME_API UOGNativeWorldProjectileSubsystem : public UTickableWorldSubsystem
{
    GENERATED_BODY()
public:
    virtual void Initialize(FSubsystemCollectionBase&) override;
    virtual void Deinitialize() override;
    virtual void Tick(float DeltaSeconds) override;
    virtual TStatId GetStatId() const override;
    bool Launch(UOGWorldAbilityExecutionComponent& Source,const FOGEntityId& Cast,int32 Step,
        const FVector& Origin,const FVector& Direction,FString& Error);
    bool CaptureCheckpoint(const FOGTurnBattle& Candidate,TArray<FOGIndependentProjectileCheckpoint>& Out,FString& Error) const;
    bool PrepareRecovery(UOGGameCoreSubsystem& Owner,const FOGTurnBattle& Battle,
        const TArray<FOGIndependentProjectileCheckpoint>& Saved,FString& Error);
    bool CommitRecovery(FString& Error);
    bool HasPendingPhysicalSettlement() const;
    /** Core rechecks these immutable issued witnesses inside its canonical
     * mutation. Callers cannot manufacture contacts from unit identities. */
    bool ReadLaunchWitness(const AOGNativeWorldProjectile& Actor,const FOGTurnBattle& Battle,
        FOGResolvedCombatAction& Root,int32& Step,int32& Delivery,FVector& Origin,FVector& Direction,FString& Error) const;
    bool ReadContactWitness(const AOGNativeWorldProjectile& Actor,const FOGTurnBattle& Battle,
        FOGWorldProjectileView& View,FOGResolvedCombatAction& Root,FOGWorldAbilityStep& Step,
        FOGNativeProjectileHitWitness& Witness,FHitResult& Hit,FString& Error) const;
    bool ReadRetirementWitness(const AOGNativeWorldProjectile& Actor,const FOGTurnBattle& Battle,FName Reason,
        FOGWorldProjectileView& View,FOGResolvedCombatAction& Root,FString& Error) const;
    bool CompletePendingPhysicalWitness(const AOGNativeWorldProjectile& Actor,const FOGTurnBattle& Battle,FString& Error);
    static bool ValidateCheckpoint(const FOGTurnBattle& Battle,const FOGIndependentProjectileCheckpoint& Saved,FString& Error);
    UPROPERTY(BlueprintReadOnly) FString Status;
private:
    friend class AOGNativeWorldProjectile;
    friend class UOGGameCoreSubsystem;
    struct FSource
    {
        FOGContentId DefinitionId;
        FOGEntityId EarnedSourceOwner;
        FOGWorldAbilitySpecification Specification;
        TUniquePtr<FOGDefinitionConsumerLease> Lease;
        TArray<TUniquePtr<FOGDefinitionConsumerLease>> AdditionalLeases;
        TMap<int32,TStrongObjectPtr<UStaticMesh>> Meshes;
        bool ValidateResidency(FString& Error) const;
        bool ValidateAsset(const FSoftObjectPath& Path,FString& Error) const;
    };
    struct FFlight
    {
        FOGWorldProjectileView View;
        TWeakObjectPtr<AOGNativeWorldProjectile> Actor;
        TWeakObjectPtr<UOGWorldAbilityExecutionComponent> Issuer;
        TSharedPtr<FSource> Source;
        bool bPublished=false;
        bool bStagedLaunch=false;
        bool bPreparedRecovery=false;
        bool bHasPendingHit=false;
        bool bHandlingContact=false;
        bool bPendingWitnessCheckpointed=false;
        FVector StagedBaseOrigin=FVector::ZeroVector;
        FVector StagedBaseDirection=FVector::ZeroVector;
        FHitResult PendingHit;
        FOGNativeProjectileHitWitness HitWitness;
        FName PendingRetirement;
        int64 ObservedWorldMilliseconds=-1;
        int64 ObservationOrdinal=-1;
        TOptional<FOGIndependentProjectileCheckpoint> SavedGeometry;
    };
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    IOGWorldStore* BoundStore=nullptr;
    FOGEntityId BattleId;
    TMap<FOGContentId,TSharedPtr<FSource>> Sources;
    TMap<FOGEntityId,TSharedPtr<FFlight>> Flights;
    bool bPreparingRecovery=false;
    int64 NextObservationOrdinal=0;
    bool BindRuntime(UOGGameCoreSubsystem& Owner,const FOGTurnBattle& Battle,FString& Error);
    bool LaunchDelivery(UOGWorldAbilityExecutionComponent& Source,const FOGEntityId& Cast,int32 Step,int32 Delivery,
        const FVector& Origin,const FVector& Direction,FString& Error);
    bool AcquireSource(const FOGTurnBattle& Battle,const FOGEntityId& SourceUnit,const FOGWorldAbilitySpecification& Specification,
        int32 Step,TSharedPtr<FSource>& Out,FString& Error);
    bool SpawnProjection(FFlight& Flight,const FOGResolvedCombatAction& Accepted,
        const FOGIndependentProjectileCheckpoint* Saved,AActor* OriginalSource,FString& Error);
    bool CaptureFlight(const FFlight& Flight,const FOGWorldProjectileView& View,
        FOGIndependentProjectileCheckpoint& Out,FString& Error) const;
    bool ResolveSavedHit(FFlight& Flight,FString& Error);
    bool CompletePhysicalWitness(FFlight& Flight,FString& Error);
    bool IsFirstPending(const FFlight& Flight,const FOGTurnBattle& Battle,FString& Error) const;
    bool CanSimulate(const FFlight& Flight) const;
    void HandlePhysicalHit(AOGNativeWorldProjectile& Actor,const FHitResult& Hit);
    void HandleRangeExhausted(AOGNativeWorldProjectile& Actor);
    void HandleProjectionEnd(AOGNativeWorldProjectile& Actor);
    void HandleCommittedState(const FOGTurnBattleState& State,const FOGEntityId& Receipt);
    void ReconcilePublished(const FOGTurnBattle& Battle);
    void DestroyProjection(FFlight& Flight);
    void ReleaseRuntime();
};
