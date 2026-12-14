#pragma once
#include "CoreMinimal.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Content/OGDefinitionLibrary.h"
#include "Combat/OGWorldActionRuntime.h"
#include "Engine/EngineTypes.h"
#include "OGWorldAbilityDefinition.generated.h"

UENUM(BlueprintType)
enum class EOGCombatExecutionMode : uint8 { Turn, World };
UENUM(BlueprintType)
enum class EOGWorldAbilityDelivery : uint8 { Direct, Sphere, MeleeSweep, Projectile };
UENUM(BlueprintType)
enum class EOGWorldAbilityCostTiming : uint8 { Unspecified, AcceptedStart, FirstContact };
UENUM(BlueprintType)
enum class EOGWorldProjectileLifetime : uint8 { CastBound, Independent };
UENUM(BlueprintType)
enum class EOGWorldProjectileContinuation : uint8 { Unspecified, Retire, Continue };
UENUM(BlueprintType)
enum class EOGWorldProjectileSourceRequirement : uint8
{ Unspecified, AcceptedLaunch, LivingSource, CurrentGrantAndCapabilities };
UENUM(BlueprintType)
enum class EOGWorldProjectileModeExit : uint8 { Unspecified, Retire, PauseUntilWorld };
UENUM(BlueprintType)
enum class EOGWorldDeliverySettlement : uint8 { Unspecified, SourceActionEnd, AfterLastDelivery };
UENUM(BlueprintType)
enum class EOGWorldProjectileShape : uint8 { Sphere, Box, Capsule };
UENUM(BlueprintType)
enum class EOGWorldProjectileGuidance : uint8 { Ballistic, TrackAcceptedTarget };
UENUM(BlueprintType)
enum class EOGWorldProjectileTargetLoss : uint8 { Unspecified, ContinueVelocity, HoldPosition };
UENUM(BlueprintType)
enum class EOGCooldownClockBoundary : uint8 { Unspecified, NextNativeBoundary };

