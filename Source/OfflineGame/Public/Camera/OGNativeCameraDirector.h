#pragma once

#include "CoreMinimal.h"
#include "Camera/CameraModifier.h"
#include "Core/OGEntityId.h"
#include "Camera/CameraTypes.h"
#include "Subsystems/WorldSubsystem.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "OGNativeCameraDirector.generated.h"

class FOGDefinitionConsumerLease;
class UOGGameCoreSubsystem;
class UOGTurnContactActionComponent;
class UOGSharedMotionControllerComponent;
class UOGNativeCameraDirector;
class APlayerController;
class APlayerCameraManager;
class APawn;

/** Times belong to the actual shared source animation, not an assumed frame rate. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeCameraKey
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float SourceSeconds=0.f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FRotator Orbit=FRotator::ZeroRotator;
    /** Framing distance relative to the actual visible participant bounds. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float DistanceScale=1.15f;
    /** In actual aggregate bounds extents. Zero centers the full subject group. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector TargetOffset=FVector::ZeroVector;
    /** Zero keeps the current native field of view. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float HorizontalFieldOfView=0.f;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeCameraProfile
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeCameraKey> Keys;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Priority=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float BlendInSeconds=.25f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float BlendOutSeconds=.20f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float CollisionProbeRadius=8.f;
    /** Kept clear on both sides of the actual camera gate, as a fraction of its size. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float HorizontalInset=.025f;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float VerticalInset=.04f;
    /** Disable for authored cuts which cannot truthfully be viewed from another side. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowObstructionReframe=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRelativeToFirstSubject=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRespectReducedMotion=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bYieldToManualLook=true;
    bool Validate(FString& Error) const;
    FOGNativeCameraKey Sample(double SourceSeconds) const;
};

/** Geometry computation shared by World, interaction and cinematic consumers.
 * Does not move actors, select a body, expose unseen participants or mutate a view target. */
struct OFFLINEGAME_API FOGNativeCameraFraming
{
    /** Fit the actual projected box corners; authored scale is applied by the caller. */
    static bool FitBounds(const FBox& Bounds,const FVector& Focus,const FRotator& Rotation,
        double HorizontalFov,double Aspect,double& Distance,double& OrthoWidth);
    static bool Frame(UWorld& World,const TArray<AActor*>& Subjects,const FMinimalViewInfo& Base,
        const FOGNativeCameraProfile& Profile,double SourceSeconds,FMinimalViewInfo& Out,FString& Error,
        int32* RetainedPlacement=nullptr);
};

/** Installed on a real local PlayerCameraManager. The ordinary camera remains
 * authoritative and is evaluated afresh every frame underneath this modifier. */
UCLASS()
class OFFLINEGAME_API UOGNativeCameraModifier : public UCameraModifier
{
    GENERATED_BODY()
public:
    explicit UOGNativeCameraModifier(const FObjectInitializer& Initializer);
    void BindDirector(UOGNativeCameraDirector* InDirector) { Director=InDirector; }
    bool IsBoundTo(const UOGNativeCameraDirector* Value) const { return Director.Get()==Value; }
    virtual bool ModifyCamera(float DeltaTime,FMinimalViewInfo& InOutPOV) override;
private:
    TWeakObjectPtr<UOGNativeCameraDirector> Director;
};

/** Native camera request arbiter. Camera, pawn and request ownership are checked
 * independently. Preemption/restoration never overwrites a newer gameplay view. */
