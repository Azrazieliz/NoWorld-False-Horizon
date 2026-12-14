#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "GameFramework/Actor.h"
#include "Combat/OGWorldAbilityDefinition.h"
#include "OGWorldAbilityExecutionComponent.generated.h"

class UOGGameCoreSubsystem;
class AController;
class FOGTurnBattle;
struct FOGPlayerBattleChoiceReview;
class UOGCanonicalCombatActorBindingComponent;
class UOGWorldAbilityExecutionComponent;
class UOGNativeTurnAgentComponent;
class USphereComponent;
class UBoxComponent;
class UCapsuleComponent;
class UShapeComponent;
class UStaticMeshComponent;
class UStaticMesh;
class UProjectileMovementComponent;
class UPrimitiveComponent;
class USceneComponent;
class UOGSharedMotionControllerComponent;
class USkeletalMeshComponent;
class USkeletalMesh;
class UOGNativeWorldProjectileSubsystem;

// A transient collision witness, never reconstructed from a Unit ID alone.
struct FOGWorldPhysicalContact
{
    FOGEntityId UnitId;
    TWeakObjectPtr<AActor> Body;
};

USTRUCT()
struct OFFLINEGAME_API FOGNativeProjectileCheckpoint
{
    GENERATED_BODY()
    UPROPERTY() int32 StepIndex=INDEX_NONE;
    UPROPERTY() FTransform Transform;
    UPROPERTY() FVector Velocity=FVector::ZeroVector;
    UPROPERTY() FVector LaunchOrigin=FVector::ZeroVector;
    UPROPERTY() float RemainingLifeSeconds=0;
    UPROPERTY() FOGEntityId GuidanceTargetId;
    UPROPERTY() bool bGuidanceHolding=false;
};
/** Durable evidence of one real blocking native collision. The paths identify
 * the observed body/component; they are never an instruction to create one. */
USTRUCT()
struct OFFLINEGAME_API FOGNativeProjectileHitWitness
{
    GENERATED_BODY()
    UPROPERTY() bool bHasActor=false;
    UPROPERTY() FString ActorPath;
    UPROPERTY() FString ActorClassPath;
    UPROPERTY() FName ComponentName;
    UPROPERTY() FString ComponentPath;
    UPROPERTY() FString ComponentClassPath;
    UPROPERTY() FOGEntityId UnitId;
    UPROPERTY() FOGEntityId FieldInstanceId;
    UPROPERTY() int64 ObservedWorldMilliseconds=-1;
    UPROPERTY() int64 ObservationOrdinal=-1;
    UPROPERTY() bool bLineOfSightEvaluated=false;
    UPROPERTY() bool bLineOfSightClear=false;
    UPROPERTY() bool bTargetDodgeInvulnerable=false;
    UPROPERTY() bool bFieldIdentityResolved=false;
    UPROPERTY() bool bBlockingHit=false;
    UPROPERTY() bool bStartPenetrating=false;
    UPROPERTY() FVector Location=FVector::ZeroVector;
    UPROPERTY() FVector ImpactPoint=FVector::ZeroVector;
    UPROPERTY() FVector Normal=FVector::ZeroVector;
    UPROPERTY() FVector ImpactNormal=FVector::ZeroVector;
    UPROPERTY() FVector TraceStart=FVector::ZeroVector;
    UPROPERTY() FVector TraceEnd=FVector::ZeroVector;
    UPROPERTY() FTransform BodyTransform;
    UPROPERTY() FTransform ComponentTransform;
    UPROPERTY() float Time=0;
    UPROPERTY() float Distance=0;
    UPROPERTY() float PenetrationDepth=0;
    UPROPERTY() int32 FaceIndex=INDEX_NONE;
    UPROPERTY() int32 Item=INDEX_NONE;
    UPROPERTY() FName BoneName;
    UPROPERTY() FName MyBoneName;
    UPROPERTY() bool bHasIncomingVelocity=false;
    UPROPERTY() FVector IncomingVelocity=FVector::ZeroVector;
    UPROPERTY() FString PhysicalMaterialPath;
    UPROPERTY() bool bHasCharacterBody=false;
    UPROPERTY() bool bHasSolidTraversal=false;
    UPROPERTY() FOGWorldSolidTraversal SolidTraversal;
};
/** Independent flight geometry belongs to the accepted delivery, not to the
 * owner's current cast. Deadlines remain in the one canonical World clock. */
