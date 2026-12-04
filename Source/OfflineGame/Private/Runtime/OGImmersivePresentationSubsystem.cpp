#include "Runtime/OGImmersivePresentationSubsystem.h"

#include "Blueprint/UserWidget.h"
#include "Components/CapsuleComponent.h"
#include "Components/WidgetInteractionComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "IXRTrackingSystem.h"
#include "InputCoreTypes.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "MotionControllerComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGImmersiveView.h"
#include "Runtime/OGPresentationModeSubsystem.h"
#include "StereoRendering.h"
#include "UI/OGImmersiveControls.h"
#include "World/OGStartingRegionPresentation.h"

#include <initializer_list>

namespace
{
bool ReadHeadPose(FQuat& Orientation, FVector& Position)
{
    return GEngine && GEngine->XRSystem.IsValid() && GEngine->XRSystem->IsHeadTrackingAllowed() &&
        GEngine->XRSystem->GetCurrentPose(IXRTrackingSystem::HMDDeviceId, Orientation, Position) &&
        !Orientation.ContainsNaN() && !Position.ContainsNaN();
}

const TArray<FKey>& ControllerKeys(int32 Hand, FName Suffix)
{
    // The UE input device registers the active OpenXR interaction profile's
    // keys. Inactive profiles contribute no button or axis value.
    static TMap<FString, TArray<FKey>> KeysByControl;
    const FString Part = FString(Hand == 0 ? TEXT("Left_") : TEXT("Right_")) + Suffix.ToString();
    if (const auto* Known = KeysByControl.Find(Part)) return *Known;

    auto& Keys = KeysByControl.Add(Part);
    for (const TCHAR* Profile : {TEXT("OculusTouch_"), TEXT("ValveIndex_"), TEXT("Vive_"),
        TEXT("MixedReality_"), TEXT("HPReverbG2_"), TEXT("SimpleController_"), TEXT("MotionController_")})
    {
        const FKey Key(FName(*(FString(Profile) + Part)));
        if (Key.IsValid()) Keys.Add(Key);
    }
    return Keys;
}

float ControllerAxis(const APlayerController& Controller, int32 Hand, FName Primary, FName Secondary = NAME_None)
{
    auto Read = [&](FName Suffix)
    {
        float Result = 0.f;
        for (const FKey& Key : ControllerKeys(Hand, Suffix))
        {
            const float Value = Controller.GetInputAnalogKeyState(Key);
            if (FMath::IsFinite(Value) && FMath::Abs(Value) > FMath::Abs(Result)) Result = Value;
        }
        return FMath::Clamp(Result, -1.f, 1.f);
    };
    const float Value = Read(Primary);
    return FMath::Abs(Value) > .08f || Secondary.IsNone() ? Value : Read(Secondary);
}

bool ControllerPressed(const APlayerController& Controller, int32 Hand, std::initializer_list<FName> Controls)
{
    for (FName Control : Controls)
        for (const FKey& Key : ControllerKeys(Hand, Control))
            if (Controller.IsInputKeyDown(Key)) return true;
    return false;
}
}

void UOGImmersivePresentationSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    bUseHeadsetAtStartup = CanOfferImmersive() && FParse::Param(FCommandLine::Get(), TEXT("NoWorldVR"));
    if (CanOfferImmersive())
        Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &ThisClass::Tick));
}

void UOGImmersivePresentationSubsystem::Deinitialize()
{
    if (Ticker.IsValid()) FTSTicker::RemoveTicker(Ticker);
    LeaveTrackedView(false, false);
    Super::Deinitialize();
}

bool UOGImmersivePresentationSubsystem::CanOfferImmersive() const
{
#if PLATFORM_WINDOWS || (defined(NOWORLD_STANDALONE_XR) && NOWORLD_STANDALONE_XR)
    return true;
#else
    return false;
#endif
}

