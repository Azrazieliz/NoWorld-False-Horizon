#include "Runtime/OGImmersivePresentationSubsystem.h"

#include "Blueprint/UserWidget.h"
#include "Components/CapsuleComponent.h"
#include "Components/WidgetInteractionComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "IXRTrackingSystem.h"
#include "HeadMountedDisplayTypes.h"
#include "InputCoreTypes.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "MotionControllerComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGImmersiveView.h"
#include "Runtime/OGPresentationModeSubsystem.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "Misc/CoreDelegates.h"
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
    bUseHeadsetAtStartup = CanOfferImmersive() &&
        (NOWORLD_STANDALONE_XR || FParse::Param(FCommandLine::Get(), TEXT("NoWorldVR")));
    if (!CanOfferImmersive()) return;
    FOGPlayerProfileSettings Profile;
    FString Error;
    if (FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(), Profile, Error))
        ReadProfile(Profile);
    FOGPlayerProfileSettingsService::OnSettingsChanged().AddUObject(this, &ThisClass::ReadProfile);
    ApplicationInactiveHandle = FCoreDelegates::ApplicationWillDeactivateDelegate.AddUObject(this, &ThisClass::OnApplicationInactive);
    ApplicationBackgroundHandle = FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(this, &ThisClass::OnApplicationInactive);
    Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &ThisClass::Tick));
}

void UOGImmersivePresentationSubsystem::Deinitialize()
{
    if (Ticker.IsValid()) FTSTicker::RemoveTicker(Ticker);
    FOGPlayerProfileSettingsService::OnSettingsChanged().RemoveAll(this);
    FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(ApplicationInactiveHandle);
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(ApplicationBackgroundHandle);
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
    if (GEngine && GEngine->XRSystem.IsValid())
    {
        PriorTrackingOrigin = static_cast<uint8>(GEngine->XRSystem->GetTrackingOrigin());
        GEngine->XRSystem->SetTrackingOrigin(EHMDTrackingOrigin::Floor);
        bOwnsTrackingOrigin = true;
    }
    NewView->SetCameraEffectsReduced(Settings.bReduceCameraEffects);
    bHeightCalibrated = false;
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
    if (Pawn && JumpReleaseAt > 0. && FPlatformTime::Seconds() >= JumpReleaseAt)
    {
        JumpReleaseAt = 0.;
        Pawn->HandleWorldHudControl(TEXT("OG.World.Jump"), false);
    }
    RefreshOrigin(*Controller, Pawn, Position);
    UpdateTrackedInput(*Controller, Pawn, DeltaSeconds, Orientation, Position);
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

    if (!bHeightCalibrated)
    {
        const bool bEyeOrigin = GEngine && GEngine->XRSystem.IsValid() &&
            GEngine->XRSystem->GetTrackingOrigin() == EHMDTrackingOrigin::Eye;
        SeatedCalibration = Settings.bSeated ? 145.f - static_cast<float>(HeadPosition.Z) :
            bEyeOrigin ? 160.f : 0.f;
        bHeightCalibrated = true;
    }
    const FVector Origin = Floor + TranslationOffset + FVector(0., 0., Settings.HeightOffset + SeatedCalibration);
    Rig->SetActorLocationAndRotation(Origin, FRotator(0.f, Yaw, 0.f));
    const FIntPoint Size = bRuler ? FIntPoint(1100, 1360) : FIntPoint(1440, 900);
    if (Size != SurfaceSize)
    {
        SurfaceSize = Size;
        PanelHeadOffset = FRotator(0.f, Yaw, 0.f).RotateVector(HeadPosition);
    }
    const float Scale = (bRuler ? .105f : .103f) * Settings.UiScale;
    Rig->SetPanelPlacement(Origin + PanelHeadOffset, Yaw, SurfaceSize, Scale);
}

