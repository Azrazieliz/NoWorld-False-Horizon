#pragma once
#include "CoreMinimal.h"
#include "Content/OGSystemBindingComponent.h"
#include "Animation/OGSharedReferenceMotion.h"
#include "Engine/EngineTypes.h"
#include "HAL/ThreadSafeBool.h"
#include "OGSharedPoseAdaptation.generated.h"

class UOGSharedMotionControllerComponent;
class UOGFoundationInteractionHost;
class UOGCharacterAppearanceComponent;
class USceneComponent;
class UPrimitiveComponent;
class USkeletalMeshComponent;
class UPhysicsAsset;
class UOGGameCoreSubsystem;

UENUM(BlueprintType)
enum class EOGSharedPoseBlend : uint8 { Override, AdditiveToReference };
UENUM(BlueprintType)
enum class EOGSharedPoseTime : uint8 { SourceSeconds, SourcePhase };
UENUM(BlueprintType)
enum class EOGSharedPoseTarget : uint8 { GroundContact, TaggedComponent, PhysicalAnchor, SecondaryMotion, SceneParticipant };

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSharedPoseMask
{
    GENERATED_BODY()
    /** Source-rig bone name, resolved through the character's existing aliases. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Bone;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bIncludeDescendants=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float Weight=1.f;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSharedPoseLayer
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Key;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName SourceClip;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> PrimaryActions;
    /** An explicit part tag avoids assuming every modular face/body rig is identical. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ComponentTag;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> RequiredCapabilities;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGSharedPoseBlend Blend=EOGSharedPoseBlend::Override;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGSharedPoseTime Time=EOGSharedPoseTime::SourcePhase;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float SourceOffsetSeconds=0.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float Rate=1.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bLoop=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float Weight=1.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float BlendInSeconds=0.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float BlendOutSeconds=0.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSharedPoseMask> Mask;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSharedPoseJointLimit
{
    GENERATED_BODY()
    /** Source-rig identity, resolved once through the actual body's aliases. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Bone;
    /** Axis in the bone's actual reference-pose frame. A zero swing cone with
     * a finite twist interval describes a hinge without assuming human joints. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector TwistAxis=FVector::ForwardVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float MaximumSwingDegrees=180.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float MinimumTwistDegrees=-180.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float MaximumTwistDegrees=180.f;
};
/** Half-open interval on a particular authentic source. An explicitly
 * windowed chain has no target on unlisted clips or during swing. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSharedContactWindow
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName SourceClip;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float StartPhase=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float EndPhase=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float AttackPhase=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float ReleasePhase=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bPlantOnSupport=false;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSharedPoseChain
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Key;
    /** Ordered contiguous chain from fixed root to effector, for any real anatomy. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> Bones;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ComponentTag;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> PrimaryActions;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> RequiredCapabilities;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGSharedPoseTarget Target=EOGSharedPoseTarget::GroundContact;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName TargetComponentTag;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName TargetSocket;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName TargetSceneRole;
    /** Aim a single actual joint at an observed target, without modifying
     * translation. Independent constrained chains can drive head and eyes. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAimOnly=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector LocalAimAxis=FVector::ForwardVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector TraceDirection=FVector(0,0,-1);
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float TraceStartOffsetCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float TraceDistanceCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float TraceRadiusCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TEnumAsByte<ECollisionChannel> TraceChannel=ECC_Visibility;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bTraceComplex=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float ContactOffsetCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAlignTipToContactNormal=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector TipNormalAxis=FVector::UpVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float MaximumAdjustmentCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumIterations=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float ToleranceCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float Weight=1.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSharedContactWindow> ContactWindows;
    /** Critically damped secondary tip, using real evaluated source pose
     * and World acceleration. The displacement bound above also limits lag. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float SecondaryFrequencyHz=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float SecondaryGravityScale=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float SecondaryResetDistanceCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float SecondaryResetIntervalSeconds=0;
    /** Opt-in native sphere sweep for the secondary tip. Radius is authored
     * in world centimeters. Zero preserves the original free-chain behavior. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float SecondaryCollisionRadiusCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bSecondaryCollideWithOwner=false;
    /** Highest native skeletal LOD at which this chain is evaluated; -1 is unrestricted. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 SecondaryMaximumLOD=INDEX_NONE;
    /** Optional actual anatomical constraints. They constrain the local
     * rotation relative to the real rig rest pose, never an assumed humanoid. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSharedPoseJointLimit> JointLimits;
};

/** A loaded PhysicsAsset body supplies its real mass and local centre.
 * The authored sphere is an additional conservative movement-clearance
 * requirement, not a substitute body, collider or ground observation. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSharedBalanceBody
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Bone;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float ClearanceRadiusCentimeters=0;
};

/** Multiple independently planted supports may share one non-root visual
 * translation. No assumed pelvis, limb count, height, weight or ground plane. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSharedBalanceGroup
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Key;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ComponentTag;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Driver;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> PrimaryActions;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> RequiredCapabilities;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> SupportChains;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSharedBalanceBody> MassBodies;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumSupports=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float MinimumSupportUpDot=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float MaximumPlanarCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float MaximumVerticalCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float MaximumCentimetersPerSecond=0;
    /** Inflates clearance sweeps by exactly the permitted change between the
     * observed and evaluated source pose. Larger drift drops this correction. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float MaximumProbeDriftCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TEnumAsByte<ECollisionChannel> ClearanceChannel=ECC_Visibility;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bTraceComplex=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumLOD=INDEX_NONE;
};

/** Value-only frame crossing the native animation worker boundary. Sources,
 * real collision queries and anchors are resolved on the game thread. */
struct OFFLINEGAME_API FOGSharedPoseFrame
{
    struct FLayer
    {
        TArray<FTransform> Pose;
        TArray<float> Mask;
        EOGSharedPoseBlend Blend=EOGSharedPoseBlend::Override;
        float Weight=0;
    };
    struct FChain
    {
        FOGSharedPoseChain Source;
        TArray<int32> Bones,LimitBones;
        FVector Target=FVector::ZeroVector;
        TOptional<FVector> Normal;
        bool bHasPhysicalTarget=false;
        /** Game-thread integrated and swept secondary target; never integrate twice. */
        bool bCapturedSecondaryTarget=false;
        /** Present only after a real hit and a verified moving support frame. */
        TOptional<FVector> ObservedPatch;
    };
    struct FMassPoint
    {
        int32 Bone=INDEX_NONE;
        FVector LocalCenter=FVector::ZeroVector,ProbedWorld=FVector::ZeroVector;
        double Mass=0;
    };
    struct FBalance
    {
        int32 Driver=INDEX_NONE;
        FVector Shift=FVector::ZeroVector;
        double MaximumDrift=0;
        TArray<int32> Supports;
        TArray<FMassPoint> Masses;
    };
    TOptional<FBalance> Balance;
    TArray<int32> Parents;
    TArray<FTransform> Reference;
    FTransform PartToWorld=FTransform::Identity;
    double SampleSeconds=0;
    double GravityZ=0;
    uint64 Generation=0;
    TArray<FLayer> Layers;
    TArray<FChain> Chains;
    TSharedPtr<FThreadSafeBool,ESPMode::ThreadSafe> Cancellation;
    bool IsAvailable() const { return !Parents.IsEmpty() && Cancellation && !static_cast<bool>(*Cancellation); }
};

/** Evaluator-local visual state. Never shared between skeletal components,
 * animation proxies, playback generations or definition leases. */
struct OFFLINEGAME_API FOGSharedSecondaryState
{
    struct FTip
    {
        FVector Driver=FVector::ZeroVector, Position=FVector::ZeroVector, Velocity=FVector::ZeroVector;
    };
    TMap<FName,FTip> Tips;
    double SampleSeconds=0;
    uint64 Generation=0;
    TWeakPtr<FThreadSafeBool,ESPMode::ThreadSafe> Binding;
};

/** Additional authored presentation over faithful shared motion. This does not
 * manufacture clips, contacts, action completion, displacement or capability. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGSharedPoseAdaptationDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGSharedPoseAdaptationDefinition() { System=TEXT("pose_adaptation"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> CompatibleRigProfiles;
    /** Explicit array order is the authored compositing order. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSharedPoseLayer> Layers;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSharedPoseChain> Chains;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSharedBalanceGroup> BalanceGroups;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

/** Pure local-pose math shared by source playback and native animation adapters. */
class OFFLINEGAME_API FOGSharedPoseMath
{
public:
    static bool ComponentPose(const TArray<int32>& Parents,const TArray<FTransform>& Local,TArray<FTransform>& Out,FString& Error);
    static bool Blend(const TArray<FTransform>& Reference,const TArray<FTransform>& Layer,const TArray<float>& Mask,
        EOGSharedPoseBlend Mode,float Weight,TArray<FTransform>& InOut,FString& Error);
    static bool SolveChain(const TArray<int32>& Parents,const TArray<int32>& Chain,const FVector& Target,
        const TOptional<FVector>& ContactNormal,const FOGSharedPoseChain& Source,TArray<FTransform>& InOut,FString& Error,
        const TArray<FTransform>* Reference=nullptr,const TArray<int32>* LimitBones=nullptr);
    static bool ConstrainRotation(const FQuat& Reference,const FOGSharedPoseJointLimit& Limit,FQuat& InOut,FString& Error);
    static bool AdvanceSecondaryTip(const FOGSharedPoseFrame& Frame,const FOGSharedPoseChain& Source,
        const FVector& Effector,const FOGSharedSecondaryState& Previous,FOGSharedSecondaryState& Next,FVector& Target,FString& Error);
    static bool ApplyFrame(const FOGSharedPoseFrame& Frame,TArray<FTransform>& InOut,FString& Error,
        FOGSharedSecondaryState* State=nullptr);
    static bool ApplyBalance(const FOGSharedPoseFrame& Frame,TArray<FTransform>& InOut);
    static bool RetainsBalance(const FOGSharedPoseFrame& Frame,const TArray<FTransform>& Result);
};

UCLASS(ClassGroup=(OfflineGame))
class OFFLINEGAME_API UOGSharedPoseAdaptationReceiver : public UOGDefinitionReceiverComponent
{
    GENERATED_BODY()
public:
    UOGSharedPoseAdaptationReceiver();
    virtual bool PrepareDefinition_Implementation(UDataAsset*,const FOGDefinitionBindingContext&,FString&) override;
    virtual bool IsWaitingForNativePrerequisites() const override { return bWaitingForNativeParts; }
    virtual void ActivateDefinition_Implementation() override;
    virtual void ReleaseDefinition_Implementation() override;
    /** A real existing hand/object/environment attachment; never an invented point. */
    UFUNCTION(BlueprintCallable,Category="Animation|Adaptation") bool BindPhysicalAnchor(FName Chain,USceneComponent* Anchor,FName Socket);
    UFUNCTION(BlueprintCallable,Category="Animation|Adaptation") void ReleasePhysicalAnchor(FName Chain);
    UPROPERTY(BlueprintReadOnly) FString Status;
    static bool ApplyReferencePose(UOGSharedMotionControllerComponent& Motion,USkeletalMeshComponent& Part,
        TArray<FTransform>& InOut,FString& Error);
    static bool CaptureNativeFrame(UOGSharedMotionControllerComponent& Motion,USkeletalMeshComponent& Part,
        const TArray<FTransform>& ProbePose,FOGSharedPoseFrame& Out,FString& Error);
    static bool CanShareNativePose(const UOGSharedMotionControllerComponent& Motion,
        const USkeletalMeshComponent& A,const USkeletalMeshComponent& B);
protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
    UPROPERTY(Transient) TObjectPtr<UOGSharedPoseAdaptationDefinition> Prepared;
    TWeakObjectPtr<UOGSharedMotionControllerComponent> Controller;
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    FDelegateHandle ReleaseHandle;
    TUniquePtr<FOGDefinitionConsumerLease> DefinitionSource;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> ClipSources;
    TArray<TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe>> Clips;
    struct FPlant
    {
        TWeakObjectPtr<UPrimitiveComponent> Support;
        FName Bone;
        int32 Item=INDEX_NONE;
        FVector SupportPoint=FVector::ZeroVector;
        int32 Window=INDEX_NONE;
        uint64 Generation=0;
        double Cycle=0, SampleSeconds=0;
    };
    struct FPart
    {
        struct FBalanceBinding
        {
            int32 Group=INDEX_NONE,Driver=INDEX_NONE;
            TWeakObjectPtr<UPhysicsAsset> Asset;
            TArray<int32> MassBones;
            TArray<FName> NativeBodies;
            FVector PreviousShift=FVector::ZeroVector;
            uint64 Generation=0;
            double SampleSeconds=-1;
        };
        TArray<FBalanceBinding> Balance;
        TWeakObjectPtr<USkeletalMeshComponent> Component;
        FOGReferenceRigAdapter Rig;
        TArray<TArray<FOGReferenceBoneConnection>> Mappings;
        TArray<TArray<float>> Masks;
        TArray<TArray<int32>> Chains;
        TArray<TArray<int32>> LimitBones;
        TArray<FPlant> Plants;
        FOGSharedSecondaryState Secondary;
        /** Separate game-thread history for collision-constrained secondary chains. */
        FOGSharedSecondaryState CollisionSecondary;
    };
    friend class UOGCharacterAppearanceComponent;
    friend class FOGCharacterVersionPresentation;
    friend class UOGFoundationInteractionHost;
    TArray<FPart> Parts;
    static bool PrepareLayers(const UOGSharedPoseAdaptationDefinition* D,UOGSharedMotionControllerComponent* Motion,
        UOGGameCoreSubsystem* Owner,TArray<TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe>>& CandidateClips,
        TArray<TUniquePtr<FOGDefinitionConsumerLease>>& CandidateSources,
        TArray<FPart>& CandidateParts,FString& Error,bool* Waiting=nullptr);
    static bool BuildNativeBindings(const UOGSharedPoseAdaptationDefinition* D,UOGSharedMotionControllerComponent* Motion,
        UOGGameCoreSubsystem* Owner,const TArray<TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe>>& CandidateClips,
        TArray<FPart>& CandidateParts,FString& Error,bool* Waiting=nullptr);
    bool StageNativeHandoff(UOGSharedMotionControllerComponent* Previous,UOGSharedMotionControllerComponent* Candidate,
        TArray<FPart>& CandidateParts,FString& Error);
    bool ValidateNativeHandoff(UOGSharedMotionControllerComponent* Previous,UOGSharedMotionControllerComponent* Candidate,
        const TArray<FPart>& CandidateParts,FString& Error) const;
    void CommitNativeHandoff(UOGSharedMotionControllerComponent* Candidate,TArray<FPart>&& CandidateParts,
        const TSet<USceneComponent*>& Retiring);
    struct FAnchor
    {
        TWeakObjectPtr<USceneComponent> Component;
        FName Socket;
        TWeakObjectPtr<UObject> Performer;
        uint64 Generation=0;
        FVector Offset=FVector::ZeroVector;
        bool bPerformed=false;
    };
    TMap<FName,FAnchor> Anchors;
    void InvalidateAnchorFrames();
    bool HasPerformedAnchor() const;
    bool CanPerformReach(const UObject* Owner,FName Key,FName Action,FName Source,FString& Error) const;
    bool BindPerformedReach(UObject* Owner,FName Key,USceneComponent* Component,
        FName Socket,const FVector& Offset,bool Replace,FString& Error);
    void EndPerformedReach(const UObject* Owner,FName Key,uint64 Generation);
    bool bActive=false;
    bool bWaitingForNativeParts=false;
    TSharedPtr<FThreadSafeBool,ESPMode::ThreadSafe> FrameCancellation;
    bool Apply(USkeletalMeshComponent& Part,TArray<FTransform>& InOut,FString& Error);
    bool Capture(USkeletalMeshComponent& Part,const TArray<FTransform>& ProbePose,FOGSharedPoseFrame& Out,FString& Error);
    static bool BindBalance(const UOGSharedPoseAdaptationDefinition& Definition,
        const UOGSharedMotionControllerComponent& Motion,FPart& Part,TArray<bool>& Used,FString& Error);
    void CaptureBalance(UOGSharedMotionControllerComponent& Motion,FPart& Part,
        const TArray<FTransform>& Probe,FOGSharedPoseFrame& Frame) const;
    bool ResolveTarget(const FPart& Part,const FOGSharedPoseChain& Chain,const TArray<int32>& Bones,
        const TArray<FTransform>& Pose,FPlant* Plant,bool& Found,FVector& Target,TOptional<FVector>& Normal,FString& Error) const;
};
