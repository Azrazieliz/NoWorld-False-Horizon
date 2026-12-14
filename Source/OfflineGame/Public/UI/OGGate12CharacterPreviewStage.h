#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Core/OGEntityId.h"
#include "Content/OGContentId.h"
#include "Content/OGDefinitionLibrary.h"
#include "UI/OGCharacterVisualPin.h"
#include "OGGate12CharacterPreviewStage.generated.h"

class USceneComponent;
class USceneCaptureComponent2D;
class UTextureRenderTarget2D;
class USkeletalMeshComponent;
class UPointLightComponent;
class UMaterialInstanceDynamic;
class UOGGameCoreSubsystem;
class UOGSharedMotionControllerComponent;
struct FOGPlayerProfileSettings;

/** Off-map isolated presentation stage. Its input must be an authored
 * non-Pawn actor containing the real imported modular skeletal meshes.
 * Stage and capture never acquire an owned Manifestation or alter saves.
 */
UCLASS(NotPlaceable)
class OFFLINEGAME_API AOGGate12CharacterPreviewStage : public AActor
{
    GENERATED_BODY()
public:
    AOGGate12CharacterPreviewStage();

    bool InitializeApprovedPreview(TSoftClassPtr<AActor> PreviewSource,FOGCharacterVisualPin Pin);
    bool InitializeApprovedPreview(const TSoftClassPtr<AActor>& PreviewSource,
        const FOGEntityId& RulerId,
        const FOGContentId& IdentityId,
        const FOGContentId& VersionId,
        const FOGEntityId& ManifestationId,
        bool bSfwPresentation)
    {
        return InitializeApprovedPreview(PreviewSource,
            {RulerId,{},ManifestationId,IdentityId,VersionId,TEXT("Inspection"),true,bSfwPresentation});
    }

    /** Development-only visual inspection of the exact existing imported
     * Luminous QA Blueprint. It is NEVER an owned character, never a Registry
     * entry, never a production preview, and has no persistence side effects.
     * Disabled in shipping builds. */
    bool InitializeDevelopmentQaPreview(UClass* SourceQaClass);

    /** Only this existing QA class is permitted in the noncanonical viewer. */
    static bool IsDevelopmentQaClassAllowed(const UClass* SourceQaClass);

    UTextureRenderTarget2D* GetLiveRenderTarget() const { return RenderTarget; }
    /** No bare inverse-opacity SceneColor texture may be handed to Slate. */
    UMaterialInstanceDynamic* CreatePreviewCutout(UObject* Outer);
    /** Actual transient imported mesh components installed for QA; no synthetic actor. */
    int32 GetDevelopmentQaSourcePartCount() const { return DevelopmentQaMeshParts.Num(); }
    /** Freeze a roster thumbnail to cap Android scene-capture frame cost. */
    void SetLiveCapture(bool bLive);
    /** Presentation-only inspection of actual native bounds; compatible with any body plan. */
    void OrbitInspection(const FVector2D& NormalizedDelta);
    void ZoomInspection(float Stops);
    void ResetInspection();
    void SetInspectionAspect(float Aspect);
    void ReleasePreview();

protected:
    virtual void Tick(float DeltaSeconds) override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
    struct FPreviewSession;
    TSharedPtr<FPreviewSession> Session;
    bool BeginApprovedCapture(FOGCharacterVisualPin Pin);
    bool UpdateApprovedCapture(float DeltaSeconds);
    void ConfigureApprovedCapture(bool bLive);
    void EndApprovedCapture();
    void DirtyApprovedCapture();
    void AdvancePerformance(const TSharedPtr<FPreviewSession>& State);
    void StopPerformance(const TSharedPtr<FPreviewSession>& State);
    void OnPerformanceEnded(UOGSharedMotionControllerComponent* Controller,FName Action,FName MotionId);
    void FitActualGeometry();
    void UpdateInspectionCamera();
    void ApplyInspectionProfile(const FOGPlayerProfileSettings& Profile);
    FVector InspectionCenter=FVector::ZeroVector;
    double InspectionRadius=0.;
    float InspectionYaw=180.f,InspectionPitch=0.f,InspectionZoom=1.f,InspectionAspect=2.f/3.f;
    bool bManualInspection=false,bInspectionReducedMotion=false;
    FDelegateHandle InspectionProfileHandle;
    bool ValidatePreviewSource();
    FSoftObjectPath PreviewClassPath;
    TUniquePtr<FOGDefinitionConsumerLease> PreviewDefinitionLease;
    TUniquePtr<FOGDefinitionConsumerLease> CutoutLease;
    TWeakObjectPtr<UOGGameCoreSubsystem> PreviewCore;
    UPROPERTY(VisibleAnywhere)
    TObjectPtr<USceneComponent> StageRoot;

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<USceneComponent> ModelTurntable;

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<USceneCaptureComponent2D> Capture;

    UPROPERTY(Transient)
    TObjectPtr<UTextureRenderTarget2D> RenderTarget;

    UPROPERTY(Transient)
    TObjectPtr<AActor> PreviewActor;

    /** Passive imported geometry in development viewer; never a gameplay Pawn
     * or a new canonical Manifestation. Cleared when viewer closes. */
    UPROPERTY(Transient)
    TArray<TObjectPtr<USkeletalMeshComponent>> DevelopmentQaMeshParts;

    UPROPERTY(Transient)
    TArray<TObjectPtr<UPointLightComponent>> DevelopmentQaLights;
};
