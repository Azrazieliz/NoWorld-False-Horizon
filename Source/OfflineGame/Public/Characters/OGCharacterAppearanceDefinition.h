#pragma once

#include "CoreMinimal.h"
#include "Animation/OGSharedPoseAdaptation.h"
#include "Content/OGContentId.h"
#include "Engine/DataAsset.h"
#include "Engine/EngineTypes.h"
#include "OGCharacterAppearanceDefinition.generated.h"

class USkeletalMesh;
class UStaticMesh;
class USkeleton;
class UMaterialInterface;
class UPhysicsAsset;
class UPhysicalMaterial;
class UOGSharedMotionLibrary;

/** Values derived from the exact body's canonical presentation, not an
 * alternate injury inventory or an authored gameplay state machine. */
UENUM(BlueprintType)
enum class EOGCharacterSurfaceSignal : uint8
{
    InjurySeverity, InjuryState, OutfitDamage, Restoration, RestorationState,
    EquipmentDamage, SlotCondition, SlotOccupied, Privacy
};

/** One authored signal drives either one exact material parameter or a
 * part-local morph. No global shader names or inferred anatomy are required. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterSurfaceChannel
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGCharacterSurfaceSignal Signal=EOGCharacterSurfaceSignal::InjurySeverity;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName StateId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SlotId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName MaterialSlot;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Scalar;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Morph;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float AtZero=0.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float AtFull=1.f;
    bool operator==(const FOGCharacterSurfaceChannel& Other) const
    {
        return Signal==Other.Signal && StateId==Other.StateId && SlotId==Other.SlotId &&
            MaterialSlot==Other.MaterialSlot && Scalar==Other.Scalar && Morph==Other.Morph &&
            AtZero==Other.AtZero && AtFull==Other.AtFull;
    }
};

/** An exact simulated subtree below a kinematic support. Constraint, inertia,
 * damping, mass, material and collision geometry come from the imported
 * PhysicsAsset. No runtime replacement joints or guessed dimensions. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterArticulatedBranch
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RootBone;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName AnchorBody;
    /** Complete set in this subtree, with the corresponding physics joint
     * name at the same index. No inferred extra simulated bodies. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> DrivenBodies;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> Constraints;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float PhysicsWeight=1.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float BlendSeconds=0.f;
    /** Fidelity controls affect only secondary movement, never root motion,
     * part presence, ownership, or the underlying query geometry. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumLOD=INDEX_NONE;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bSuspendOffscreen=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bSuspendInThermalProfile=false;
};

/** Authored allowances for actual skinned sections on a constrained phone.
 * Zero leaves a dimension unconstrained. No replacement mesh, rig or motion
 * is synthesized if the source cannot supply a compatible lower detail. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterMobileDetail
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 MaximumVertices=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 MaximumTriangles=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumSections=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumBonesPerSection=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumInfluences=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bReduceOffscreen=false;
    /** Time at restored native frame budget before returning control to the renderer. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float RecoverySeconds=0.f;
    bool HasBudget() const
    {
        return MaximumVertices || MaximumTriangles || MaximumSections || MaximumBonesPerSection || MaximumInfluences;
    }
    bool operator==(const FOGCharacterMobileDetail& Other) const
    {
        return MaximumVertices==Other.MaximumVertices && MaximumTriangles==Other.MaximumTriangles &&
            MaximumSections==Other.MaximumSections && MaximumBonesPerSection==Other.MaximumBonesPerSection &&
            MaximumInfluences==Other.MaximumInfluences && bReduceOffscreen==Other.bReduceOffscreen &&
            RecoverySeconds==Other.RecoverySeconds;
    }
};

/** Source geometry measurements, not a claim about a cooked Android LOD.
 * Runtime measurement may differ after platform section splitting or stripping. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterMeshLevel
{
    GENERATED_BODY()

    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) int32 Level=INDEX_NONE;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) int64 Vertices=0;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) int64 Triangles=0;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) int32 Sections=0;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) int32 BonesPerSection=0;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) int32 Influences=0;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) int32 RequiredBones=0;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) int32 ClothSections=0;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) int32 MorphChannels=0;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) bool bRetainsBindings=false;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) FString LayoutDigest;
    bool operator==(const FOGCharacterMeshLevel& Other) const
    {
        return Level==Other.Level && Vertices==Other.Vertices && Triangles==Other.Triangles &&
            Sections==Other.Sections && BonesPerSection==Other.BonesPerSection && Influences==Other.Influences &&
            RequiredBones==Other.RequiredBones && ClothSections==Other.ClothSections &&
            MorphChannels==Other.MorphChannels && bRetainsBindings==Other.bRetainsBindings && LayoutDigest==Other.LayoutDigest;
    }
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterImportedDetail
{
    GENERATED_BODY()

    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) TArray<FOGCharacterMeshLevel> Levels;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) FVector BoundsOriginCm=FVector::ZeroVector;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) FVector BoundsExtentCm=FVector::ZeroVector;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) TArray<FString> Materials;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) TArray<FString> Textures;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) int32 LargestTexture2DSide=0;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) int64 UniqueTexture2DTexels=0;
};

/** Exact imported native contract, independently authored for each wardrobe part. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterAppearancePart
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance")
    FName PartId = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance")
    TSoftObjectPtr<USkeletalMesh> Mesh;

    /** Exact native Skeleton object, not a compatible-skeleton alias. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance")
    TSoftObjectPtr<USkeleton> NativeSkeleton;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Rig")
    TArray<FName> BoneNames;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Rig")
    TArray<int32> BoneParentIndices;

    /** Empty = no authored rest-pose assertion; otherwise one local transform per bone. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Rig")
    TArray<FTransform> ReferenceLocalTransforms;

    /** Complete native morph inventory: exact count and existence are checked. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Morphs")
    TArray<FName> MorphTargets;

    /** Semantic selectors used by pose masks, chains and motion matching. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Rig")
    TArray<FName> MotionTags;

    /** Independent source rig for a skeletal family/appendage/facial part. Legacy
     * parts inherit wardrobe mappings. Explicit exclusions are checked collectively. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Rig")
    bool bUsePartSourceRig=false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Rig")
    TMap<FName,FName> PartSourceBoneAliases;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Rig")
    TMap<FName,double> PartSourceSegmentLengths;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Rig")
    TArray<FName> ExcludedSourceTracks;

    /** Parent must precede this part. None selects the actor's authored root. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Assembly")
    FName ParentPartId=NAME_None;
    /** Exact native parent socket/bone, no guessed attachment. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Assembly")
    FName ParentSocket=NAME_None;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Materials")
    TMap<FName,TSoftObjectPtr<UMaterialInterface>> MaterialOverrides;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Surface")
    TArray<FOGCharacterSurfaceChannel> SurfaceChannels;
    /** Exact original or produced native body asset. No implicit primitive generation. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Physics")
    TSoftObjectPtr<UPhysicsAsset> PhysicsAsset;
    /** Channels named here also constrain explicitly articulated branches.
     * Other parts remain query-only. Neither grants root movement authority. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Physics")
    TArray<TEnumAsByte<ECollisionChannel>> QueryBlockingChannels;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Physics")
    TEnumAsByte<ECollisionChannel> QueryObjectType=ECC_WorldDynamic;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Physics")
    TArray<FOGCharacterArticulatedBranch> ArticulatedBranches;
    /** Optional thermal policy for actual native clothing. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Cloth")
    bool bSuspendClothInThermalProfile=false;
    /** Opt in only to the actual imported clothing simulation asset on this mesh. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Cloth")
    bool bRequireNativeCloth=false;
    /** Native LOD index; -1 means no authored LOD ceiling. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Cloth")
    int32 NativeClothMaxLOD=INDEX_NONE;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Cloth")
    bool bSuspendClothOffscreen=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Detail")
    FOGCharacterMobileDetail PhoneDetail;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="Appearance|Detail")
    FOGCharacterImportedDetail ImportedDetail;
    /** Relative to the component's authored attachment root. No implicit yaw/offset. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance")
    FTransform ComponentTransform = FTransform::Identity;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterExpressionMorph
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Expression")
    FName PartId = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Expression")
    FName Morph = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Expression", meta=(ClampMin="-1", ClampMax="1"))
    float Scale = 1.f;
};

/** Measured additive expression in this exact part's local reference frame.
 * The limit names an actual native joint, not an inferred human landmark. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterExpressionJoint
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName PartId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGSharedPoseJointLimit Limit;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FTransform LocalDelta=FTransform::Identity;
};

/** Multiple independently limited effectors look at the same observed point.
 * Parent-first order is derived from the admitted rig, not a head/eye count. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterGazeJoint
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName PartId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGSharedPoseJointLimit Limit;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector LocalAimAxis=FVector::ForwardVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float Weight=1.f;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterSemanticExpression
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Expression")
    FName Semantic = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Expression")
    TArray<FOGCharacterExpressionMorph> Morphs;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Expression")
    TArray<FOGCharacterExpressionJoint> Joints;
};

/** Optional one-way native suspension for a decorative worn piece. Its
 * measured parent socket IS the hinge frame. Only the imported simple
 * collision mesh and declared physical material may supply inertia. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterAccessorySuspension
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bEnabled=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TSoftObjectPtr<UPhysicalMaterial> PhysicalMaterial;
    /** Zero locks this axis. No implied limits on undeclared wearables. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float Swing1Degrees=0.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float Swing2Degrees=0.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float TwistDegrees=0.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float LinearDamping=0.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float AngularDamping=0.f;
    /** Discontinuities beyond the measured mounting envelope reset at
     * the new socket instead of flinging a simulated object across space. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float MaximumPinTravelCm=0.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bCollideWorldStatic=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumLOD=INDEX_NONE;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bSuspendOffscreen=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bSuspendInThermalProfile=true;

    bool operator==(const FOGCharacterAccessorySuspension& B) const
    {
        return bEnabled==B.bEnabled && PhysicalMaterial.ToSoftObjectPath()==B.PhysicalMaterial.ToSoftObjectPath() &&
            Swing1Degrees==B.Swing1Degrees && Swing2Degrees==B.Swing2Degrees && TwistDegrees==B.TwistDegrees &&
            LinearDamping==B.LinearDamping && AngularDamping==B.AngularDamping && MaximumPinTravelCm==B.MaximumPinTravelCm &&
            bCollideWorldStatic==B.bCollideWorldStatic && MaximumLOD==B.MaximumLOD &&
            bSuspendOffscreen==B.bSuspendOffscreen && bSuspendInThermalProfile==B.bSuspendInThermalProfile;
    }
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterEquipmentAppearance
{
    GENERATED_BODY()

    // Same exact selectors as the installed equipment rule; an empty rank
    // or quality matches an empty value, never every rank or quality.
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Equipment") FOGContentId SlotId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Equipment") FOGContentId ItemDefinitionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Equipment") FOGContentId RankId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Equipment") FOGContentId QualityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Equipment") FName PartId=NAME_None;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Equipment") FName Socket=NAME_None;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Equipment") TSoftObjectPtr<UStaticMesh> Mesh;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Equipment") FTransform SocketTransform=FTransform::Identity;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Equipment") FOGCharacterAccessorySuspension Suspension;
};

/** A real bank performance on an isolated current-copy camera. Optional
 * follow-through is entered only on natural completion, never interruption.
 * Looping belongs to the authored clip, not a camera timer. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterPreviewPerformance
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Preview") FName Surface=NAME_None;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Preview") FName Action=NAME_None;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Preview") FName MotionContext=NAME_None;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Preview") FName SourceClipId=NAME_None;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Preview") FName RestAction=NAME_None;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Preview") FName RestSourceClipId=NAME_None;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterAppearanceWardrobe
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance")
    FName WardrobeId = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance", meta=(ClampMin="1"))
    int32 ExpectedPartCount = 0;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance")
    TArray<FOGCharacterAppearancePart> Parts;

    /** Optional original accessories. A visual row is not a slot, an item
     * instance, a simulation body or permission to equip anything. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Equipment")
    TArray<FOGCharacterEquipmentAppearance> Equipment;

    /** Exact sources for this rendered wardrobe, including Privacy fallback. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Preview")
    TArray<FOGCharacterPreviewPerformance> PreviewPerformances;

    /** Presentation classification only; never defines canonical maturity/ownership. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Privacy")
    bool bMatureAppearance = false;

    /** Required safe row in this same Wardrobes array; safe rows may point to themselves. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Privacy")
    FName SafePrivacyFallback = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Expression")
    TArray<FOGCharacterSemanticExpression> Expressions;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Appearance|Expression")
    TArray<FOGCharacterGazeJoint> GazeJoints;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Motion")
    FName RigProfile = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Motion")
    FName AnatomyProfile = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Motion")
    FName OutfitProfile = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Motion")
    TArray<FName> Capabilities;

    /** Source identities mapped into this wardrobe's actual rigs. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Motion")
    TMap<FName,FName> SourceBoneAliases;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Motion")
    TMap<FName,FName> SourceMorphAliases;

    /** Opt-in proportional local translation. Values are original measured
     * parent-to-joint rest lengths in source rig centimeters, keyed by source
     * bone. Unlisted tracks retain their decoded local displacement. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Motion")
    TMap<FName,double> SourceSegmentLengths;

    /** Opt-in only; actual complete topology/rest poses must also match across parts. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Motion")
    bool bUseIdenticalTopologyLeaderPose = false;
};

/** One authored Identity/Version. Reflected typed soft references participate in cooking. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGCharacterAppearanceDefinition : public UDataAsset
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance")
    FOGContentId IdentityId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance")
    FOGContentId VersionId;

    /** Must match the existing UI catalog's authored OutfitStateJson key. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance")
    FName WardrobeStateJsonField = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance")
    FName SafeDefaultWardrobe = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance")
    TArray<FOGCharacterAppearanceWardrobe> Wardrobes;

    /** Required exact shared library, never a guessed per-character animation catalog. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance|Motion")
    TSoftObjectPtr<UOGSharedMotionLibrary> SharedMotionLibrary;

    /** Data-only checks. Does not load meshes, mutate assets or touch canonical state. */
    bool ValidateContract(FString& OutError) const;
    const FOGCharacterAppearanceWardrobe* FindWardrobe(FName Id) const;
    const FOGCharacterAppearanceWardrobe* ResolveRenderedWardrobe(
        FName Requested, bool bSfw, FString& OutError) const;
};
