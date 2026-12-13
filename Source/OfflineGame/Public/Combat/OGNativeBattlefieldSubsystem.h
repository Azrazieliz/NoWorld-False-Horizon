#pragma once

#include "CoreMinimal.h"
#include "Combat/OGNativeCombatField.h"
#include "Components/ActorComponent.h"
#include "Subsystems/WorldSubsystem.h"
#include "UObject/StrongObjectPtr.h"
#include "OGNativeBattlefieldSubsystem.generated.h"

class UOGGameCoreSubsystem;
class IOGWorldStore;
class FOGTurnBattle;
class UShapeComponent;
class AOGNativeWorldProjectile;
struct FHitResult;
struct FOGTurnBattleState;

/** Installed field actors declare their genuine renderer components here.
 * This component supplies no mesh, material, volume, contact or damage. */
UCLASS(Blueprintable,ClassGroup=(OfflineGame),meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGNativeBattlefieldPresentationComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> RendererComponentNames;
    UPROPERTY(VisibleInstanceOnly,BlueprintReadOnly) FOGNativeFieldInstance AcceptedField;
    /** A source adapter must explicitly represent recipient-local exclusions
     * when another actual field changes this field's visible boundaries. */
    UFUNCTION(BlueprintNativeEvent,Category="Combat|Field")
    bool CanPresentField(const FOGNativeCombatFieldSpecification& Specification,
        const FOGNativeFieldInstance& Field,const TArray<FOGNativeFieldInstance>& Fields,FString& Error) const;
    virtual bool CanPresentField_Implementation(const FOGNativeCombatFieldSpecification&,
        const FOGNativeFieldInstance&,const TArray<FOGNativeFieldInstance>&,FString&) const;
    UFUNCTION(BlueprintImplementableEvent,Category="Combat|Field")
    void PresentField(const FOGNativeCombatFieldSpecification& Specification,
        const FOGNativeFieldInstance& Field,const TArray<FOGNativeFieldInstance>& Fields);
    /** Same volume composition used by mechanical point interception. */
    UFUNCTION(BlueprintPure,Category="Combat|Field")
    bool QueryAcceptedPoint(const FOGNativeCombatFieldSpecification& Specification,FVector Position,bool& Inside) const;
    bool ValidateActualPresentation(const FOGDefinitionConsumerLease& Source,FString& Error) const;
};

/** Physical projection of fields owned by the one canonical combat engine. */
UCLASS()
class OFFLINEGAME_API UOGNativeBattlefieldSubsystem : public UTickableWorldSubsystem
{
    GENERATED_BODY()
public:
    virtual void Initialize(FSubsystemCollectionBase&) override;
    virtual void Deinitialize() override;
    virtual void Tick(float DeltaSeconds) override;
    virtual TStatId GetStatId() const override;
    void BindBattle(UOGGameCoreSubsystem& Core,FOGTurnBattle& Battle);
    bool BeginAction(UOGGameCoreSubsystem& Core,FOGTurnBattle& Battle,FString& Error);
    /** Query only the current retained projections; no actor/source creation,
     * loading, presentation callback or active transform mutation. */
    bool BeginReadOnlyPreviewAction(UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle,FString& Error);
    bool HasPendingObservations(const FOGTurnBattle& Battle,bool& Changed,FString& Error);
    /** Authenticate a real blocking collision against one committed field
     * inclusion component. A successful no-match returns an empty identity. */
    bool TryResolveProjectileInterception(const AOGNativeWorldProjectile& Projectile,const FHitResult& Hit,
        FOGEntityId& FieldInstanceId,FString& Error) const;
    /** Authenticate all active steering volumes against their committed geometry
     * before deriving the current independent flight's direction-rate. */
    bool ResolveProjectileSteering(const FOGTurnBattle& Battle,const FOGEntityId& Projectile,const FVector& Point,
        FVector& DirectionRate,FString& Error) const;
    bool PrepareCommit(const FOGTurnBattle& Battle,FString& Error);
    void Commit(const FOGTurnBattle& Battle);
    void Rollback();
    bool Recover(UOGGameCoreSubsystem& Core,FOGTurnBattle& Battle,FString& Error);
    UPROPERTY(BlueprintReadOnly) FString Status;
private:
    friend class UOGGameCoreSubsystem;
    struct FSource
    {
        FOGNativeCombatFieldSpecification Specification;
        TStrongObjectPtr<UClass> ActorClass;
        TUniquePtr<FOGDefinitionConsumerLease> Lease;
    };
    struct FProjection
    {
        TWeakObjectPtr<AActor> Actor;
        TWeakObjectPtr<UOGNativeBattlefieldPresentationComponent> Presentation;
        TArray<TWeakObjectPtr<UShapeComponent>> Geometry;
        TSharedPtr<FSource> Source;
        FOGNativeFieldInstance Field;
        bool bActorTick=false,bCollision=false;
        TArray<TPair<TWeakObjectPtr<UActorComponent>,bool>> ComponentTicks;
    };
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    IOGWorldStore* BoundStore=nullptr;
    FOGEntityId BattleId;
    bool bStaging=false,bProjecting=false,bReadOnlyPreview=false;
    TMap<FOGContentId,TSharedPtr<FSource>> Sources;
    TMap<FOGContentId,FString> SourceFailures;
    TMap<FOGEntityId,TSharedPtr<FProjection>> Active;
    TMap<FOGEntityId,TSharedPtr<FProjection>> Staged;
    TArray<FOGNativeFieldInstance> PreparedFields;
    bool PrepareSources(const FOGTurnBattle& Battle,FString& Error);
    bool CaptureWitness(const FOGTurnBattleState&,const FOGNativeCombatFieldSpecification&,
        FOGNativeFieldInstance&,FString& Error);
    bool ResolveTransform(const FOGTurnBattleState&,const FOGNativeCombatFieldSpecification&,
        FOGNativeFieldInstance&,FTransform& Out,FString& Error) const;
    bool StageProjection(const FOGNativeCombatFieldSpecification&,FOGNativeFieldInstance&,
        const FTransform&,TSharedPtr<FProjection>& Out,FString& Error);
    void DestroyProjection(TSharedPtr<FProjection>& Projection);
    void ReleaseRuntime();
};

/** Database and native field changes share a lexical action lifetime. */
class OFFLINEGAME_API FOGNativeBattlefieldTransaction
{
public:
    FOGNativeBattlefieldTransaction()=default;
    FOGNativeBattlefieldTransaction(const FOGNativeBattlefieldTransaction&)=delete;
    FOGNativeBattlefieldTransaction& operator=(const FOGNativeBattlefieldTransaction&)=delete;
    FOGNativeBattlefieldTransaction(FOGNativeBattlefieldTransaction&& Other) noexcept
        : Runtime(Other.Runtime) { Other.Runtime.Reset(); }
    ~FOGNativeBattlefieldTransaction();
    bool Begin(UOGGameCoreSubsystem& Core,FOGTurnBattle& Battle,FString& Error);
    bool BeginReadOnlyPreview(UOGGameCoreSubsystem& Core,FOGTurnBattle& Battle,FString& Error);
    bool Prepare(const FOGTurnBattle& Battle,FString& Error);
    void Commit(const FOGTurnBattle& Battle);
private:
    TWeakObjectPtr<UOGNativeBattlefieldSubsystem> Runtime;
};