/** Native delivery geometry and steering are authored independently from the
 * packet. Steering never asserts that an impact occurred. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldProjectileTrajectory
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldProjectileShape Shape=EOGWorldProjectileShape::Sphere;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector BoxHalfExtents=FVector::ZeroVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float CapsuleHalfHeight=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldProjectileGuidance Guidance=EOGWorldProjectileGuidance::Ballistic;
    /** Index in the original accepted action's target list, never a new target search. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 AcceptedTargetIndex=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float TurnDegreesPerSecond=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bPredictTargetVelocity=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float MaximumPredictionSeconds=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireCurrentLineOfSight=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldProjectileTargetLoss OnTargetUnavailable=EOGWorldProjectileTargetLoss::Unspecified;
    bool Validate(float Radius,FString& Error) const;
};

/** An independently launched packet delivery still belongs to its original
 * accepted ability. A terminal collision consumes that one authored step;
 * explicit material deflections retain the same unconsumed delivery. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldProjectileLifecycle
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldProjectileLifetime Lifetime=EOGWorldProjectileLifetime::CastBound;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 LifetimeMilliseconds=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldProjectileContinuation OnCastCompleted=EOGWorldProjectileContinuation::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldProjectileContinuation OnCastCancelled=EOGWorldProjectileContinuation::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldProjectileSourceRequirement SourceRequirement=EOGWorldProjectileSourceRequirement::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldProjectileModeExit OnModeExit=EOGWorldProjectileModeExit::Unspecified;
    /** Encounter authority ends before any later physical impact. The author
     * must explicitly retire this encounter's delivery at that boundary. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRetireAtEncounterEnd=false;
    bool Validate(FString& Error) const;
};

/** An actual native material can deflect an independently retained delivery.
 * This changes its physical velocity, never its original ownership or damage. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldProjectileSurfaceResponse
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TSoftObjectPtr<class UPhysicalMaterial> PhysicalMaterial;
    /** Authored fraction of the incoming speed; no energy is invented. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float SpeedRetention=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bEnvironmentOnly=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bSuppressFurtherGuidance=false;
    /** Physical reflection alone never transfers attribution. This permits an explicitly authored field to claim the delivery. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowOwnershipTransfer=false;
    bool Validate(FString& Error) const;
    bool Reflect(const FVector& Incoming,const FVector& Normal,FVector& Out,FString& Error) const;
};

/** Exact simple-solid chord and swept-sphere clearance. A component with
 * several physics primitives is not admitted by this representation. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldSolidTraversal
{
    GENERATED_BODY()
    UPROPERTY() FString ComponentPath;
    UPROPERTY() FString ComponentClassPath;
    UPROPERTY() FTransform ComponentTransform;
    UPROPERTY() EOGWorldProjectileShape Shape=EOGWorldProjectileShape::Sphere;
    // Scaled box half extents, sphere radius X, or capsule radius X and half height Z.
    UPROPERTY() FVector Extent=FVector::ZeroVector;
    UPROPERTY() FString MaterialPath;
    UPROPERTY() FVector Entry=FVector::ZeroVector;
    /** Analytic geometric entry; Entry remains the unmodified native impact witness. */
    UPROPERTY(BlueprintReadOnly) FVector MaterialEntry=FVector::ZeroVector;
    UPROPERTY() FVector Exit=FVector::ZeroVector;
    UPROPERTY() FVector CenterEntry=FVector::ZeroVector;
    UPROPERTY() FVector CenterExit=FVector::ZeroVector;
    UPROPERTY() FVector Direction=FVector::ZeroVector;
    UPROPERTY() double ProjectileRadius=0;
    UPROPERTY() double Thickness=0;
    bool Solve();
    bool Validate() const;
    bool ContainsCenter(const FVector& Center) const;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldBodyPassRule
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TSoftObjectPtr<class UPhysicalMaterial> PhysicalMaterial;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 CapacityCost=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double MinimumFacingCosine=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double SpeedRetention=1;
    /** Explicitly opt in to non-character simple solids. Legacy rules remain body-only. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowEnvironment=false;
    /** Zero means no additional authored thickness limit. Capacity is still charged. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double MaximumThicknessCentimeters=0;
    /** Additional integer capacity units, rounded upward after multiplying by actual cm. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double CapacityCostPerCentimeter=0;
    bool TraversalCost(const FOGWorldSolidTraversal& Geometry,int32& Out) const;
    bool Accepts(const FString& Material,const FVector& Velocity,const FVector& Normal) const;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldBodyPass
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId UnitId;
    UPROPERTY(BlueprintReadOnly) int32 RuleIndex=INDEX_NONE;
    UPROPERTY(BlueprintReadOnly) int64 Observation=-1;
    UPROPERTY(BlueprintReadOnly) int64 Sequence=-1;
    UPROPERTY() bool bHasSolidTraversal=false;
    UPROPERTY() FOGWorldSolidTraversal SolidTraversal;
    UPROPERTY() int32 PaidCapacity=0;
    /** True only where the existing body packet actually settled. */
    UPROPERTY() bool bSettledBody=false;
};