bool UOGImmersivePresentationSubsystem::RequestDisplayMedium(EOGDisplayMedium Requested, FString& Error)
{
    Error.Reset();
    UWorld* World = GetGameInstance() ? GetGameInstance()->GetWorld() : nullptr;
    APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
    if (!Controller || !Controller->IsLocalController() || !Controller->GetLocalPlayer())
    {
        Error = TEXT("VR requires the game’s local player.");
        return false;
    }
    if (Requested == Medium && !bRequestedStereo) return true;
    if (auto* Core = GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>();
        Core && !Core->PrepareDisplayMediumTransition(Error)) return false;

    if (Requested == EOGDisplayMedium::Flat)
    {
        LeaveTrackedView(true, false);
        return true;
    }
    if (IsImmersive() || bRequestedStereo) return true;
    if (!CanOfferImmersive() || !GEngine || !GEngine->XRSystem.IsValid() || !GEngine->StereoRenderingDevice.IsValid())
    {
        Error = TEXT("Connect a headset with an active OpenXR runtime.");
        return false;
    }

    ActiveController = Controller;
    FlatViewTarget = Controller->GetViewTarget();
    FlatPawn = Controller->GetPawn();
    bPriorMouseCursor = Controller->bShowMouseCursor;
    bRequestedStereo = GEngine->StereoRenderingDevice->EnableStereo(true) ||
        GEngine->StereoRenderingDevice->IsStereoEnabled();
    if (!bRequestedStereo)
    {
        ActiveController.Reset();
        Error = TEXT("The OpenXR runtime could not open stereo presentation.");
        return false;
    }
    EntryDeadline = FPlatformTime::Seconds() + 8.;
    Status = TEXT("Waiting for headset tracking.");
    return true;
}

bool UOGImmersivePresentationSubsystem::EnterTrackedView(APlayerController& Controller)
{
    FActorSpawnParameters Spawn;
    Spawn.Owner = &Controller;
    Spawn.ObjectFlags = RF_Transient;
    Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    auto* NewView = Controller.GetWorld()->SpawnActor<AOGImmersiveView>(FVector::ZeroVector, FRotator::ZeroRotator, Spawn);
    if (!NewView || !NewView->InitializeLocalView(Controller))
    {
        if (NewView) NewView->Destroy();
        return false;
    }
    BaseYaw = Controller.GetControlRotation().Yaw;
    YawOffset = 0.f;
    TranslationOffset = FVector::ZeroVector;
    SurfaceSize = FIntPoint::ZeroValue;
    View = NewView;
    Medium = EOGDisplayMedium::ImmersiveVR;
    bRequestedStereo = false;
    Status.Reset();
    bAwaitNeutral = true;
    Controller.SetViewTarget(NewView);
    Controller.bShowMouseCursor = false;
    return true;
}

bool UOGImmersivePresentationSubsystem::Tick(float DeltaSeconds)
{
    UWorld* World = GetGameInstance() ? GetGameInstance()->GetWorld() : nullptr;
    auto* Controller = World ? World->GetFirstPlayerController() : nullptr;
    if (!Controller || !Controller->IsLocalController() || !Controller->GetLocalPlayer())
    {
        if (IsImmersive() || bRequestedStereo) LeaveTrackedView(false, false);
        return true;
    }
    if (bExitRequested)
    {
        bExitRequested = false;
        FString Error;
        if (!RequestDisplayMedium(EOGDisplayMedium::Flat, Error) && Controls) Controls->SetPresentationStatus(Error);
        return true;
    }
    const bool bToggleKey = Controller->WasInputKeyJustPressed(EKeys::F10);
    if (bToggleKey || (bUseHeadsetAtStartup && GEngine && GEngine->XRSystem.IsValid()))
    {
        bUseHeadsetAtStartup = false;
        FString Error;
        const auto Target = IsImmersive() || bRequestedStereo ? EOGDisplayMedium::Flat : EOGDisplayMedium::ImmersiveVR;
        if (!RequestDisplayMedium(Target, Error)) Status = MoveTemp(Error);
    }

    if (!IsImmersive() && !bRequestedStereo) return true;
    if (ActiveController.Get() != Controller)
    {
        LeaveTrackedView(false, false);
        return true;
    }

    FQuat Orientation;
    FVector Position;
    if (!ReadHeadPose(Orientation, Position))
    {
        if (IsImmersive() || FPlatformTime::Seconds() >= EntryDeadline)
            LeaveTrackedView(true, true);
        return true;
    }
    if (bRequestedStereo && !EnterTrackedView(*Controller))
    {
        LeaveTrackedView(true, true);
        return true;
    }

    auto* Rig = View.Get();
    if (!Rig)
    {
        LeaveTrackedView(true, true);
        return true;
    }
    if (Controller->GetViewTarget() != Rig) Controller->SetViewTarget(Rig);
    auto* Pawn = Cast<AOGWorldPrototypeCharacter>(Controller->GetPawn());
    if (InputPawn.Get() != Pawn)
    {
        ReleaseHeldInput();
        InputPawn = Pawn;
        bAwaitNeutral = true;
    }
    RefreshOrigin(*Controller, Pawn, Position);
    UpdateTrackedInput(*Controller, Pawn, DeltaSeconds, Orientation);
    return true;
}

