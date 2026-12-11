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

/** An independently launched packet delivery still belongs to its original
 * accepted ability. A blocking collision consumes that one authored step. */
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
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldAbilitySpecification
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SkillId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId IdentityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId VersionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName MotionSemantic;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldAbilityCostTiming CostTiming=EOGWorldAbilityCostTiming::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 DurationMilliseconds=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 CooldownMilliseconds=0;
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
    UPROPERTY(BlueprintReadOnly) int64 LaunchedAtMilliseconds=0;
    UPROPERTY(BlueprintReadOnly) int64 ExpiresAtMilliseconds=0;
    UPROPERTY(BlueprintReadOnly) int64 LaunchSequence=-1;
    UPROPERTY(BlueprintReadOnly) FVector LaunchOrigin=FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly) FVector LaunchDirection=FVector::ZeroVector;
};
