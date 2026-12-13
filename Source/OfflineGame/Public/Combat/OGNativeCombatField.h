#pragma once

#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
#include "Effects/OGNativeEffectTypes.h"
#include "OGNativeCombatField.generated.h"

class AActor;

UENUM(BlueprintType)
enum class EOGNativeFieldRecipients : uint8 { All, Allies, Enemies, Owner };

UENUM(BlueprintType)
enum class EOGNativeFieldVolumeComposition : uint8 { Any, All };

/** Composition applies to actual body-overlap predicates. An exclusion removes
 * a body that overlaps that volume; this is not an invented mesh CSG result. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeFieldVolumeSpecification
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ComponentName;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bExclude=false;
};

UENUM(BlueprintType)
enum class EOGNativeFieldShape : uint8 { Sphere, Box, Capsule };

/** Exact physical query retained with the canonical field. Dimensions are the
 * scaled native query radius, box extents, or capsule radius/half-height. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeFieldVolumeWitness
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FName ComponentName;
    UPROPERTY(BlueprintReadOnly) EOGNativeFieldShape Shape=EOGNativeFieldShape::Sphere;
    UPROPERTY(BlueprintReadOnly) FTransform Transform;
    UPROPERTY(BlueprintReadOnly) FVector Dimensions=FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly) uint8 ObjectChannel=0;
    UPROPERTY(BlueprintReadOnly) TArray<uint8> CollisionResponses;
    UPROPERTY(BlueprintReadOnly) TArray<FOGEntityId> Members;
    bool Validate(FString& Error) const;
    bool MatchesQueryShape(const FOGNativeFieldVolumeWitness& Other) const;
    bool MatchesPhysicalQuery(const FOGNativeFieldVolumeWitness& Other) const;
};

/** A sourced field combines an actual native volume/presentation with the same
 * stat and Authority grammar used by other combat powers. Geometry is provided
 * by the authored actor's named primitives; no universal radius is inferred. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeCombatFieldSpecification
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId FieldId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TSoftClassPtr<AActor> PresentationClass;
    /** Existing single-volume sources retain their exact interpretation. Set
     * this OR GeometryVolumes, never both. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName GeometryComponentName;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeFieldVolumeSpecification> GeometryVolumes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeFieldVolumeComposition GeometryComposition=EOGNativeFieldVolumeComposition::Any;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName AnchorSocket;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FTransform RelativeTransform;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bFollowAnchor=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAnchorToTarget=false;
    /** Positive durations or explicitly -1 until removed/encounter completion.
     * The two clocks advance only in their actual mode; no conversion is made. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 TurnOwnerActions=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 WorldDurationMilliseconds=0;
    /** Optional authored pulse intervals; zero disables that mode. Turn
     * countdowns pause in World, and World deadlines pause in Turn. A pulse
     * exactly at expiry precedes removal, matching shared periodic effects. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 TurnPulseIntervalOwnerActions=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 WorldPulseIntervalMilliseconds=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequiresLivingOwner=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bIncludeReserves=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeFieldRecipients Recipients=EOGNativeFieldRecipients::All;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeMechanicalCondition RecipientCondition;
    /** Opt-in mechanical interception also requires a real blocking contact
     * with one of this actor's included native volumes. Condition source is
     * the field owner; condition target is the projectile's original owner.
     * A nonmatching collision retains its authored physical disposition; this
     * mechanical predicate does not silently make solid geometry permeable. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bInterceptProjectiles=false;
    /** Test the actual impact point against every authored inclusion and exclusion. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bClipInterceptionToComposition=false;
    /** Return the flight only if its own retained material rule permits it.
     * Otherwise consume the interception normally. Credit stays at launch unless both sources authorize transfer. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bReturnByMaterialResponse=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bTransferReturnedProjectileOwnership=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeFieldRecipients ProjectileSources=EOGNativeFieldRecipients::All;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeMechanicalCondition ProjectileCondition;
    /** Optional steering of independent physical flights inside the actual
     * inclusion/exclusion volume. Direction is in the accepted field actor's
     * local frame. Zero rate disables steering. Eligible additive fields sum
     * their direction-rate vectors; exclusive groups use the same authored
     * priority as body membership. This changes neither speed nor ownership. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector ProjectileSteeringLocalDirection=FVector::ZeroVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double ProjectileSteeringDegreesPerSecond=0;
    bool HasProjectileSteering() const { return ProjectileSteeringDegreesPerSecond>0; }
    static bool ApplyProjectileSteering(const FVector& DirectionRate,double DeltaSeconds,FVector& Velocity,FString& Error);
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> StatEffects;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> RuleEffects;
    /** Explicitly permits a field whose mechanics are its authored native
     * lifecycle reactions, without inventing a dummy stat/rule modifier. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bLifecycleOnly=false;
    /** Recipient-local overlap: additive requires agreement by every source;
     * exclusive uses this explicit priority. Ties need authored resolution. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ConflictGroup;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName OverlapPolicy=FName(TEXT("exclusive"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGRulePriority Priority;
    bool Validate(FString& Error) const;
    void GetGeometryVolumes(TArray<FOGNativeFieldVolumeSpecification>& Out) const;
    void CollectConditionEffectReferences(TArray<FOGContentId>& Out) const;
    void CollectFieldReferences(TArray<FOGContentId>& Out) const;
    bool RequiresCapabilities() const;
    bool RequiresSpatialWitnesses() const;
    bool operator==(const FOGNativeCombatFieldSpecification& Other) const;
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGNativeCombatFieldDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGNativeCombatFieldDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("combat_field"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeCombatFieldSpecification Specification;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};

/** One accepted field, owned by the existing encounter checkpoint. The anchor
 * and raw Members are actual native witnesses; EffectiveMembers are the result
 * of the authored recipient and overlap rules over those witnesses. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeFieldInstance
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId InstanceId;
    UPROPERTY(BlueprintReadOnly) FOGContentId DefinitionId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId OwnerUnitId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId AnchorUnitId;
    UPROPERTY(BlueprintReadOnly) FOGContentId SourceSkillId;
    UPROPERTY(BlueprintReadOnly) FOGContentId SourceVersionId;
    UPROPERTY(BlueprintReadOnly) FString SourceAbilityKey;
    UPROPERTY(BlueprintReadOnly) FOGEntityId SourceActionId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId SourceTargetId;
    UPROPERTY(BlueprintReadOnly) int32 SourceOperationIndex=INDEX_NONE;
    UPROPERTY(BlueprintReadOnly) bool bHasAnchorTransform=false;
    UPROPERTY(BlueprintReadOnly) FTransform AnchorTransform;
    UPROPERTY(BlueprintReadOnly) int64 AppliedAtOwnerAction=0;
    UPROPERTY(BlueprintReadOnly) int64 RemainingOwnerActions=0;
    UPROPERTY(BlueprintReadOnly) int64 ExpiresAtWorldMilliseconds=-1;
    UPROPERTY(BlueprintReadOnly) int64 RemainingOwnerActionsToPulse=0;
    UPROPERTY(BlueprintReadOnly) int64 NextWorldPulseMilliseconds=-1;
    UPROPERTY(BlueprintReadOnly) TArray<FOGEntityId> Members;
    UPROPERTY(BlueprintReadOnly) TArray<FOGEntityId> EffectiveMembers;
    /** Older single-volume checkpoints have no rows. Their actual volume is
     * rebound during recovery; compound definitions always require all rows. */
    UPROPERTY(BlueprintReadOnly) TArray<FOGNativeFieldVolumeWitness> GeometryWitnesses;
    bool ValidateGeometryWitnesses(const FOGNativeCombatFieldSpecification& Specification,FString& Error) const;
    bool ContainsPoint(const FOGNativeCombatFieldSpecification& Specification,const FVector& Point,
        bool& Inside,FString& Error,FName ContactComponent=NAME_None) const;
    bool MatchesGeometryWitnesses(const FOGNativeFieldInstance& Other) const;
};
