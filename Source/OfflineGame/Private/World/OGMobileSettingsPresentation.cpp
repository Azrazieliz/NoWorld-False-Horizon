#include "World/OGStartingRegionPresentation.h"
#include "GameFramework/PlayerController.h"
#include "Engine/Canvas.h"
#include "UI/OGNativeWorldField.h"
#include "Runtime/OGSemanticAudioRuntime.h"
#include "UI/OGMobileSettingsOverlay.h"
#include "UI/OGGate12NativeOpeningWidget.h"
#include "UI/OGGate12NativeRulerWidget.h"
#include "UI/OGNativePresentationBackdrop.h"
#include "UI/OGNativeWorldHistoryWidget.h"

FOGSemanticCaptionProjection UOGGate12NativeOpeningWidget::ReadTitleCaption() const
{
    if (PresentationBackdrop && IsInViewport() && IsVisible() && !bWorldOptions &&
        Page!=TEXT("confirm_clear") && Page!=TEXT("confirm_terminal")) return PresentationBackdrop->ReadCaption();
    return {};
}

FOGSemanticCaptionProjection UOGGate12NativeRulerWidget::ReadLobbyCaption() const
{
    if (HomeScene && IsInViewport() && IsVisible() && !HasAcquisitionOverlay()) return HomeScene->ReadCaption();
    return {};
}

bool AOGWorldPresentationHud::SynchronizeMobileSettingsOverlay(const AOGWorldPrototypeCharacter* Character,
    bool bShowSettingsShortcut,bool bTitleCaption,bool bMeasureField)
{
    if (HasPlayerHistory())
    {
        if (MobileSettingsOverlay && MobileSettingsOverlay->IsInViewport()) MobileSettingsOverlay->RemoveFromParent();
        return false;
    }
    FOGSemanticCaptionProjection Caption;
    if (bTitleCaption && Gate12NativeOpeningWidget && (!NativeWorldHistoryWidget || !NativeWorldHistoryWidget->IsInViewport()))
        Caption=Gate12NativeOpeningWidget->ReadTitleCaption();
    if (!bTitleCaption && Character)
    {
        // Only the possessed player's caption bus or the visible lobby may
        // supply text. Never enumerate remote speakers or hidden actors.
        if (const auto* Audio=Character->FindComponentByClass<UOGSemanticAudioRuntime>())
            Caption=Audio->GetCurrentCaption();
        if (!Caption.bVisible && bShowSettingsShortcut && Gate12NativeRulerWidget)
            Caption=Gate12NativeRulerWidget->ReadLobbyCaption();
    }

    // A hit-transparent, empty SafeZone remains the canvas layout witness when
    // captions stop. Do not mount/unmount or move controls when speech changes.
    if ((!bShowSettingsShortcut && !Caption.bVisible && !bMeasureField) || !PlayerOwner || !PlayerOwner->IsLocalController() || !PlayerOwner->GetLocalPlayer())
    {
        if (MobileSettingsOverlay && MobileSettingsOverlay->IsInViewport())
            MobileSettingsOverlay->RemoveFromParent();
        return false;
    }

    if (!MobileSettingsOverlay)
        MobileSettingsOverlay = CreateWidget<UOGMobileSettingsOverlay>(PlayerOwner, UOGMobileSettingsOverlay::StaticClass());
    if (!MobileSettingsOverlay) return false;

    MobileSettingsOverlay->UpdatePresentation(bShowSettingsShortcut, Caption,bTitleCaption);
    if (!MobileSettingsOverlay->IsInViewport()) MobileSettingsOverlay->AddToViewport(200);
    return MobileSettingsOverlay->IsInViewport();
}

namespace
{
struct FOGMobilePreferenceRow
{
    const TCHAR* Label=nullptr;
    FString Value;
    FName Tap,Decrease,Increase;
    bool bLess=false,bMore=false;
};

const TCHAR* PreferenceCaption(FName Value)
{
    if (Value==TEXT("standard")) return TEXT("Standard");
    if (Value==TEXT("large")) return TEXT("Large");
    if (Value==TEXT("large_text")) return TEXT("Large text");
    if (Value==TEXT("high_contrast")) return TEXT("High contrast");
    if (Value==TEXT("deuteranopia")) return TEXT("Deuteranopia");
    if (Value==TEXT("protanopia")) return TEXT("Protanopia");
    if (Value==TEXT("tritanopia")) return TEXT("Tritanopia");
    if (Value==TEXT("compact")) return TEXT("Compact");
    if (Value==TEXT("comfortable")) return TEXT("Comfortable");
    if (Value==TEXT("dense")) return TEXT("Dense");
    if (Value==TEXT("off")) return TEXT("Off");
    if (Value==TEXT("night")) return TEXT("Night");
    if (Value==TEXT("compressed")) return TEXT("Compressed");
    if (Value==TEXT("full")) return TEXT("Full");
    if (Value==TEXT("portrait")) return TEXT("Portrait");
    if (Value==TEXT("landscape")) return TEXT("Landscape");
    if (Value==TEXT("automatic")) return TEXT("Automatic");
    // A profile may have been written by a different version. Do not send
    // unrecognized storage keys to the screen or imply a guessed option.
    return TEXT("Unknown");
}
}

