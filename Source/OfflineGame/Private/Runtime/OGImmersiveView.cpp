#include "Runtime/OGImmersiveView.h"

#include "Camera/CameraComponent.h"
#include "Components/SceneComponent.h"
#include "Components/WidgetComponent.h"
#include "Components/WidgetInteractionComponent.h"
#include "GameFramework/PlayerController.h"
#include "MotionControllerComponent.h"
#include "UI/OGImmersiveControls.h"

AOGImmersiveView::AOGImmersiveView()
{
    SetReplicates(false);
    TrackingRoot = CreateDefaultSubobject<USceneComponent>(TEXT("TrackingOrigin"));
    SetRootComponent(TrackingRoot);

    StereoCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("Head"));
    StereoCamera->SetupAttachment(TrackingRoot);
    StereoCamera->bLockToHmd = true;
    StereoCamera->bUsePawnControlRotation = false;

    Surface = CreateDefaultSubobject<UWidgetComponent>(TEXT("NativeSurfaces"));
    Surface->SetupAttachment(TrackingRoot);
    Surface->SetAbsolute(true, true, true);
    Surface->SetWidgetSpace(EWidgetSpace::World);
    Surface->SetDrawSize(FVector2D(1440.f, 900.f));
    Surface->SetBlendMode(EWidgetBlendMode::Transparent);
    Surface->SetTintColorAndOpacity(FLinearColor::White);
    Surface->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    Surface->SetCollisionResponseToAllChannels(ECR_Ignore);
    Surface->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
    Surface->SetTickWhenOffscreen(true);

    LeftAim = CreateDefaultSubobject<UMotionControllerComponent>(TEXT("LeftAim"));
    LeftAim->SetupAttachment(TrackingRoot);
    LeftAim->SetTrackingMotionSource(TEXT("LeftAim"));
    LeftAim->PrimaryComponentTick.bTickEvenWhenPaused = true;
    RightAim = CreateDefaultSubobject<UMotionControllerComponent>(TEXT("RightAim"));
    RightAim->SetupAttachment(TrackingRoot);
    RightAim->SetTrackingMotionSource(TEXT("RightAim"));
    RightAim->PrimaryComponentTick.bTickEvenWhenPaused = true;

    LeftPointer = CreateDefaultSubobject<UWidgetInteractionComponent>(TEXT("LeftPointer"));
    LeftPointer->SetupAttachment(LeftAim);
    RightPointer = CreateDefaultSubobject<UWidgetInteractionComponent>(TEXT("RightPointer"));
    RightPointer->SetupAttachment(RightAim);
    LeftReticle = CreateDefaultSubobject<UWidgetComponent>(TEXT("LeftReticle"));
    RightReticle = CreateDefaultSubobject<UWidgetComponent>(TEXT("RightReticle"));
    for (UWidgetComponent* Reticle : {LeftReticle.Get(), RightReticle.Get()})
    {
        Reticle->SetupAttachment(TrackingRoot);
        Reticle->SetAbsolute(true, true, true);
        Reticle->SetWidgetClass(UOGImmersiveReticle::StaticClass());
        Reticle->SetDrawSize(FVector2D(38.f, 44.f));
        Reticle->SetWidgetSpace(EWidgetSpace::World);
        Reticle->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Reticle->SetBlendMode(EWidgetBlendMode::Transparent);
        Reticle->SetWorldScale3D(FVector(.08f));
        Reticle->SetVisibility(false);
    }
    for (int32 Hand = 0; Hand < 2; ++Hand)
    {
        auto* Ray = Pointer(Hand);
        Ray->PrimaryComponentTick.bTickEvenWhenPaused = true;
        Ray->VirtualUserIndex = 1;
        Ray->PointerIndex = Hand;
        Ray->InteractionDistance = 650.f;
        Ray->InteractionSource = EWidgetInteractionSource::World;
        Ray->TraceChannel = ECC_Visibility;
    }
}

bool AOGImmersiveView::InitializeLocalView(APlayerController& Controller)
{
    Host = CreateWidget<UOGImmersiveWidgetHost>(&Controller);
    if (!Host) return false;
    Surface->SetOwnerPlayer(Controller.GetLocalPlayer());
    Surface->SetWidget(Host);
    return true;
}

UWidgetInteractionComponent* AOGImmersiveView::Pointer(int32 Hand) const
{
    return Hand == 0 ? LeftPointer.Get() : RightPointer.Get();
}

UMotionControllerComponent* AOGImmersiveView::Motion(int32 Hand) const
{
    return Hand == 0 ? LeftAim.Get() : RightAim.Get();
}

void AOGImmersiveView::SetPanelPlacement(const FVector& HeadLocation, float Yaw, FIntPoint Pixels, float Scale)
{
    const FRotator Facing(0.f, Yaw, 0.f);
    Surface->SetWorldLocationAndRotation(HeadLocation + Facing.Vector() * 175.f, FRotator(0.f, Yaw + 180.f, 0.f));
    const FVector2D DrawSize(Pixels.X, Pixels.Y);
    if (Surface->GetDrawSize() != DrawSize) Surface->SetDrawSize(DrawSize);
    Surface->SetWorldScale3D(FVector(Scale));
}

void AOGImmersiveView::UpdateReticle(int32 Hand, bool bShow, const FHitResult& Hit)
{
    auto* Reticle = Hand == 0 ? LeftReticle.Get() : RightReticle.Get();
    const bool bVisible = bShow && Hit.bBlockingHit;
    Reticle->SetVisibility(bVisible);
    if (!bVisible) return;
    Reticle->SetWorldLocationAndRotation(Hit.ImpactPoint + Hit.ImpactNormal * .6f, Hit.ImpactNormal.Rotation());
}

void AOGImmersiveView::SetCameraEffectsReduced(bool bReduced)
{
    StereoCamera->PostProcessSettings.bOverride_MotionBlurAmount = bReduced;
    StereoCamera->PostProcessSettings.MotionBlurAmount = 0.f;
}

bool AOGImmersiveView::Mount(UUserWidget* Widget, int32 Z)
{
    return Host && Host->Mount(Widget, Z);
}

void AOGImmersiveView::Unmount(UUserWidget* Widget)
{
    if (Host) Host->Unmount(Widget);
}