void UOGImmersivePresentationSubsystem::RefreshOrigin(APlayerController& Controller,
    AOGWorldPrototypeCharacter* Pawn, const FVector& HeadPosition)
{
    auto* Rig = View.Get();
    if (!Rig) return;
    const auto* Mode = GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>();
    const bool bRuler = Mode && Mode->GetMode() == EOGPresentationMode::Ruler;
    const float Yaw = BaseYaw + YawOffset;
    FVector Floor = Pawn ? Pawn->GetActorLocation() : FVector::ZeroVector;
    if (Pawn && Pawn->GetCapsuleComponent()) Floor.Z -= Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    else if (auto* Flat = FlatViewTarget.Get()) Floor = Flat->GetActorLocation() - FVector(0., 0., 160.);

    Rig->SetActorLocationAndRotation(Floor + TranslationOffset, FRotator(0.f, Yaw, 0.f));
    const FIntPoint Size = bRuler ? FIntPoint(1100, 1360) : FIntPoint(1440, 900);
    if (Size != SurfaceSize)
    {
        SurfaceSize = Size;
        PanelHeadOffset = FRotator(0.f, Yaw, 0.f).RotateVector(HeadPosition);
    }
    const float Scale = bRuler ? .105f : .103f;
    Rig->SetPanelPlacement(Floor + TranslationOffset + PanelHeadOffset, Yaw, SurfaceSize, Scale);
}