void UOGImmersivePresentationSubsystem::UpdateTrackedInput(APlayerController& Controller,
    AOGWorldPrototypeCharacter* Pawn, float DeltaSeconds, const FQuat& HeadOrientation, const FVector& HeadPosition)
{
    auto* Rig = View.Get();
    if (!Rig) return;

    const int32 MoveHand = Settings.bLeftHanded ? 1 : 0;
    const int32 ActionHand = 1 - MoveHand;
    const bool Menu = ControllerPressed(Controller, 1, {TEXT("Menu_Click"), TEXT("B_Click"), TEXT("FaceButton2")}) ||
        ControllerPressed(Controller, 0, {TEXT("Menu_Click"), TEXT("Y_Click"), TEXT("FaceButton2")});
    const bool Jump = ControllerPressed(Controller, ActionHand, {TEXT("A_Click"), TEXT("X_Click"), TEXT("FaceButton1")});
    const bool Attack = ControllerPressed(Controller, ActionHand, {TEXT("Grip_Click"), TEXT("Squeeze_Click")}) ||
        ControllerAxis(Controller, ActionHand, TEXT("Squeeze_Axis"), TEXT("Grip_Axis")) > .7f;
    const bool Dodge = ControllerPressed(Controller, MoveHand, {TEXT("A_Click"), TEXT("X_Click"), TEXT("FaceButton1")});
    const bool Sprint = Rig->Motion(MoveHand)->IsTracked() &&
        ControllerPressed(Controller, MoveHand, {TEXT("Thumbstick_Click"), TEXT("Trackpad_Click")});
    const bool Descend = Rig->Motion(MoveHand)->IsTracked() &&
        (ControllerPressed(Controller, MoveHand, {TEXT("Grip_Click"), TEXT("Squeeze_Click")}) ||
            ControllerAxis(Controller, MoveHand, TEXT("Squeeze_Axis"), TEXT("Grip_Axis")) > .7f);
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
        bAwaitNeutral = Menu || Jump || Attack || Dodge || Sprint || Descend || Select[0] || Select[1];
        if (bAwaitNeutral) return;
    }
    if (Menu && !bMenuDown) SetControlsVisible(!bControlsVisible);
    bMenuDown = Menu;
    const bool bWorldInput = Pawn && Pawn->IsFoundationWorldInputAllowed() && !bControlsVisible;
    const bool bTeleport = bWorldInput && Settings.bPreferTeleport && Pawn->CanUseImmersiveTeleport();
    for (int32 Hand = 0; Hand < 2; ++Hand)
    {
        auto* Ray = Rig->Pointer(Hand);
        const FHitResult Hit = Ray->GetLastHitResult();
        Rig->UpdateReticle(Hand, Rig->Motion(Hand)->IsTracked() &&
            (Ray->IsOverHitTestVisibleWidget() || (bTeleport && Hand == MoveHand)), Hit);
        if (Select[Hand] && !bSelectDown[Hand])
        {
            if (Ray->IsOverInteractableWidget())
            {
                Ray->PressPointerKey(EKeys::LeftMouseButton);
                bWidgetDown[Hand] = true;
            }
            else if (bWorldInput)
            {
                if (bTeleport && Hand == MoveHand)
                {
                    if (!Pawn->TryImmersiveTeleport(Hit)) Status = TEXT("Choose a clear, reachable ground point.");
                    else Status.Reset();
                }
                else
                {
                    Pawn->TriggerImmersiveInteraction(Hit);
                    Status = Pawn->ReadHarvestFeedback();
                }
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

    const bool bSprint = bWorldInput && Sprint;
    const bool bDescend = bWorldInput && Descend && Pawn->ShouldShowTraversalDownForHud();
    if (Pawn && bSprint != bSprintDown) Pawn->HandleWorldHudControl(TEXT("OG.World.Sprint"), bSprint);
    if (Pawn && bDescend != bDescendDown) Pawn->HandleWorldHudControl(TEXT("OG.World.Descend"), bDescend);
    bSprintDown = bSprint;
    bDescendDown = bDescend;
    if (Pawn && bJumpDown && (!Jump || !bWorldInput)) Pawn->HandleWorldHudControl(TEXT("OG.World.Jump"), false);
    if (bWorldInput && Jump && !bJumpDown) Pawn->HandleWorldHudControl(TEXT("OG.World.Jump"), true);
    if (bWorldInput && Attack && !bAttackDown) Pawn->HandleWorldHudControl(TEXT("OG.World.Attack"), true);
    if (bWorldInput && Dodge && !bDodgeDown) Pawn->HandleWorldHudControl(TEXT("OG.World.Dodge"), true);
    bJumpDown = Jump && bWorldInput;
    bAttackDown = Attack;
    bDodgeDown = Dodge;
    const float StepSeconds = FMath::Clamp(DeltaSeconds, 0.f, .05f);
    if (!bWorldInput)
    {
        auto* Pointer = Rig->Pointer(ActionHand);
        const float Scroll = ControllerAxis(Controller, ActionHand, TEXT("Thumbstick_Y"), TEXT("Trackpad_Y"));
        if (Pointer->IsOverHitTestVisibleWidget() && FMath::Abs(Scroll) > .3f)
            Pointer->ScrollWheel(Scroll * StepSeconds * 16.f);
        return;
    }

    const float Turn = ControllerAxis(Controller, ActionHand, TEXT("Thumbstick_X"), TEXT("Trackpad_X"));
    if (Settings.bSmoothTurn)
    {
        if (FMath::Abs(Turn) > .25f) TurnView(Turn * StepSeconds * 70.f, HeadPosition);
    }
    else
    {
        if (FMath::Abs(Turn) < .35f) bTurnHeld = false;
        if (FMath::Abs(Turn) >= .7f && !bTurnHeld)
        {
            TurnView(FMath::Sign(Turn) * 30.f, HeadPosition);
            bTurnHeld = true;
        }
    }

    FVector2D Axis = FVector2D::ZeroVector;
    if (!bTeleport)
    {
        Axis.X = ControllerAxis(Controller, MoveHand, TEXT("Thumbstick_X"), TEXT("Trackpad_X"));
        Axis.Y = ControllerAxis(Controller, MoveHand, TEXT("Thumbstick_Y"), TEXT("Trackpad_Y"));
        Axis *= Settings.MoveScale;
    }
    const FRotator Head = HeadOrientation.Rotator();
    Pawn->ApplyImmersiveMovement(Axis, FRotator(Head.Pitch, BaseYaw + YawOffset + Head.Yaw, 0.f));
}

void UOGImmersivePresentationSubsystem::TurnView(float DeltaYaw, const FVector& HeadPosition)
{
    const FVector LocalPivot(HeadPosition.X, HeadPosition.Y, 0.);
    const FVector OldPosition = FRotator(0.f, BaseYaw + YawOffset, 0.f).RotateVector(LocalPivot);
    YawOffset = FRotator::NormalizeAxis(YawOffset + DeltaYaw);
    TranslationOffset += OldPosition - FRotator(0.f, BaseYaw + YawOffset, 0.f).RotateVector(LocalPivot);
    SurfaceSize = FIntPoint::ZeroValue;
}

void UOGImmersivePresentationSubsystem::ReadProfile(const FOGPlayerProfileSettings& Profile)
{
    const FOGImmersiveSettings Replacement = FOGImmersiveSettings::FromProfile(Profile);
    if (Replacement.bSeated != Settings.bSeated) bHeightCalibrated = false;
    Settings = Replacement;
    if (View.IsValid()) View->SetCameraEffectsReduced(Settings.bReduceCameraEffects);
    if (Controls) Controls->RefreshLabels();
}

void UOGImmersivePresentationSubsystem::OnApplicationInactive()
{
    if (IsImmersive() || bRequestedStereo) LeaveTrackedView(true, true);
}

bool UOGImmersivePresentationSubsystem::ChangeComfortSetting(FName Command)
{
    FOGImmersiveSettings Replacement = Settings;
    if (Command == TEXT("xr.hand")) Replacement.bLeftHanded = !Replacement.bLeftHanded;
    else if (Command == TEXT("xr.turn")) Replacement.bSmoothTurn = !Replacement.bSmoothTurn;
    else if (Command == TEXT("xr.teleport")) Replacement.bPreferTeleport = !Replacement.bPreferTeleport;
    else if (Command == TEXT("xr.seated")) Replacement.bSeated = !Replacement.bSeated;
    else if (Command == TEXT("xr.effects")) Replacement.bReduceCameraEffects = !Replacement.bReduceCameraEffects;
    else if (Command == TEXT("xr.move")) Replacement.MoveScale = Replacement.MoveScale >= .99f ?
        .4f : FMath::Min(1.f, Replacement.MoveScale + .15f);
    else if (Command == TEXT("xr.scale")) Replacement.UiScale = Replacement.UiScale >= 1.49f ?
        .8f : FMath::Min(1.5f, Replacement.UiScale + .15f);
    else if (Command == TEXT("xr.height_down")) Replacement.HeightOffset = FMath::Max(-35.f, Replacement.HeightOffset - 5.f);
    else if (Command == TEXT("xr.height_up")) Replacement.HeightOffset = FMath::Min(35.f, Replacement.HeightOffset + 5.f);
    else return false;

    FString Error;
    const bool bSaved = Replacement.Save(Error);
    if (Controls) Controls->SetPresentationStatus(bSaved ? FString() : Error);
    return true;
}

void UOGImmersivePresentationSubsystem::ReleaseHeldInput()
{
    if (auto* Pawn = InputPawn.Get())
    {
        if (bJumpDown || JumpReleaseAt > 0.) Pawn->HandleWorldHudControl(TEXT("OG.World.Jump"), false);
        if (bSprintDown) Pawn->HandleWorldHudControl(TEXT("OG.World.Sprint"), false);
        if (bDescendDown) Pawn->HandleWorldHudControl(TEXT("OG.World.Descend"), false);
    }
    bSprintDown = bDescendDown = false;
    JumpReleaseAt = 0.;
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
            const auto* Mode = GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>();
            Controller->bShowMouseCursor = Mode && Mode->GetMode() == EOGPresentationMode::Ruler ?
                true : (OtherPawn == FlatPawn.Get() && bPriorMouseCursor);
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
    if (bOwnsTrackingOrigin && GEngine && GEngine->XRSystem.IsValid())
        GEngine->XRSystem->SetTrackingOrigin(static_cast<EHMDTrackingOrigin::Type>(PriorTrackingOrigin));
    bOwnsTrackingOrigin = false;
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
        bHeightCalibrated = false;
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
    if (Controls)
    {
        Controls->RefreshLabels();
        Controls->SetPresentationStatus(Status);
    }
}

void UOGImmersivePresentationSubsystem::InvokeWorldControl(FName Command)
{
    if (Command == TEXT("xr.subtitles"))
    {
        if (auto* Pawn = InputPawn.Get()) Pawn->ToggleSubtitles();
        if (Controls) Controls->RefreshLabels();
        return;
    }
    if (auto* Pawn = InputPawn.Get())
    {
        bool bProfileChanged = true;
        if (Command == TEXT("xr.captions")) Pawn->CycleSubtitlePresentation();
        else if (Command == TEXT("xr.readability")) Pawn->CycleUiReadabilityProfile();
        else if (Command == TEXT("xr.colors")) Pawn->CycleColorVisionProfile();
        else if (Command == TEXT("xr.haptics")) Pawn->ToggleHaptics();
        else if (Command == TEXT("xr.volume_down")) Pawn->AdjustMasterVolume(-.1f);
        else if (Command == TEXT("xr.volume_up")) Pawn->AdjustMasterVolume(.1f);
        else bProfileChanged = false;
        if (bProfileChanged)
        {
            if (Controls) Controls->RefreshLabels();
            return;
        }
    }
    if (ChangeComfortSetting(Command)) return;
    const FString Action = Command.ToString();
    if (Action.StartsWith(TEXT("xr.world.")))
    {
        auto* Pawn = InputPawn.Get();
        if (!Pawn || !Pawn->IsFoundationWorldInputAllowed()) return;
        SetControlsVisible(false);
        if (Command == TEXT("xr.world.lock")) Pawn->HandleWorldHudControl(TEXT("OG.World.Lock"), true);
        else if (Command == TEXT("xr.world.descend")) Pawn->TriggerTraversalDownPulse();
        else if (Command == TEXT("xr.world.skill1")) Pawn->TriggerSkillFromHud(0);
        else if (Command == TEXT("xr.world.skill2")) Pawn->TriggerSkillFromHud(1);
        else if (Command == TEXT("xr.world.ultimate")) Pawn->TriggerUltimateFromHud();
        else
        {
            for (int32 Slot = 0; Slot < FMath::Min(3, Pawn->GetPartySlotCountForHud()); ++Slot)
            {
                if (!Pawn->IsPartySlotAvailableForHud(Slot) || Pawn->IsPartySlotDefeatedForHud(Slot) ||
                    Slot == Pawn->GetControlledPartySlotForHud()) continue;
                if (Action == FString::Printf(TEXT("xr.world.switch.%d"), Slot))
                    Pawn->TriggerPartySwitchFromHud(Slot);
                else if (Action == FString::Printf(TEXT("xr.world.followup.%d"), Slot) && Pawn->IsPartySlotQteReadyForHud(Slot))
                    Pawn->TriggerQteFromHud(Slot);
            }
        }
        return;
    }
    if (Command == TEXT("xr.jump") || Command == TEXT("xr.dodge") || Command == TEXT("xr.attack"))
    {
        SetControlsVisible(false);
        if (auto* Pawn = InputPawn.Get(); Pawn && Pawn->IsFoundationWorldInputAllowed())
        {
            if (Command == TEXT("xr.jump"))
            {
                Pawn->HandleWorldHudControl(TEXT("OG.World.Jump"), true);
                JumpReleaseAt = FPlatformTime::Seconds() + .15;
            }
            else Pawn->HandleWorldHudControl(Command == TEXT("xr.dodge") ?
                TEXT("OG.World.Dodge") : TEXT("OG.World.Attack"), true);
        }
        return;
    }
    if (Command == TEXT("exit"))
    {
        bExitRequested = true;
        return;
    }
    if (Command == TEXT("recenter")) Recenter();
    if (Command == TEXT("close") || Command == TEXT("recenter"))
    {
        if (Command == TEXT("close"))
            if (auto* Pawn = InputPawn.Get(); Pawn && Pawn->IsFoundationPauseMenuOpen())
                Pawn->SetFoundationPauseMenuOpen(false);
        SetControlsVisible(false);
        return;
    }
    if (auto* Controller = ActiveController.Get())
        if (auto* Hud = Cast<AOGWorldPresentationHud>(Controller->GetHUD()))
            Hud->NotifyHitBoxClick(Command);
    if (Command == TEXT("OG.Pause.Toggle")) { if (Controls) Controls->RefreshLabels(); }
    else SetControlsVisible(false);
}