void AOGWorldPresentationHud::DrawMobileSettings(AOGWorldPrototypeCharacter& Character,
    const FOGNativeWorldField& Field,FLinearColor Surface,FLinearColor Ink,FLinearColor Subtle)
{
    PresentedSettingsPawn=&Character;
    const int32 Page=Character.GetFoundationSettingsPage();
    TArray<FOGMobilePreferenceRow,TInlineAllocator<20>> Rows;
    auto Choice=[&](const TCHAR* Label,FString Value,FName Action)
    {
        auto& Row=Rows.AddDefaulted_GetRef();
        Row.Label=Label; Row.Value=MoveTemp(Value); Row.Tap=Action;
    };
    auto Toggle=[&](const TCHAR* Label,bool bEnabled,FName Action)
    {
        Choice(Label,bEnabled?TEXT("On"):TEXT("Off"),Action);
    };
    auto Adjust=[&](const TCHAR* Label,float Value,const TCHAR* Key,float Low,float High,bool bPercent=false)
    {
        auto& Row=Rows.AddDefaulted_GetRef();
        Row.Label=Label;
        Row.Value=bPercent?FString::Printf(TEXT("%.0f%%"),100.f*Value):
            FString::Printf(TEXT("%.2f"),FMath::IsNearlyZero(Value,.0001f)?0.f:Value);
        Row.Decrease=FName(*FString::Printf(TEXT("OG.Settings.%s.Minus"),Key));
        Row.Increase=FName(*FString::Printf(TEXT("OG.Settings.%s.Plus"),Key));
        Row.bLess=Value>Low+.0001f; Row.bMore=Value<High-.0001f;
    };

    if (Page==0)
    {
        Choice(TEXT("Orientation"),PreferenceCaption(Character.GetOrientationOverride()),TEXT("OG.Settings.Orientation"));
        Adjust(TEXT("Horizontal sensitivity"),Character.GetCameraHorizontalSensitivity(),TEXT("CameraH"),.35f,2.50f);
        Adjust(TEXT("Vertical sensitivity"),Character.GetCameraVerticalSensitivity(),TEXT("CameraV"),.30f,2.f);
        Adjust(TEXT("Camera response"),Character.GetCameraResponseExponent(),TEXT("Response"),1.f,2.5f);
        Toggle(TEXT("Invert horizontal"),Character.GetInvertCameraX(),TEXT("OG.Settings.InvertX"));
        Toggle(TEXT("Invert vertical"),Character.GetInvertCameraY(),TEXT("OG.Settings.InvertY"));
        Toggle(TEXT("Motion blur"),Character.GetMotionBlurEnabled(),TEXT("OG.Settings.MotionBlur"));
        Choice(TEXT("Action hand"),Character.GetLeftHandedControls()?TEXT("Left"):TEXT("Right"),TEXT("OG.Settings.Handedness"));
        Choice(TEXT("Sprint"),Character.GetSprintTogglePreference()?TEXT("Toggle"):TEXT("Hold"),TEXT("OG.Settings.Sprint"));
        Adjust(TEXT("Control size"),Character.GetTouchControlScale(),TEXT("TouchScale"),.75f,1.4f,true);
        Adjust(TEXT("Control opacity"),Character.GetTouchControlOpacity(),TEXT("TouchOpacity"),.30f,1.f,true);
        Adjust(TEXT("Movement deadzone"),Character.GetMovementDeadzone(),TEXT("MoveDeadzone"),0.f,.35f,true);
        Adjust(TEXT("Look deadzone"),Character.GetLookDeadzone(),TEXT("LookDeadzone"),0.f,.25f,true);
        Adjust(TEXT("Stick horizontal"),Character.GetMovementStickInset(),TEXT("MoveInset"),.06f,.34f,true);
        Adjust(TEXT("Stick vertical"),Character.GetMovementStickBottom(),TEXT("MoveBottom"),.08f,.36f,true);
        Adjust(TEXT("Actions horizontal"),Character.GetActionClusterHorizontalOffset(),TEXT("ActionX"),-.08f,.12f,true);
        Adjust(TEXT("Actions vertical"),Character.GetActionClusterVerticalOffset(),TEXT("ActionY"),-.12f,.12f,true);
    }
    else if (Page==1)
    {
        Toggle(TEXT("Privacy"),Character.GetSfwPresentation(),TEXT("OG.Settings.SFW"));
        Toggle(TEXT("Reduced motion"),Character.GetReducedMotion(),TEXT("OG.Settings.ReducedMotion"));
        Toggle(TEXT("Reduced camera shake"),Character.GetReducedCameraShake(),TEXT("OG.Settings.ReducedShake"));
        Toggle(TEXT("Subtitles and captions"),Character.GetSubtitlesEnabled(),TEXT("OG.Settings.Subtitles"));
        Choice(TEXT("Caption style"),PreferenceCaption(Character.GetSubtitlePresentation()),TEXT("OG.Settings.SubtitlePresentation"));
        Choice(TEXT("Readability"),PreferenceCaption(Character.GetUiReadabilityProfile()),TEXT("OG.Settings.Readability"));
        Choice(TEXT("Color vision"),PreferenceCaption(Character.GetColorVisionProfile()),TEXT("OG.Settings.ColorVision"));
        Toggle(TEXT("Haptics"),Character.GetHapticsEnabled(),TEXT("OG.Settings.Haptics"));
        Adjust(TEXT("Haptic strength"),Character.GetHapticsIntensity(),TEXT("HapticsIntensity"),0.f,1.f,true);
        Adjust(TEXT("Interface effects"),Character.GetUiEffectsIntensity(),TEXT("UiEffects"),0.f,1.f,true);
        Choice(TEXT("Damage numbers"),PreferenceCaption(Character.GetDamageNumberPresentation()),TEXT("OG.Settings.DamageNumbers"));
    }
    else if (Page==2)
    {
        Choice(TEXT("Voice language"),TEXT("Choose"),TEXT("OG.Settings.VoiceLanguage"));
        Adjust(TEXT("Master volume"),Character.GetMasterVolume(),TEXT("MasterVolume"),0.f,1.f,true);
        Adjust(TEXT("Music"),Character.GetMusicVolume(),TEXT("MusicVolume"),0.f,1.f,true);
        Adjust(TEXT("Voice"),Character.GetVoiceVolume(),TEXT("VoiceVolume"),0.f,1.f,true);
        Adjust(TEXT("Sound effects"),Character.GetSfxVolume(),TEXT("SfxVolume"),0.f,1.f,true);
        Adjust(TEXT("Ambience"),Character.GetAmbienceVolume(),TEXT("AmbienceVolume"),0.f,1.f,true);
        Choice(TEXT("Dynamic range"),PreferenceCaption(Character.GetDynamicRangeProfile()),TEXT("OG.Settings.DynamicRange"));
    }
    else
    {
        Choice(TEXT("Roster density"),PreferenceCaption(Character.GetRosterDensity()),TEXT("OG.Settings.RosterDensity"));
        Choice(TEXT("Ultimate scenes"),Character.GetCinematicPolicyLabel(),TEXT("OG.Settings.CinematicPolicy"));
        Toggle(TEXT("Prefer auto-download"),Character.GetAutoDownloadEnabled(),TEXT("OG.Settings.AutoDownload"));
        Choice(TEXT("Large downloads"),Character.GetLargeDownloadsUnmeteredOnly()?TEXT("Unmetered only"):TEXT("Any network"),
            TEXT("OG.Settings.DownloadNetwork"));
    }

    // Work in the same measured canvas coordinates as the World. Determine
    // the reachable slice before painting any controls, including on rotation.
    const float U=Field.Unit,Pad=15.f*U,Gap=7.f*U,Button=52.f*U,Step=Button+Gap;
    const float Width=FMath::Min(Field.Width,1080.f*U);
    const float Whole=Width-2.f*Pad;
    const int32 Columns=Whole>=928.f*U && Rows.Num()>5?2:1;
    const float Gutter=24.f*U;
    const float Column=(Whole-Gutter*(Columns-1))/Columns;
    const float Head=64.f*U+Step;
    const float MaxHeight=FMath::Min(Field.Height,1040.f*U);
    const float Available=MaxHeight-2.f*Pad-Head;
    const int32 Fit=FMath::Max(1,FMath::FloorToInt((Available+Gap)/Step));
    const bool bPaged=Rows.Num()>Columns*Fit;
    const int32 Slots=bPaged?FMath::Max(1,Fit-1):FMath::DivideAndRoundUp(Rows.Num(),Columns);
    const int32 Capacity=Columns*Slots;
    if (SettingsPreviousTab!=Page) SettingsRowPage=0;
    else if (SettingsPreviousCapacity>0 && SettingsPreviousCapacity!=Capacity)
        SettingsRowPage=SettingsRowPage*SettingsPreviousCapacity/Capacity;
    SettingsPreviousTab=Page;
    SettingsPreviousCapacity=Capacity;
    SettingsLastRowPage=(Rows.Num()-1)/Capacity;
    SettingsRowPage=FMath::Clamp(SettingsRowPage,0,SettingsLastRowPage);
    const int32 Start=SettingsRowPage*Capacity;
    const int32 End=FMath::Min(Rows.Num(),Start+Capacity);
    const float Height=2.f*Pad+Head+(Slots+(bPaged?1:0))*Step-Gap;
    const float X=Field.Left+.5f*(Field.Width-Width);
    // Keep the tabs still under a finger as the number of rows changes.
    const float Y=Field.Top+.5f*(Field.Height-MaxHeight);
    const float Left=X+Pad;
    DrawRect(FLinearColor(.004f,.003f,.009f,.72f),0,0,Canvas->ClipX,Canvas->ClipY);
    Surface.A=FMath::Max(.97f,Surface.A);
    DrawGamePanel(Surface,X,Y,Width,Height);
    auto Command=[&](const FString& Text,FName Action,float At,float Top,float W,bool bEnabled,bool bPrimary=false)
    {
        DrawGameButton(Text,Action,At,Top,W,Button,bPrimary,bEnabled,119);
        if (bEnabled) PresentedSettingsActions.Add(Action);
    };
    const float Back=94.f*U;
    Command(TEXT("Back"),TEXT("OG.Settings.Toggle"),Left+Whole-Back,Y+Pad,Back,true);
    DrawGameText(TEXT("Settings"),Left,Y+Pad,27.f*U,Ink,Whole-Back-Gap);
    const FString& Issue=Character.GetControlProfileIssue().IsEmpty()?SettingsMenuNotice:Character.GetControlProfileIssue();
    const FString Hint=!Issue.IsEmpty()?Issue:Page==3?TEXT("Local imports are manual."):
        TEXT("Changes save automatically.");
    DrawGameText(Hint,Left,Y+Pad+31.f*U,16.f*U,Issue.IsEmpty()?Subtle:Ink,Whole-Back-Gap);

    const TCHAR* Tabs[]={TEXT("Controls"),TEXT("Access"),TEXT("Audio"),TEXT("Content")};
    const FName Keys[]={TEXT("OG.Settings.Page.Controls"),TEXT("OG.Settings.Page.Accessibility"),
        TEXT("OG.Settings.Page.Audio"),TEXT("OG.Settings.Page.Content")};
    const float TabW=(Whole-3.f*Gap)/4.f;
    for (int32 I=0;I<4;++I)
    {
        const float At=Left+I*(TabW+Gap), Top=Y+Pad+Head-Step;
        Command(Tabs[I],Keys[I],At,Top,TabW,true,I==Page);
        if (I==Page) DrawRect(Ink,At,Top+Button-4.f*U,TabW,4.f*U);
    }

    for (int32 I=Start;I<End;++I)
    {
        const auto& Row=Rows[I];
        const float At=Left+((I-Start)/Slots)*(Column+Gutter),Top=Y+Pad+Head+((I-Start)%Slots)*Step;
        const float ValueW=195.f*U;
        const float ValueAt=At+Column-ValueW;
        DrawGameText(Row.Label,At,Top+15.f*U,18.f*U,Ink,Column-ValueW-Gap);
        if (!Row.Tap.IsNone()) Command(Row.Value,Row.Tap,ValueAt,Top,ValueW,true);
        else
        {
            DrawGameText(Row.Value,ValueAt,Top+15.f*U,19.f*U,Subtle,ValueW-2.f*(Button+Gap));
            Command(TEXT("−"),Row.Decrease,At+Column-2.f*Button-Gap,Top,Button,Row.bLess);
            Command(TEXT("+"),Row.Increase,At+Column-Button,Top,Button,Row.bMore);
        }
        DrawRect(FLinearColor(Subtle.R,Subtle.G,Subtle.B,.2f),At,Top+Button+2.f*U,Column,1.f*U);
    }
    if (!bPaged) return;
    const float NavY=Y+Height-Pad-Button,NavW=FMath::Min(155.f*U,Whole*.34f);
    Command(TEXT("Previous"),TEXT("OG.Settings.Rows.Previous"),Left,NavY,NavW,SettingsRowPage>0);
    Command(TEXT("Next"),TEXT("OG.Settings.Rows.Next"),Left+Whole-NavW,NavY,NavW,SettingsRowPage<SettingsLastRowPage);
    DrawGameText(FString::Printf(TEXT("%d / %d"),SettingsRowPage+1,SettingsLastRowPage+1),
        Left+Whole*.5f-25.f*U,NavY+15.f*U,18.f*U,Subtle,67.f*U);
}