void UOGImmersivePresentationSubsystem::UpdateTrackedInput(APlayerController& Controller,
    AOGWorldPrototypeCharacter* Pawn, float DeltaSeconds, const FQuat& HeadOrientation)
{
    auto* Rig = View.Get();
    if (!Rig) return;

    const bool Menu = ControllerPressed(Controller, 1, {TEXT("Menu_Click"), TEXT("B_Click"), TEXT("FaceButton2")}) ||
        ControllerPressed(Controller, 0, {TEXT("Menu_Click")});
    const bool Jump = ControllerPressed(Controller, 1, {TEXT("A_Click"), TEXT("FaceButton1")});
    const bool Attack = ControllerPressed(Controller, 1, {TEXT("Grip_Click"), TEXT("Squeeze_Click")}) ||
        ControllerAxis(Controller, 1, TEXT("Squeeze_Axis"), TEXT("Grip_Axis")) > .7f;
    const bool Dodge = ControllerPressed(Controller, 0, {TEXT("X_Click"), TEXT("FaceButton1")});
    bool Select[2] = {};
    for (int32 Hand = 0; Hand < 2; ++Hand)
    {
        const bool bTracked = Rig->Motion(Hand)->IsTracked();
        auto* Ray = Rig->Pointer(Hand);
        Ray->bEnableHitTesting = bTracked;
        if (bTracked && !Ray->IsActive()) Ray->Activate();
        const bool Pressed = ControllerPressed(Controller, Hand, {TEXT("Trigger_Click"), TEXT("Select_Click")}) ||
            ControllerAxis(Controller, Hand, TEXT("Trigger_Axis")) > (bSelectDown[Hand] ? .45f : .65f);
        bNeutralHand[Hand] = !bTracked || (bNeutralHand[Hand] && Pressed);
        Select[Hand] = bTracked && Pressed && !bNeutralHand[Hand];
    }

    if (bAwaitNeutral)
    {
        bAwaitNeutral = Menu || Jump || Attack || Dodge || Select[0] || Select[1];
        if (bAwaitNeutral) return;
    }
    if (Menu && !bMenuDown) SetControlsVisible(!bControlsVisible);
    bMenuDown = Menu;
    const bool bWorldInput = Pawn && Pawn->IsFoundationWorldInputAllowed() && !bControlsVisible;
    for (int32 Hand = 0; Hand < 2; ++Hand)
    {
        auto* Ray = Rig->Pointer(Hand);
        if (Select[Hand] && !bSelectDown[Hand])
        {
            if (Ray->IsOverInteractableWidget())
            {
                Ray->PressPointerKey(EKeys::LeftMouseButton);
                bWidgetDown[Hand] = true;
            }
            else if (bWorldInput)
            {
                const FHitResult Hit = Ray->GetLastHitResult();
                Pawn->TriggerImmersiveInteraction(Hit.GetActor());
            }
        }
        else if (!Select[Hand] && bWidgetDown[Hand])
        {
            bWidgetDown[Hand] = false;
            if (Rig->Motion(Hand)->IsTracked()) Ray->ReleasePointerKey(EKeys::LeftMouseButton);
            else Ray->Deactivate();
        }
        bSelectDown[Hand] = Select[Hand];
    }

    if (Pawn && bJumpDown && (!Jump || !bWorldInput)) Pawn->HandleWorldHudControl(TEXT("OG.World.Jump"), false);
    if (bWorldInput && Jump && !bJumpDown) Pawn->HandleWorldHudControl(TEXT("OG.World.Jump"), true);
    if (bWorldInput && Attack && !bAttackDown) Pawn->HandleWorldHudControl(TEXT("OG.World.Attack"), true);
    if (bWorldInput && Dodge && !bDodgeDown) Pawn->HandleWorldHudControl(TEXT("OG.World.Dodge"), true);
    bJumpDown = Jump && bWorldInput;
    bAttackDown = Attack;
    bDodgeDown = Dodge;
    if (!bWorldInput) return;

    const float Turn = ControllerAxis(Controller, 1, TEXT("Thumbstick_X"), TEXT("Trackpad_X"));
    if (FMath::Abs(Turn) < .35f) bTurnHeld = false;
    if (FMath::Abs(Turn) >= .7f && !bTurnHeld)
    {
        const float OldYaw = BaseYaw + YawOffset;
        YawOffset = FRotator::NormalizeAxis(YawOffset + FMath::Sign(Turn) * 30.f);
        // Keep the head above the same point during a user-requested snap.
        TranslationOffset += PanelHeadOffset -
            FRotator(0.f, BaseYaw + YawOffset - OldYaw, 0.f).RotateVector(PanelHeadOffset);
        SurfaceSize = FIntPoint::ZeroValue;
        bTurnHeld = true;
    }

    const float Right = ControllerAxis(Controller, 0, TEXT("Thumbstick_X"), TEXT("Trackpad_X"));
    const float Forward = ControllerAxis(Controller, 0, TEXT("Thumbstick_Y"), TEXT("Trackpad_Y"));
    const FRotator Head = HeadOrientation.Rotator();
    Pawn->ApplyImmersiveMovement(FVector2D(Right, Forward),
        FRotator(Head.Pitch, BaseYaw + YawOffset + Head.Yaw, 0.f));
}

void UOGImmersivePresentationSubsystem::ReleaseHeldInput()
{
    if (auto* Pawn = InputPawn.Get(); Pawn && bJumpDown)
        Pawn->HandleWorldHudControl(TEXT("OG.World.Jump"), false);
    for (int32 Hand = 0; Hand < 2; ++Hand)
    {
        const bool bWasPressed = bWidgetDown[Hand];
        bWidgetDown[Hand] = false;
        if (View.IsValid() && bWasPressed) View->Pointer(Hand)->Deactivate();
        bSelectDown[Hand] = false;
        bNeutralHand[Hand] = true;
    }
    bJumpDown = bAttackDown = bDodgeDown = bTurnHeld = bMenuDown = false;
}

