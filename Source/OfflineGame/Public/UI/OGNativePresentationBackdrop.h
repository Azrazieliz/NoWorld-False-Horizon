#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Content/OGDefinitionLibrary.h"
#include "GameFramework/Actor.h"
#include "Runtime/OGSemanticAudioRuntime.h"
#include "OGNativePresentationBackdrop.generated.h"

class UStaticMesh;
class USkeletalMesh;
class UAnimSequence;
class USkeletalMeshComponent;
class UMaterialInterface;
class UTexture2D;
class UImage;
class USceneCaptureComponent2D;
class UTextureRenderTarget2D;
class UOGGameCoreSubsystem;
struct FStreamableHandle;

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGPresentationGeometryLayer
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TSoftObjectPtr<UStaticMesh> Mesh;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FTransform Transform;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<TSoftObjectPtr<UMaterialInterface>> Materials;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGPresentationAnimatedLayer
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TSoftObjectPtr<USkeletalMesh> Mesh;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TSoftObjectPtr<UAnimSequence> Animation;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FTransform Transform;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<TSoftObjectPtr<UMaterialInterface>> Materials;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float PlaybackRate = 1.f;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGPresentationLight
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FVector Position = FVector::ZeroVector;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FLinearColor Color = FLinearColor::White;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float Intensity = 1000.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float Radius = 1000.f;
};

/** An independently installable presentation, never a playable World or a story opening.
 * Passive components are constructed directly; arbitrary gameplay actor classes cannot run here. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGNativePresentationDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGNativePresentationDefinition();
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName Purpose = FName(TEXT("title"));
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 Priority = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TSoftObjectPtr<UTexture2D> Background;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TSoftObjectPtr<UTexture2D> PrivacyBackground;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bSafeForPrivacyPresentation = true;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGPresentationGeometryLayer> Geometry;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGPresentationAnimatedLayer> AnimatedGeometry;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGPresentationLight> Lights;
    /** Relative to the presentation stage. No assumption about character anatomy or scale. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FTransform Camera;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float HorizontalFieldOfView = 50.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float ExposureCompensation = 0.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FLinearColor AtmosphericColor = FLinearColor(.025f,.03f,.05f,1.f);
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float CameraOrbitDegrees = 0.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float CameraOrbitPeriod = 30.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FVector CameraOrbitOrigin = FVector::ZeroVector;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGSemanticAudioEventDefinition Audio;
    /** A standard image may expose its retained master and authored Android
     * export edge. A separately installed larger edition names that exact
     * standard definition; it is not another title, camera or audio scene. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FString BackgroundMasterSha256;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 BackgroundMaxEdge = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGDefinitionReference StandardEdition;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual const FOGDefinitionReference* GetPinnedEditionBase(FName& Variant) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
    void GatherNativeAssets(bool bPrivacy, TArray<FSoftObjectPath>& Out) const;
};

/** Isolated passive scene capture. Holds no canonical state, collision, input, or World clock. */
UCLASS(NotPlaceable)
class OFFLINEGAME_API AOGNativePresentationStage : public AActor
{
    GENERATED_BODY()
public:
    AOGNativePresentationStage();
    bool InitializeScene(const UOGNativePresentationDefinition& Definition,
        const TSharedPtr<FOGDefinitionConsumerLease>& Source, bool bReducedMotion, FString& Error);
    void SetPresentationActive(bool bActive, bool bReducedMotion);
    void ApplyProfile(const FOGPlayerProfileSettings& Profile);
    FOGSemanticCaptionProjection ReadCaption() const;
    void SetViewportAspect(float Aspect);
    UTextureRenderTarget2D* GetTexture() const { return Target; }
    virtual void Tick(float DeltaSeconds) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
    UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> StageRoot;
    UPROPERTY(VisibleAnywhere) TObjectPtr<USceneCaptureComponent2D> Capture;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UOGSemanticAudioRuntime> Audio;
    UPROPERTY(Transient) TObjectPtr<UTextureRenderTarget2D> Target;
    UPROPERTY(Transient) TObjectPtr<UOGNativePresentationDefinition> Definition;
    UPROPERTY(Transient) TArray<TObjectPtr<USkeletalMeshComponent>> AnimatedParts;
    TSharedPtr<FOGDefinitionConsumerLease> Source;
    bool bActive = false, bReduced = false, bSceneAudio = false, bAudioAttempted = false;
    double PresentationSeconds = 0;
    float ViewportAspect = 1.f;
};