USTRUCT()
struct OFFLINEGAME_API FOGIndependentProjectileCheckpoint
{
    GENERATED_BODY()
    UPROPERTY() FOGWorldProjectileView Projectile;
    UPROPERTY() FTransform Transform;
    UPROPERTY() FVector Velocity=FVector::ZeroVector;
    UPROPERTY() bool bHasPendingHit=false;
    UPROPERTY() bool bHasCollisionWitness=false;
    UPROPERTY() FName CollisionProfile;
    UPROPERTY() float CollisionRadius=0;
    UPROPERTY() EOGWorldProjectileShape CollisionShape=EOGWorldProjectileShape::Sphere;
    UPROPERTY() FVector CollisionBoxHalfExtents=FVector::ZeroVector;
    UPROPERTY() float CollisionCapsuleHalfHeight=0;
    UPROPERTY() FOGEntityId GuidanceTargetId;
    UPROPERTY() bool bGuidanceHolding=false;
    UPROPERTY() uint8 CollisionEnabled=0;
    UPROPERTY() TEnumAsByte<ECollisionChannel> CollisionObjectType=ECC_WorldDynamic;
    UPROPERTY() TArray<TEnumAsByte<ECollisionResponse>> CollisionResponses;
    UPROPERTY() FOGNativeProjectileHitWitness PendingHit;
    /** Only these committed passage ordinals may currently suppress a single primitive. */
    UPROPERTY() TArray<int64> ActiveSolidTransits;
    UPROPERTY() FName PendingRetirement;
    UPROPERTY() int64 ObservedWorldMilliseconds=-1;
    UPROPERTY() int64 ObservationOrdinal=-1;
};
USTRUCT()
struct OFFLINEGAME_API FOGWorldCastPresentationCheckpoint
{
    GENERATED_BODY()
    UPROPERTY() FOGEntityId CastId;
    UPROPERTY() TSet<int32> SpawnedSteps;
    UPROPERTY() TArray<FOGNativeProjectileCheckpoint> Projectiles;
    UPROPERTY() TMap<int32,FVector> PreviousStarts;
    UPROPERTY() TMap<int32,FVector> PreviousEnds;
};
USTRUCT()
struct OFFLINEGAME_API FOGCombatBodyCheckpoint
{
    GENERATED_BODY()
    UPROPERTY() FOGEntityId UnitId;
    /** Exact installed body representation captured with this geometry; legacy images do not contain this field. */
    UPROPERTY() FString SourceActorClassPath;
    UPROPERTY() FTransform Transform;
    UPROPERTY() bool bCharacterMovement=false;
    UPROPERTY() FVector Velocity=FVector::ZeroVector;
    UPROPERTY() uint8 MovementMode=0;
    UPROPERTY() uint8 CustomMovementMode=0;
    /** Optional in older images; an explicit native visibility witness. */
    UPROPERTY() bool bHasActorHiddenState=false;
    UPROPERTY() bool bActorHidden=false;
};
USTRUCT()
struct OFFLINEGAME_API FOGWorldEncounterPresentationCheckpoint
{
    GENERATED_BODY()
    UPROPERTY() TArray<FOGCombatBodyCheckpoint> Bodies;
    UPROPERTY() TArray<FOGWorldCastPresentationCheckpoint> Casts;
    UPROPERTY() TArray<FOGIndependentProjectileCheckpoint> IndependentProjectiles;
};

