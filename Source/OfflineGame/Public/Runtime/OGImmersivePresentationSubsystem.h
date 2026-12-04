#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "OGImmersivePresentationSubsystem.generated.h"

class AOGImmersiveView;
class AOGWorldPrototypeCharacter;
class APlayerController;
class APawn;
class UUserWidget;
class UOGImmersiveControls;

UENUM(BlueprintType)
enum class EOGDisplayMedium : uint8
{
    Flat,
    ImmersiveVR
};

/** A local projection of the current game. Neither tracking nor widget focus is saved to the World. */
UCLASS()
class OFFLINEGAME_API UOGImmersivePresentationSubsystem final : public UGameInstanceSubsystem
{
    GENERATED_BODY()

public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;

    EOGDisplayMedium GetDisplayMedium() const { return Medium; }
    bool IsImmersive() const { return Medium == EOGDisplayMedium::ImmersiveVR; }
    bool CanOfferImmersive() const;
    bool RequestDisplayMedium(EOGDisplayMedium Requested, FString& Error);
    const FString& GetStatus() const { return Status; }

    bool PresentWidget(UUserWidget* Widget, int32 ZOrder);
    void DismissWidget(UUserWidget* Widget);
    bool IsWidgetPresented(const UUserWidget* Widget) const;

    void Recenter();
    void OpenControls();
    void SetControlsVisible(bool bVisible);
    void InvokeWorldControl(FName Command);
    bool AreControlsVisible() const { return bControlsVisible; }

private:
    bool Tick(float DeltaSeconds);
    bool EnterTrackedView(APlayerController& Controller);
    void LeaveTrackedView(bool bReturnToViewport, bool bTrackingLost);
    void UpdateTrackedInput(APlayerController& Controller, AOGWorldPrototypeCharacter* Pawn,
        float DeltaSeconds, const FQuat& HeadOrientation);
    void ReleaseHeldInput();
    void RefreshOrigin(APlayerController& Controller, AOGWorldPrototypeCharacter* Pawn,
        const FVector& HeadPosition);

    EOGDisplayMedium Medium = EOGDisplayMedium::Flat;
    FTSTicker::FDelegateHandle Ticker;
    TWeakObjectPtr<AOGImmersiveView> View;
    TWeakObjectPtr<APlayerController> ActiveController;
    TWeakObjectPtr<AActor> FlatViewTarget;
    TWeakObjectPtr<APawn> FlatPawn;
    TWeakObjectPtr<AOGWorldPrototypeCharacter> InputPawn;
    TMap<TWeakObjectPtr<UUserWidget>, int32> MountedWidgets;
    UPROPERTY(Transient) TObjectPtr<UOGImmersiveControls> Controls;
    FIntPoint SurfaceSize = FIntPoint::ZeroValue;
    FString Status;
    FVector PanelHeadOffset = FVector::ZeroVector;
    FVector TranslationOffset = FVector::ZeroVector;
    float BaseYaw = 0.f;
    float YawOffset = 0.f;
    double EntryDeadline = 0.;
    bool bRequestedStereo = false;
    bool bUseHeadsetAtStartup = false;
    bool bControlsVisible = false;
    bool bExitRequested = false;
    bool bMenuDown = false;
    bool bSelectDown[2] = {};
    bool bWidgetDown[2] = {};
    bool bNeutralHand[2] = {true, true};
    bool bJumpDown = false;
    bool bAttackDown = false;
    bool bDodgeDown = false;
    bool bTurnHeld = false;
    bool bAwaitNeutral = true;
    bool bPriorMouseCursor = false;
};
