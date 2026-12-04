#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "OGImmersiveView.generated.h"

class UCameraComponent;
class UMotionControllerComponent;
class UWidgetComponent;
class UWidgetInteractionComponent;
class UUserWidget;
class APlayerController;
class UOGImmersiveWidgetHost;

/** The camera and both controller rays are transient components of the local VR view. */
UCLASS(NotBlueprintable, Transient)
class OFFLINEGAME_API AOGImmersiveView final : public AActor
{
    GENERATED_BODY()

public:
    AOGImmersiveView();
    bool InitializeLocalView(APlayerController& Controller);
    UWidgetInteractionComponent* Pointer(int32 Hand) const;
    UMotionControllerComponent* Motion(int32 Hand) const;

    void SetPanelPlacement(const FVector& HeadLocation, float Yaw, FIntPoint Pixels, float Scale);
    bool Mount(UUserWidget* Widget, int32 Z);
    void Unmount(UUserWidget* Widget);
    void SetCameraEffectsReduced(bool bReduced);
    void UpdateReticle(int32 Hand, bool bShow, const FHitResult& Hit);

private:
    UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> TrackingRoot;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UCameraComponent> StereoCamera;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UWidgetComponent> Surface;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UMotionControllerComponent> LeftAim;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UMotionControllerComponent> RightAim;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UWidgetInteractionComponent> LeftPointer;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UWidgetInteractionComponent> RightPointer;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UWidgetComponent> LeftReticle;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UWidgetComponent> RightReticle;
    UPROPERTY(Transient) TObjectPtr<UOGImmersiveWidgetHost> Host;
};