UENUM(BlueprintType)
enum class EOGNativePresentationLoadState : uint8 { Neutral, Loading, Ready, Unavailable };

/** Native visual layer for title, loading, and living lobby. Controls are separate UMG widgets.
 * Asset loading and package residency are real, asynchronous, cancellable, and source retained. */
UCLASS()
class OFFLINEGAME_API UOGNativePresentationBackdrop : public UUserWidget
{
    GENERATED_BODY()
public:
    void Configure(FName InPurpose);
    void SetPresentationActive(bool bActive);
    EOGNativePresentationLoadState GetLoadState() const { return LoadState; }
    /** Asset progress only. Never reported as save, World, or gameplay initialization progress. */
    TOptional<float> GetAssetLoadProgress() const;
    FOGSemanticCaptionProjection ReadCaption() const;
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeConstruct() override;
    virtual void NativeDestruct() override;
    virtual void NativeTick(const FGeometry& Geometry, float DeltaSeconds) override;
    virtual int32 NativePaint(const FPaintArgs&, const FGeometry&, const FSlateRect&,
        FSlateWindowElementList&, int32, const FWidgetStyle&, bool) const override;
private:
    void RefreshDefinition();
    bool MayPresent() const { return bActive && !bAppInactive && !bBackground; }
    void RefreshStagePlayback();
    FOGPlayerProfileSettings PresentationProfile;
    bool bAppInactive=false, bBackground=false;
    FDelegateHandle BackgroundHandle, ForegroundHandle, DeactivateHandle, ReactivateHandle;
    // Bundled art is not registry content and never participates in scene readiness.
    bool MayUseBundledPlate() const
    {
        return (Purpose == TEXT("title") || Purpose == TEXT("lobby")) &&
            LoadState != EOGNativePresentationLoadState::Ready;
    }
    void PrepareTitlePlate();
    void ReleaseTitlePlate();
    int32 PaintTitlePlate(const FGeometry& Geometry, FSlateWindowElementList& Elements, int32 Layer, float Opacity) const;
    UPROPERTY(Transient) TObjectPtr<UTexture2D> TitlePlate;
    uint64 TitlePlateGeneration = 0;
    bool bPlateRequested = false;
    float PlateReveal = 0.f;
    void CompleteLoad(uint64 ExpectedGeneration);
    void ReleaseScene();
    void HandleRuntimeRelease();
    void HandleDefinitionsChanged(int64 Revision);
    void ApplyProfile(const FOGPlayerProfileSettings& Profile);
    void RecordFailure(const FString& Detail);
    FName Purpose = FName(TEXT("title"));
    EOGNativePresentationLoadState LoadState = EOGNativePresentationLoadState::Neutral;
    UPROPERTY(Transient) TObjectPtr<UImage> SceneImage;
    UPROPERTY(Transient) TObjectPtr<UOGNativePresentationDefinition> SelectedDefinition;
    TWeakObjectPtr<UOGNativePresentationDefinition> HigherCandidate;
    TSharedPtr<FOGDefinitionConsumerLease> HigherSource;
    TSharedPtr<FStreamableHandle> HigherLoad;
    uint64 HigherGeneration = 0;
    bool bHigherFailed = false, bHigherShown = false;
    void RefreshHigherBackground();
    void CompleteHigherBackground(uint64 Generation);
    void ReleaseHigherBackground();
    UPROPERTY(Transient) TObjectPtr<AOGNativePresentationStage> Stage;
    TSharedPtr<FOGDefinitionConsumerLease> Source;
    TSharedPtr<FStreamableHandle> PendingLoad;
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    FDelegateHandle DefinitionsHandle, ProfileHandle, RuntimeReleaseHandle;
    uint64 LoadGeneration = 0;
    float Phase = 0.f;
    bool bActive = true, bReducedMotion = false, bPrivacy = false, bRefreshPending = true;
};