UCLASS()
class OFFLINEGAME_API UOGNativeCameraDirector : public UTickableWorldSubsystem
{
    GENERATED_BODY()
public:
    virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;
    virtual void Tick(float DeltaSeconds) override;
    virtual TStatId GetStatId() const override
    { RETURN_QUICK_DECLARE_CYCLE_STAT(UOGNativeCameraDirector,STATGROUP_Tickables); }
    bool Request(UObject* Owner,APlayerController* Controller,const TArray<AActor*>& Subjects,
        const FOGNativeCameraProfile& Profile,const TSharedPtr<FOGDefinitionConsumerLease>& Source,
        FGuid& OutHandle,FString& Error);
    /** A view of an already staged, actually visible group. Never expands a
     * request into new recipients or supplies a combat result. */
    bool RequestTurn(UObject* Owner,APlayerController* Controller,UOGTurnContactActionComponent* Contact,
        UOGSharedMotionControllerComponent* Motion,const FOGNativeCameraProfile& Profile,
        const TSharedPtr<FOGDefinitionConsumerLease>& Source,FGuid& OutHandle,FString& Error);
    bool UpdateSourceTime(const FGuid& Handle,const UObject* Owner,double SourceSeconds);
    void Release(const FGuid& Handle,const UObject* Owner,bool bImmediately=false);
    void ReleaseAll(const UObject* Owner,bool bImmediately=false);
    bool IsRequestRetained(const FGuid& Handle,const UObject* Owner) const;
    bool WasPresented(const FGuid& Handle,const UObject* Owner) const;
    /** Called only by this world's installed native camera modifier. */
    void Apply(APlayerController* Controller,float DeltaSeconds,FMinimalViewInfo& InOutPOV);
private:
    struct FRequest
    {
        FGuid Handle;
        TWeakObjectPtr<UObject> Owner;
        TWeakObjectPtr<APlayerController> Controller;
        TWeakObjectPtr<APlayerCameraManager> Manager;
        TWeakObjectPtr<APawn> Pawn;
        TWeakObjectPtr<AActor> ViewTarget;
        TArray<TWeakObjectPtr<AActor>> Subjects;
        FOGNativeCameraProfile Profile;
        TWeakObjectPtr<UOGTurnContactActionComponent> Contact;
        TWeakObjectPtr<UOGSharedMotionControllerComponent> Motion;
        FOGEntityId Battle,Receipt,Acting;
        TArray<FOGEntityId> Targets,SubjectUnits;
        uint64 MotionGeneration=0;
        TSharedPtr<FOGDefinitionConsumerLease> Source;
        FRotator ControlRotation=FRotator::ZeroRotator;
        double SourceSeconds=0;
        uint64 Sequence=0;
        bool bPresented=false;
    };
    struct FView
    {
        FGuid Request;
        FMinimalViewInfo LastOutput,BlendFrom;
        float BlendElapsed=0,BlendOutSeconds=0;
        bool bHasOutput=false,bReturning=false,bAwaitingCameraSample=false;
        uint64 ProposedFrame=0;
        int32 Placement=0;
        float ProbeRadius=0.f;
        TArray<TWeakObjectPtr<AActor>> Subjects;
        bool bYieldToManualLook=false,bRespectReducedMotion=false;
        FRotator ControlRotation=FRotator::ZeroRotator;
        TWeakObjectPtr<APawn> Pawn;
        TWeakObjectPtr<AActor> ViewTarget;
        TWeakObjectPtr<APlayerCameraManager> Manager;
    };
    // A native body or mount witness can synchronously revoke a lease.
    // Pin requests across callbacks; do not retain array or map references.
    TArray<TSharedPtr<FRequest>,TInlineAllocator<4>> Requests;
    TMap<TWeakObjectPtr<APlayerController>,FView> Views;
    TMap<TWeakObjectPtr<APlayerController>,TWeakObjectPtr<UOGNativeCameraModifier>> Modifiers;
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    FDelegateHandle CoreReleaseHandle,ProfileHandle;
    FDelegateHandle BackgroundHandle,ForegroundHandle,DeactivateHandle,ReactivateHandle;
    uint64 NextSequence=1,CameraEpoch=0;
    bool bReducedMotion=false,bBackground=false,bDeactivated=false,bApplying=false,bPruning=false;
    void EnterBackground();
    void EnterForeground();
    void LoseFocus();
    void RegainFocus();
    TSharedPtr<FRequest> FindRequest(const FGuid& Handle,const UObject* Owner) const;
    bool IsResident(const FRequest& Request) const;
    bool HasFinalSample(const FRequest& Request) const;
    void ApplyProfile(const FOGPlayerProfileSettings& Profile);
    void ReleaseCanonicalPresentation();
    bool HasViewOwnership(const FRequest& Request) const;
    bool HasTurnWitness(const FRequest& Request,bool bCheckVisibility=false) const;
    void RemoveExpiredRequests();
    bool EnsureModifier(APlayerController& Controller);
};