/** Physical projectile for an already accepted source cast. No damage numbers or ownership live here. */
UCLASS(NotBlueprintable)
class OFFLINEGAME_API AOGNativeWorldProjectile : public AActor
{
    GENERATED_BODY()
public:
    AOGNativeWorldProjectile();
    virtual void Tick(float DeltaSeconds) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    bool CaptureCheckpoint(FOGNativeProjectileCheckpoint& Out) const;
    bool RestoreCheckpoint(const FOGNativeProjectileCheckpoint& State,FString& Error);
    void SetAcceptedRemainingLife(float Seconds);
private:
    friend class UOGWorldAbilityExecutionComponent;
    friend class UOGNativeWorldProjectileSubsystem;
    bool InitializeAcceptedStep(UOGWorldAbilityExecutionComponent* Source,const FOGEntityId& Cast,int32 Step,
        const FOGWorldAbilityStep& Specification,const FVector& Direction,FString& Error);
    UPROPERTY() TObjectPtr<UShapeComponent> Collision;
    UPROPERTY() TObjectPtr<USphereComponent> SphereCollision;
    UPROPERTY() TObjectPtr<UBoxComponent> BoxCollision;
    UPROPERTY() TObjectPtr<UCapsuleComponent> CapsuleCollision;
    UPROPERTY() TObjectPtr<UStaticMeshComponent> Visual;
    UPROPERTY() TObjectPtr<UProjectileMovementComponent> Movement;
    TWeakObjectPtr<UOGWorldAbilityExecutionComponent> Source;
    FOGEntityId CastId;
    int32 StepIndex=INDEX_NONE;
    FVector LaunchOrigin=FVector::ZeroVector;
    float MaximumTravelCentimeters=0;
    float RecoveryRemainingLife=0;
    bool bRecoveryPaused=false;
    TWeakObjectPtr<UOGNativeWorldProjectileSubsystem> IndependentRuntime;
    FOGEntityId IndependentProjectileId;
    bool bIndependent=false;
    bool bIndependentPublished=false;
    bool bIndependentPaused=true;
    FVector IndependentVelocity=FVector::ZeroVector;
    FName IndependentCollisionProfile;
    float IndependentCollisionRadius=0;
    float IndependentSpeed=0;
    float IndependentGravityScale=0;
    TWeakObjectPtr<UStaticMesh> IndependentMesh;
    FTransform IndependentVisualTransform;
    uint8 IndependentCollisionEnabled=0;
    TEnumAsByte<ECollisionChannel> IndependentCollisionObjectType=ECC_WorldDynamic;
    TArray<TEnumAsByte<ECollisionResponse>> IndependentCollisionResponses;
    FOGWorldProjectileTrajectory Trajectory;
    FOGEntityId GuidanceBattleId,GuidanceTargetId;
    TWeakObjectPtr<UOGCanonicalCombatActorBindingComponent> GuidanceBinding;
    ECollisionChannel GuidanceVisibilityChannel=ECC_Visibility;
    bool bGuidanceHolding=false;
    bool bGuidanceSuppressed=false;
    TArray<int64> ActiveSolidTransits;
    TArray<TWeakObjectPtr<UPrimitiveComponent>> IgnoredSolidComponents;
    bool AdvanceSolidTransit(float Delta,const FOGWorldProjectileView& View,FString& Error);
    void ClearSolidIgnores();
    bool ConfigureTrajectory(const FOGWorldAbilityStep& Spec,const FOGResolvedCombatAction& Accepted,
        const FOGEntityId& Battle,FString& Error);
    bool HasOriginalCollisionGeometry() const;
    bool UpdateGuidance(float DeltaSeconds,FString& Error);
    bool InitializeIndependent(UOGNativeWorldProjectileSubsystem& Runtime,const FOGWorldProjectileView& Projectile,
        const FOGWorldAbilityStep& Specification,const FOGResolvedCombatAction& Accepted,
        UStaticMesh* Mesh,AActor* OriginalSource,FString& Error);
    bool CaptureIndependent(FOGIndependentProjectileCheckpoint& Out,FString& Error) const;
    bool RestoreIndependent(const FOGIndependentProjectileCheckpoint& State,FString& Error);
    void SetIndependentProjection(bool Published,bool Paused);
    UFUNCTION() void OnPhysicalHit(UPrimitiveComponent* HitComponent,AActor* Other,UPrimitiveComponent* OtherComponent,FVector NormalImpulse,const FHitResult& Hit);
};