/** Ordered deliveries share the source step's timing/geometry and partition
 * its original packet repeats. They do not duplicate an action or its costs. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldProjectileDelivery
{
    GENERATED_BODY()
    /** Relative to the actual aimed launch frame; distances remain native cm. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FTransform LaunchTransform;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeAbilityPacketSlice> Packets;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldAbilityStep
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 OpensAtMilliseconds=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ClosesAtMilliseconds=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldAbilityDelivery Delivery=EOGWorldAbilityDelivery::Direct;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeAbilityPacketSlice> Packets;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float RangeCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float RadiusCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireLineOfSight=true;
    /** Only a source-authored undodgeable impact bypasses the native dodge window. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bIgnoreDodgeInvulnerability=false;
    /** Empty selects the character's native mesh; explicit names must resolve uniquely. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName TraceComponentName;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName StartSocket;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName EndSocket;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TEnumAsByte<ECollisionChannel> TraceChannel=ECC_Pawn;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TEnumAsByte<ECollisionChannel> VisibilityChannel=ECC_Visibility;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ProjectileCollisionProfile;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float ProjectileSpeed=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float ProjectileGravityScale=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TSoftObjectPtr<class UStaticMesh> ProjectileMesh;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FTransform ProjectileMeshTransform;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGWorldProjectileLifecycle ProjectileLifecycle;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGWorldProjectileTrajectory ProjectileTrajectory;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 BodyPassCapacity=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldBodyPassRule> BodyPassRules;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumSurfaceDeflections=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldProjectileSurfaceResponse> ProjectileSurfaceResponses;
    /** Empty preserves the original single-delivery contract and identity. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldProjectileDelivery> ProjectileDeliveries;
    int32 GetProjectileDeliveryCount() const { return ProjectileDeliveries.IsEmpty()?1:ProjectileDeliveries.Num(); }
    bool IsProjectileDeliveryIndex(int32 Index) const { return Index>=0 && Index<GetProjectileDeliveryCount(); }
    const TArray<FOGNativeAbilityPacketSlice>& GetProjectilePackets(int32 Index) const
    { return ProjectileDeliveries.IsEmpty()?Packets:ProjectileDeliveries[Index].Packets; }
    bool ValidateProjectileDeliveries(FString& Error) const;
    bool ResolveProjectileLaunch(int32 Index,const FVector& Origin,const FVector& Direction,
        FVector& OutOrigin,FVector& OutDirection,FString& Error) const;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldAbilitySpecification
{
    GENERATED_BODY()
    bool ReadGuidanceTargets(const TArray<FOGEntityId>& AcceptedTargets,TArray<FOGEntityId>& Out,FString& Error) const;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SkillId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId IdentityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId VersionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName MotionSemantic;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldAbilityCostTiming CostTiming=EOGWorldAbilityCostTiming::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 DurationMilliseconds=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 CooldownMilliseconds=0;
    /** Optional exact source-authored milliseconds / owner actions. Both
     * values zero keep the existing no-conversion boundary. The original
     * complete cooldowns must agree with this ratio. Fractions are retained
     * between transitions, and readiness occurs at the next native frontier. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 CooldownWorldMillisecondsNumerator=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 CooldownOwnerActionsDenominator=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGCooldownClockBoundary CooldownClockBoundary=EOGCooldownClockBoundary::Unspecified;
    bool HasCooldownClockConversion() const { return CooldownWorldMillisecondsNumerator>0 && CooldownOwnerActionsDenominator>0; }
    bool ReadCooldownClockUnits(int64& UnitsPerWorldMillisecond,int64& UnitsPerOwnerAction,FString& Error) const;
    /** This exact authored skill may be invoked as a reserve-member QTE. Its native
     * readiness, resources, capabilities and targets remain the eligibility authority. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bPartyAssist=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bHasPartyEntryTransform=false;
    /** Relative to the controlled member's current body, from this ability's source. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FTransform PartyEntryTransform;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> RequiredPresentPartyVersions;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRefundCostsOnCancel=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bCancelledCastCountsAsOwnerAction=false;
    /** Required when a projectile can outlive the source action. It locates
     * the original after-effects/resource grants, not a second owner action. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldDeliverySettlement IndependentDeliverySettlement=EOGWorldDeliverySettlement::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGWorldActionState TraversalAndCancel;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldAbilityStep> Steps;
    bool Matches(const FOGCombatUnitState& Unit) const;
    bool AcceptsDefinitionId(const FOGContentId& Id) const;
    bool OverlapsSourceScope(const FOGWorldAbilitySpecification& Other) const;
    bool Validate(FString& Error) const;
    bool ValidatePackets(const FOGNativeAbilityDefinition& Ability,FString& Error) const;
};
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGWorldAbilityDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGWorldAbilityDefinition() { System=TEXT("world_ability"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGWorldAbilitySpecification Specification;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldAbilityCastView
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId CastId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId SourceUnitId;
    UPROPERTY(BlueprintReadOnly) FOGContentId SkillId;
    UPROPERTY(BlueprintReadOnly) int64 StartedAtMilliseconds=0;
    UPROPERTY(BlueprintReadOnly) int64 EndsAtMilliseconds=0;
    UPROPERTY(BlueprintReadOnly) int32 CompletedSteps=0;
    UPROPERTY(BlueprintReadOnly) bool bCostsPaid=false;
};

/** Encounter-owned launch authority. Live native geometry is saved separately
 * and may never be recreated from this launch origin after an existing flight. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldProjectileOwnershipTransfer
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId PriorOwner;
    UPROPERTY(BlueprintReadOnly) FOGEntityId NewOwner;
    UPROPERTY(BlueprintReadOnly) FOGContentId FieldDefinition;
    UPROPERTY(BlueprintReadOnly) FOGEntityId FieldInstance;
    UPROPERTY(BlueprintReadOnly) FOGEntityId FieldAction;
    UPROPERTY(BlueprintReadOnly) int64 Observation=-1;
    UPROPERTY(BlueprintReadOnly) int64 Sequence=-1;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldProjectileView
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId ProjectileId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId CastId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId SourceUnitId;
    UPROPERTY(BlueprintReadOnly) FOGContentId SkillId;
    UPROPERTY(BlueprintReadOnly) FOGContentId AcceptedVersion;
    UPROPERTY(BlueprintReadOnly) FString AcceptedAbilityKey;
    UPROPERTY(BlueprintReadOnly) int32 StepIndex=INDEX_NONE;
    UPROPERTY(BlueprintReadOnly) int32 DeliveryIndex=0;
    UPROPERTY(BlueprintReadOnly) int64 LaunchedAtMilliseconds=0;
    UPROPERTY(BlueprintReadOnly) int64 ExpiresAtMilliseconds=0;
    UPROPERTY(BlueprintReadOnly) int64 LaunchSequence=-1;
    UPROPERTY(BlueprintReadOnly) FVector LaunchOrigin=FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly) FVector LaunchDirection=FVector::ZeroVector;
    /** SourceUnitId is immutable launch payer. This ordered history owns only subsequent packet control. */
    UPROPERTY(BlueprintReadOnly) TArray<FOGWorldProjectileOwnershipTransfer> OwnershipTransfers;
    FOGEntityId GetControllingOwner() const { return OwnershipTransfers.IsEmpty()?SourceUnitId:OwnershipTransfers.Last().NewOwner; }
    UPROPERTY(BlueprintReadOnly) TArray<FOGWorldBodyPass> BodyPasses;
    bool HasPassed(const FOGEntityId& Unit) const
    { return BodyPasses.ContainsByPredicate([&](const auto& Pass){return Pass.UnitId==Unit;}); }
    int32 RemainingBodyCapacity(const FOGWorldAbilityStep& Step) const;
    UPROPERTY(BlueprintReadOnly) int32 SurfaceDeflections=0;
    UPROPERTY(BlueprintReadOnly) int32 LastSurfaceResponseIndex=INDEX_NONE;
    UPROPERTY(BlueprintReadOnly) int64 LastSurfaceDeflectionSequence=-1;
    UPROPERTY(BlueprintReadOnly) int64 LastSurfaceObservationOrdinal=-1;
    UPROPERTY(BlueprintReadOnly) FVector LastSurfaceIncomingVelocity=FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly) FVector LastSurfaceNormal=FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly) FVector LastSurfaceVelocity=FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly) bool bGuidanceSuppressed=false;
    bool ValidateSurfaceState(const FOGWorldAbilityStep& Step,int64 NextSequence,FString& Error) const;
    bool HasSameLaunch(const FOGWorldProjectileView& Other) const;
};