void UOGImmersivePresentationSubsystem::LeaveTrackedView(bool bReturnToViewport, bool bTrackingLost)
{
    const bool bHadXR = IsImmersive() || bRequestedStereo;
    ReleaseHeldInput();
    Medium = EOGDisplayMedium::Flat;
    bRequestedStereo = false;
    bControlsVisible = false;

    for (const auto& Entry : MountedWidgets)
        if (auto* Widget = Entry.Key.Get())
        {
            if (View.IsValid()) View->Unmount(Widget);
            if (bReturnToViewport && Widget != Controls && !Widget->IsInViewport()) Widget->AddToViewport(Entry.Value);
        }
    MountedWidgets.Reset();
    Controls = nullptr;

    if (auto* Controller = ActiveController.Get())
    {
        if (bReturnToViewport)
        {
            auto* OtherPawn = Controller->GetPawn();
            AActor* Restore = OtherPawn && OtherPawn != FlatPawn.Get() ? OtherPawn : FlatViewTarget.Get();
            if (!IsValid(Restore)) Restore = OtherPawn;
            Controller->SetViewTarget(IsValid(Restore) ? Restore : Controller);
            Controller->bShowMouseCursor = bPriorMouseCursor;
            if (bTrackingLost)
                if (auto* Pawn = Cast<AOGWorldPrototypeCharacter>(OtherPawn))
                    if (Pawn->IsFoundationWorldInputAllowed()) Pawn->SetFoundationPauseMenuOpen(true);
        }
    }
    if (View.IsValid()) View->Destroy();
    View.Reset();
    ActiveController.Reset();
    FlatPawn.Reset();
    FlatViewTarget.Reset();
    InputPawn.Reset();
    if (bHadXR && GEngine && GEngine->StereoRenderingDevice.IsValid())
        GEngine->StereoRenderingDevice->EnableStereo(false);
    Status = bTrackingLost ? TEXT("Headset tracking ended. The flat interface has been restored.") : FString();
    if (bHadXR && bReturnToViewport)
        if (auto* Mode = GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>())
            Mode->SetMode(Mode->GetMode());
}

bool UOGImmersivePresentationSubsystem::PresentWidget(UUserWidget* Widget, int32 ZOrder)
{
    if (!IsImmersive() || !View.IsValid() || !Widget) return false;
    if (!View->Mount(Widget, ZOrder)) return false;
    MountedWidgets.Add(Widget, ZOrder);
    return true;
}

void UOGImmersivePresentationSubsystem::DismissWidget(UUserWidget* Widget)
{
    if (!Widget) return;
    if (View.IsValid()) View->Unmount(Widget);
    MountedWidgets.Remove(Widget);
}

bool UOGImmersivePresentationSubsystem::IsWidgetPresented(const UUserWidget* Widget) const
{
    return IsImmersive() && Widget && MountedWidgets.Contains(const_cast<UUserWidget*>(Widget));
}

void UOGImmersivePresentationSubsystem::Recenter()
{
    FQuat Orientation;
    FVector Position;
    if (!ReadHeadPose(Orientation, Position)) return;
    if (const auto* Controller = ActiveController.Get())
    {
        BaseYaw = Controller->GetControlRotation().Yaw - Orientation.Rotator().Yaw;
        YawOffset = 0.f;
        TranslationOffset = -FRotator(0.f, BaseYaw, 0.f).RotateVector(FVector(Position.X, Position.Y, 0.));
        SurfaceSize = FIntPoint::ZeroValue;
    }
}

void UOGImmersivePresentationSubsystem::OpenControls()
{
    SetControlsVisible(true);
}

void UOGImmersivePresentationSubsystem::SetControlsVisible(bool bVisible)
{
    auto* Controller = ActiveController.Get();
    if (!IsImmersive() || !Controller) return;
    if (!bVisible)
    {
        DismissWidget(Controls);
        bControlsVisible = false;
        return;
    }
    if (!Controls) Controls = CreateWidget<UOGImmersiveControls>(Controller);
    bControlsVisible = PresentWidget(Controls, 300);
    if (Controls) Controls->SetPresentationStatus(Status);
}

void UOGImmersivePresentationSubsystem::InvokeWorldControl(FName Command)
{
    if (Command == TEXT("exit"))
    {
        bExitRequested = true;
        return;
    }
    if (Command == TEXT("recenter")) Recenter();
    if (Command == TEXT("close") || Command == TEXT("recenter"))
    {
        SetControlsVisible(false);
        return;
    }
    if (auto* Controller = ActiveController.Get())
        if (auto* Hud = Cast<AOGWorldPresentationHud>(Controller->GetHUD()))
            Hud->NotifyHitBoxClick(Command);
    SetControlsVisible(false);
}