/** One reusable actor receiver for every admitted character/NPC. Mechanics remain in the shared executor. */
UCLASS(ClassGroup=(OfflineGame),meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGWorldAbilityExecutionComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UOGWorldAbilityExecutionComponent();
    UPROPERTY(VisibleInstanceOnly,BlueprintReadOnly) FString Status;
    bool BeginNativeAction(const FOGResolvedCombatAction& Root,bool FromCanonicalAI,FString& Error,
        const FOGPlayerBattleChoiceReview* Review=nullptr);
    bool HasActiveCast() const { return ActiveCast.IsValid(); }
    FOGEntityId GetActiveCastId() const { return ActiveCast; }
    void CancelActiveCast();
    bool IsRecoveryPaused() const;
    void CapturePresentationCheckpoint(FOGWorldCastPresentationCheckpoint& Out) const;
    bool CanRecoverAcceptedCast(const FOGWorldCastPresentationCheckpoint& State,FString& Error);
    bool RecoverAcceptedCast(const FOGWorldCastPresentationCheckpoint& State,FString& Error);
protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void TickComponent(float,ELevelTick,FActorComponentTickFunction*) override;
private:
    friend class UOGCanonicalCombatActorBindingComponent;
    void CancelCastForBody(const FOGEntityId& Battle,const FOGEntityId& Unit,const FOGEntityId& ExpectedCast);
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    FOGEntityId ActiveCast;
    FOGEntityId BattleId;
    FOGResolvedCombatAction Root;
    FOGWorldAbilitySpecification Specification;
    int64 StartedAt=0;
    TSet<int32> Completed;
    TSet<int32> SpawnedProjectiles;
    TArray<TWeakObjectPtr<AOGNativeWorldProjectile>> Projectiles;
    TMap<int32,FVector> PreviousStarts,PreviousEnds;
    bool bEndingLocal=false;
    bool bSourceMotionFinished=false;
    bool bTracksSourceMotion=false;
    TWeakObjectPtr<UOGSharedMotionControllerComponent> SourceMotion;
    FName SourceMotionAction,SourceMotionId;
    uint64 SourcePlaybackGeneration=0;
    struct FAcceptedNativePart
    {
        TWeakObjectPtr<USkeletalMeshComponent> Part;
        TWeakObjectPtr<USkeletalMesh> Mesh;
    };
    TArray<FAcceptedNativePart> SourceParts;
    friend struct FOGNativeCombatExecutionTestAccess;
    friend class UOGGameCoreSubsystem;
    friend class UOGNativeWorldProjectileSubsystem;
    bool AdoptCommittedNativeStart(const FOGEntityId& Battle,const FOGEntityId& Cast,FString& Error);
    friend class AOGNativeWorldProjectile;
    friend class UOGNativeTurnAgentComponent;
    bool ReadAuthoredTargetApproach(const FOGWorldAbilitySpecification& Spec,AActor& Focus,bool& bNeedsApproach,
        float& AcceptanceRange,FString& Error) const;
    bool ResolveProjectileLaunchOrigin(const FOGWorldAbilityStep& Step,FVector& Origin,FString& Error) const;
    bool CommitProjectileContact(const AOGNativeWorldProjectile* Projectile,const FOGEntityId& Cast,int32 Step,
        AActor* Contact,const FVector& ContactPoint,FString& Error);
    bool ResumePreparedRecoveredCast(const FOGEntityId& Cast,FString& Error);
    void PausePreparedRecoveredCast();
    struct FPendingWorldStart
    {
        const FOGResolvedCombatAction* Action=nullptr;
        const FOGPlayerBattleChoiceReview* ReviewedChoice=nullptr;
        const FOGWorldAbilitySpecification* Specification=nullptr;
        FOGEntityId Battle;
        TWeakObjectPtr<AController> Controller;
        bool bHadController=false;
        bool bFromAI=false;
    };
    const FPendingWorldStart* PendingStart=nullptr;
    bool bStartingNativeAction=false;
    bool HasStartControl(const FOGEntityId& Source,bool FromAI) const;
    bool OwnsPendingStart(const FOGTurnBattle& Battle,const FOGResolvedCombatAction& Action) const;
    bool OwnsAcceptedImpact(const FOGEntityId& Battle,const FOGResolvedCombatAction& Accepted,int32 Step) const;
    bool IsAcceptedBodyCurrent() const;
    bool TrackAcceptedMotion(FString& Error);
    bool CaptureSourceRig(UOGSharedMotionControllerComponent& Motion,FString& Error);
    void ClearSourceMotionTracking();
    void HandleSourceMotionFinished(UOGSharedMotionControllerComponent* Source,FName Action,FName MotionId);
    bool ResolveRuntime(FString& Error);
    USceneComponent* TracePart(const FOGWorldAbilityStep& Step,FName& Start,FName& End,FString& Error) const;
    void QueryContacts(const FOGWorldAbilityStep&,int32 StepIndex,TArray<FOGWorldPhysicalContact>& Out);
    bool CommitContacts(int32 Step,const TArray<FOGWorldPhysicalContact>& Contacts,FString& Error);
    void EndLocalCast(bool CompletedNormally=false);
};
