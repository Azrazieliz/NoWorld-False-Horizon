#include "Runtime/OGPlayerProfileSettings.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
bool ReadSavedProfile(const FString& Path, TSharedPtr<FJsonObject>& Out, int32& OutVersion)
{
    Out.Reset();
    FString Json;
    if (!FFileHelper::LoadFileToString(Json, *Path) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Out) || !Out.IsValid())
    {
        return false;
    }

    // Versionless historical sidecars retain the established default. An
    // explicitly malformed version must not mask a valid previous sidecar.
    const TSharedPtr<FJsonValue> VersionField = Out->TryGetField(TEXT("version"));
    if (!VersionField.IsValid())
    {
        OutVersion = FOGPlayerProfileSettings().Version;
        return true;
    }
    double Version = 0.0;
    if (VersionField->Type != EJson::Number || !VersionField->TryGetNumber(Version) ||
        !FMath::IsFinite(Version) || Version < 1.0 || Version > MAX_int32 ||
        FMath::FloorToDouble(Version) != Version)
    {
        Out.Reset();
        return false;
    }
    OutVersion = static_cast<int32>(Version);
    return true;
}

FString JsonOrDefault(
    const TSharedPtr<FJsonObject>& Root,
    const TCHAR* Field,
    const TCHAR* DefaultValue)
{
    FString Value;
    return Root.IsValid() &&
           Root->TryGetStringField(Field, Value)
        ? Value
        : FString(DefaultValue);
}

bool BoolOrDefault(
    const TSharedPtr<FJsonObject>& Root,
    const TCHAR* Field,
    bool DefaultValue)
{
    bool Value = false;
    return Root.IsValid() &&
           Root->TryGetBoolField(Field, Value)
        ? Value
        : DefaultValue;
}

double NumberOrDefault(
    const TSharedPtr<FJsonObject>& Root,
    const TCHAR* Field,
    double DefaultValue)
{
    double Value = 0.0;
    return Root.IsValid() &&
           Root->TryGetNumberField(Field, Value)
        ? Value
        : DefaultValue;
}
}

bool FOGPlayerProfileSettingsService::Load(
    const FString& ProfilePath,
    FOGPlayerProfileSettings& OutSettings,
    FString& OutError)
{
    OutSettings =
        FOGPlayerProfileSettings();
    OutError.Reset();

    if (ProfilePath.IsEmpty())
    {
        OutError =
            TEXT("Player profile path is empty.");
        return false;
    }

    IFileManager& Files = IFileManager::Get();
    const FString PreviousPath = ProfilePath + TEXT(".previous");
    if (!Files.FileExists(*ProfilePath) && !Files.FileExists(*PreviousPath))
    {
        return true; // Valid first run with the established profile defaults.
    }

    TSharedPtr<FJsonObject> Root;
    if (!ReadSavedProfile(ProfilePath, Root, OutSettings.Version) &&
        !ReadSavedProfile(PreviousPath, Root, OutSettings.Version))
    {
        OutError = TEXT("Neither the current nor previous player profile is readable.");
        return false;
    }

    OutSettings.bSfwPresentation =
        BoolOrDefault(
            Root,
            TEXT("sfw_presentation"),
            false);
    OutSettings.OrientationLock =
        FName(*JsonOrDefault(
            Root,
            TEXT("orientation_lock"),
            TEXT("automatic")));
    OutSettings.RosterDensity =
        FName(*JsonOrDefault(
            Root,
            TEXT("roster_density"),
            TEXT("dense")));

    OutSettings.MasterVolume =
        FMath::Clamp(
            static_cast<float>(
                NumberOrDefault(
                    Root,
                    TEXT("master_volume"),
                    1.0)),
            0.0f,
            1.0f);
    OutSettings.MusicVolume =
        FMath::Clamp(
            static_cast<float>(
                NumberOrDefault(
                    Root,
                    TEXT("music_volume"),
                    1.0)),
            0.0f,
            1.0f);
    OutSettings.EffectsVolume =
        FMath::Clamp(
            static_cast<float>(
                NumberOrDefault(
                    Root,
                    TEXT("effects_volume"),
                    1.0)),
            0.0f,
            1.0f);
    OutSettings.VoiceVolume =
        FMath::Clamp(
            static_cast<float>(
                NumberOrDefault(
                    Root,
                    TEXT("voice_volume"),
                    1.0)),
            0.0f,
            1.0f);
    OutSettings.VoiceLanguage = FName(*JsonOrDefault(Root,TEXT("voice_language"),TEXT("ja")));
    if (OutSettings.VoiceLanguage.IsNone()) OutSettings.VoiceLanguage=TEXT("ja");
    OutSettings.Version=FMath::Max(OutSettings.Version,5);
    OutSettings.SfxVolume =
        FMath::Clamp(
            static_cast<float>(
                NumberOrDefault(
                    Root,
                    TEXT("sfx_volume"),
                    OutSettings.EffectsVolume)),
            0.0f,
            1.0f);
    OutSettings.AmbienceVolume =
        FMath::Clamp(
            static_cast<float>(
                NumberOrDefault(
                    Root,
                    TEXT("ambience_volume"),
                    1.0)),
            0.0f,
            1.0f);
    OutSettings.DynamicRangeProfile =
        FName(*JsonOrDefault(
            Root,
            TEXT("dynamic_range"),
            TEXT("full")));

    OutSettings.bHapticsEnabled =
        BoolOrDefault(
            Root,
            TEXT("haptics_enabled"),
            true);
    OutSettings.HapticsIntensity =
        FMath::Clamp(
            static_cast<float>(NumberOrDefault(
                Root,
                TEXT("haptics_intensity"),
                0.80)),
            0.0f,
            1.0f);
    OutSettings.CameraHorizontalSensitivity =
        FMath::Clamp(
            static_cast<float>(NumberOrDefault(
                Root,
                TEXT("camera_horizontal_sensitivity"),
                1.10)),
            0.35f,
            2.50f);
    OutSettings.CameraVerticalSensitivity =
        FMath::Clamp(
            static_cast<float>(NumberOrDefault(
                Root,
                TEXT("camera_vertical_sensitivity"),
                0.82)),
            0.30f,
            2.00f);
    OutSettings.CameraResponseExponent =
        FMath::Clamp(
            static_cast<float>(NumberOrDefault(
                Root,
                TEXT("camera_response_exponent"),
                1.55)),
            1.0f,
            2.5f);
    OutSettings.bInvertCameraX =
        BoolOrDefault(
            Root,
            TEXT("invert_camera_x"),
            false);
    OutSettings.bInvertCameraY =
        BoolOrDefault(
            Root,
            TEXT("invert_camera_y"),
            false);
    OutSettings.bSprintToggle =
        BoolOrDefault(
            Root,
            TEXT("sprint_toggle"),
            false);
    OutSettings.bLeftHandedControls =
        BoolOrDefault(
            Root,
            TEXT("left_handed_controls"),
            false);
    OutSettings.TouchControlScale =
        FMath::Clamp(
            static_cast<float>(NumberOrDefault(
                Root,
                TEXT("touch_control_scale"),
                1.0)),
            0.75f,
            1.40f);
    OutSettings.TouchControlOpacity =
        FMath::Clamp(
            static_cast<float>(NumberOrDefault(
                Root,
                TEXT("touch_control_opacity"),
                0.74)),
            0.30f,
            1.0f);
    OutSettings.MovementDeadzone =
        FMath::Clamp(
            static_cast<float>(NumberOrDefault(
                Root,
                TEXT("movement_deadzone"),
                0.08)),
            0.0f,
            0.35f);
    OutSettings.LookDeadzone =
        FMath::Clamp(
            static_cast<float>(NumberOrDefault(
                Root,
                TEXT("look_deadzone"),
                0.03)),
            0.0f,
            0.25f);
    OutSettings.MovementStickInset =
        FMath::Clamp(
            static_cast<float>(NumberOrDefault(
                Root,
                TEXT("movement_stick_inset"),
                0.105)),
            0.06f,
            0.34f);
    OutSettings.MovementStickBottom =
        FMath::Clamp(
            static_cast<float>(NumberOrDefault(
                Root,
                TEXT("movement_stick_bottom"),
                0.14)),
            0.08f,
            0.36f);
    OutSettings.ActionClusterHorizontalOffset =
        FMath::Clamp(
            static_cast<float>(NumberOrDefault(
                Root,
                TEXT("action_cluster_horizontal_offset"),
                0.0)),
            -0.08f,
            0.12f);
    OutSettings.ActionClusterVerticalOffset =
        FMath::Clamp(
            static_cast<float>(NumberOrDefault(
                Root,
                TEXT("action_cluster_vertical_offset"),
                0.0)),
            -0.12f,
            0.12f);
    OutSettings.ControlProfileJson =
        JsonOrDefault(
            Root,
            TEXT("control_profile_json"),
            TEXT("{}"));

    OutSettings.bReducedMotion =
        BoolOrDefault(
            Root,
            TEXT("reduced_motion"),
            false);
    OutSettings.bReducedCameraShake =
        BoolOrDefault(
            Root,
            TEXT("reduced_camera_shake"),
            false);
    OutSettings.bMotionBlurEnabled = BoolOrDefault(Root, TEXT("motion_blur_enabled"), true);
    OutSettings.UiEffectsIntensity = static_cast<float>(FMath::Clamp(
        NumberOrDefault(Root, TEXT("ui_effects_intensity"), 1.0), 0.0, 1.0));
    OutSettings.bSubtitlesEnabled =
        BoolOrDefault(
            Root,
            TEXT("subtitles_enabled"),
            true);
    OutSettings.SubtitlePresentation =
        FName(*JsonOrDefault(
            Root,
            TEXT("subtitle_presentation"),
            TEXT("standard")));
    OutSettings.UiReadabilityProfile =
        FName(*JsonOrDefault(
            Root,
            TEXT("ui_readability_profile"),
            TEXT("standard")));
    OutSettings.ColorVisionProfile =
        FName(*JsonOrDefault(
            Root,
            TEXT("color_vision_profile"),
            TEXT("standard")));
    OutSettings.DamageNumberPresentation =
        FName(*JsonOrDefault(
            Root,
            TEXT("damage_number_presentation"),
            TEXT("standard")));
    OutSettings.CinematicPreferencesJson =
        JsonOrDefault(
            Root,
            TEXT("cinematic_preferences_json"),
            TEXT("{}"));

    OutSettings.bAutoDownload =
        BoolOrDefault(
            Root,
            TEXT("auto_download"),
            true);
    OutSettings.NetworkPreferencesJson =
        JsonOrDefault(
            Root,
            TEXT("network_preferences_json"),
            TEXT("{\"large_downloads\":\"unmetered_only\"}"));
    OutSettings.AccessibilityJson =
        JsonOrDefault(
            Root,
            TEXT("accessibility_json"),
            TEXT("{}"));
    OutSettings.AutoCombatPresetJson =
        JsonOrDefault(
            Root,
            TEXT("auto_combat_preset_json"),
            TEXT("{}"));
    OutSettings.CharacterPresentationPreferencesJson =
        JsonOrDefault(Root, TEXT("character_presentation_preferences_json"), TEXT("{}"));

    if (OutSettings.OrientationLock.IsNone())
    {
        OutSettings.OrientationLock =
            FName(TEXT("automatic"));
    }

    return true;
}

namespace
{
// All local presentation writers use this path. Keep staging and rotation
// together, but never hold a file lock while dispatching presentation events.
bool PublishPlayerProfile(
    const FString& ProfilePath,
    const FOGPlayerProfileSettings& Settings,
    FString& OutError)
{
    OutError.Reset();

    const int32 Latest=FOGPlayerProfileSettings().Version;
    if (ProfilePath.IsEmpty() || Settings.Version<1 || Settings.Version>Latest)
    {
        OutError =
            TEXT("Player profile save request is invalid.");
        return false;
    }

    const FString Directory =
        FPaths::GetPath(ProfilePath);
    if (!Directory.IsEmpty() &&
        !IFileManager::Get().MakeDirectory(
            *Directory,
            true) &&
        !IFileManager::Get().DirectoryExists(
            *Directory))
    {
        OutError =
            TEXT("Failed to create player profile directory.");
        return false;
    }

    IFileManager& Files=IFileManager::Get();
    const FString PreviousPath=ProfilePath+TEXT(".previous");
    const bool bPresent=Files.FileExists(*ProfilePath);
    const bool bHasPrevious=Files.FileExists(*PreviousPath);
    TSharedPtr<FJsonObject> Current,Previous;
    int32 CurrentVersion=0,PreviousVersion=0;
    const bool bCurrentOk=bPresent && ReadSavedProfile(ProfilePath,Current,CurrentVersion);
    const bool bPreviousOk=bHasPrevious && ReadSavedProfile(PreviousPath,Previous,PreviousVersion);
    // Both absent is first run. A broken primary can be recovered using a
    // valid alternate, which is not rotated out when it is the only copy.
    // Never use an existing unrecognized alternate as an empty destination.
    if (Files.DirectoryExists(*ProfilePath) || Files.DirectoryExists(*PreviousPath) ||
        (bPresent && !bCurrentOk && !bPreviousOk) || (bHasPrevious && !bPreviousOk) ||
        CurrentVersion>Latest || PreviousVersion>Latest)
    {
        OutError=TEXT("Existing player settings cannot be safely replaced.");
        return false;
    }

    // Carry forward additional fields in otherwise supported sidecars. Do
    // not splice an older recovery profile into a valid current profile.
    const TSharedRef<FJsonObject> Root=bCurrentOk?Current.ToSharedRef():
        bPreviousOk?Previous.ToSharedRef():MakeShared<FJsonObject>();
    Root->SetNumberField(
        TEXT("version"),
        Latest);
    Root->SetBoolField(
        TEXT("sfw_presentation"),
        Settings.bSfwPresentation);
    Root->SetStringField(
        TEXT("orientation_lock"),
        Settings.OrientationLock.IsNone()
            ? TEXT("automatic")
            : Settings.OrientationLock.ToString());
    Root->SetStringField(
        TEXT("roster_density"),
        Settings.RosterDensity.IsNone()
            ? TEXT("comfortable")
            : Settings.RosterDensity.ToString());
    Root->SetNumberField(
        TEXT("master_volume"),
        FMath::Clamp(
            Settings.MasterVolume,
            0.0f,
            1.0f));
    Root->SetNumberField(
        TEXT("music_volume"),
        FMath::Clamp(
            Settings.MusicVolume,
            0.0f,
            1.0f));
    Root->SetNumberField(
        TEXT("effects_volume"),
        FMath::Clamp(
            Settings.EffectsVolume,
            0.0f,
            1.0f));
    Root->SetNumberField(
        TEXT("voice_volume"),
        FMath::Clamp(Settings.VoiceVolume, 0.0f, 1.0f));
    Root->SetStringField(TEXT("voice_language"),Settings.VoiceLanguage.IsNone()?TEXT("ja"):Settings.VoiceLanguage.ToString());
    Root->SetNumberField(
        TEXT("sfx_volume"),
        FMath::Clamp(Settings.SfxVolume, 0.0f, 1.0f));
    Root->SetNumberField(
        TEXT("ambience_volume"),
        FMath::Clamp(Settings.AmbienceVolume, 0.0f, 1.0f));
    Root->SetStringField(
        TEXT("dynamic_range"),
        Settings.DynamicRangeProfile.ToString());
    Root->SetBoolField(
        TEXT("haptics_enabled"),
        Settings.bHapticsEnabled);
    Root->SetNumberField(
        TEXT("haptics_intensity"),
        FMath::Clamp(Settings.HapticsIntensity, 0.0f, 1.0f));
    Root->SetNumberField(
        TEXT("camera_horizontal_sensitivity"),
        FMath::Clamp(Settings.CameraHorizontalSensitivity, 0.35f, 2.50f));
    Root->SetNumberField(
        TEXT("camera_vertical_sensitivity"),
        FMath::Clamp(Settings.CameraVerticalSensitivity, 0.30f, 2.00f));
    Root->SetNumberField(
        TEXT("camera_response_exponent"),
        FMath::Clamp(Settings.CameraResponseExponent, 1.0f, 2.5f));
    Root->SetBoolField(
        TEXT("invert_camera_x"),
        Settings.bInvertCameraX);
    Root->SetBoolField(
        TEXT("invert_camera_y"),
        Settings.bInvertCameraY);
    Root->SetBoolField(
        TEXT("sprint_toggle"),
        Settings.bSprintToggle);
    Root->SetBoolField(
        TEXT("left_handed_controls"),
        Settings.bLeftHandedControls);
    Root->SetNumberField(
        TEXT("touch_control_scale"),
        FMath::Clamp(Settings.TouchControlScale, 0.75f, 1.40f));
    Root->SetNumberField(
        TEXT("touch_control_opacity"),
        FMath::Clamp(Settings.TouchControlOpacity, 0.30f, 1.0f));
    Root->SetNumberField(
        TEXT("movement_deadzone"),
        FMath::Clamp(Settings.MovementDeadzone, 0.0f, 0.35f));
    Root->SetNumberField(
        TEXT("look_deadzone"),
        FMath::Clamp(Settings.LookDeadzone, 0.0f, 0.25f));
    Root->SetNumberField(
        TEXT("movement_stick_inset"),
        FMath::Clamp(Settings.MovementStickInset, 0.06f, 0.34f));
    Root->SetNumberField(
        TEXT("movement_stick_bottom"),
        FMath::Clamp(Settings.MovementStickBottom, 0.08f, 0.36f));
    Root->SetNumberField(
        TEXT("action_cluster_horizontal_offset"),
        FMath::Clamp(Settings.ActionClusterHorizontalOffset, -0.08f, 0.12f));
    Root->SetNumberField(
        TEXT("action_cluster_vertical_offset"),
        FMath::Clamp(Settings.ActionClusterVerticalOffset, -0.12f, 0.12f));
    Root->SetStringField(
        TEXT("control_profile_json"),
        Settings.ControlProfileJson);
    Root->SetBoolField(
        TEXT("reduced_motion"),
        Settings.bReducedMotion);
    Root->SetBoolField(
        TEXT("reduced_camera_shake"),
        Settings.bReducedCameraShake);
    Root->SetBoolField(TEXT("motion_blur_enabled"), Settings.bMotionBlurEnabled);
    Root->SetNumberField(TEXT("ui_effects_intensity"), FMath::Clamp(Settings.UiEffectsIntensity, 0.f, 1.f));
    Root->SetBoolField(
        TEXT("subtitles_enabled"),
        Settings.bSubtitlesEnabled);
    Root->SetStringField(
        TEXT("subtitle_presentation"),
        Settings.SubtitlePresentation.ToString());
    Root->SetStringField(
        TEXT("ui_readability_profile"),
        Settings.UiReadabilityProfile.ToString());
    Root->SetStringField(
        TEXT("color_vision_profile"),
        Settings.ColorVisionProfile.ToString());
    Root->SetStringField(
        TEXT("damage_number_presentation"),
        Settings.DamageNumberPresentation.ToString());
    Root->SetStringField(
        TEXT("cinematic_preferences_json"),
        Settings.CinematicPreferencesJson);
    Root->SetBoolField(
        TEXT("auto_download"),
        Settings.bAutoDownload);
    Root->SetStringField(
        TEXT("network_preferences_json"),
        Settings.NetworkPreferencesJson);
    Root->SetStringField(
        TEXT("accessibility_json"),
        Settings.AccessibilityJson);
    Root->SetStringField(
        TEXT("auto_combat_preset_json"),
        Settings.AutoCombatPresetJson);
    Root->SetStringField(
        TEXT("character_presentation_preferences_json"),
        Settings.CharacterPresentationPreferencesJson);

    FString Json;
    const TSharedRef<TJsonWriter<>> Writer =
        TJsonWriterFactory<>::Create(&Json);
    if (!FJsonSerializer::Serialize(
            Root,
            Writer))
    {
        OutError =
            TEXT("Failed to serialize player profile sidecar.");
        return false;
    }

    const FString PendingPath = ProfilePath + TEXT(".pending.") +
        FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString PendingPrevious=PendingPath+TEXT(".previous");
    if (Files.FileExists(*PendingPath) || Files.FileExists(*PendingPrevious) ||
        Files.DirectoryExists(*PendingPath) || Files.DirectoryExists(*PendingPrevious))
    {
        OutError=TEXT("Profile staging is unavailable.");
        return false;
    }
    ON_SCOPE_EXIT
    {
        if (Files.FileExists(*PendingPath)) Files.Delete(*PendingPath,false,true,true);
        if (Files.FileExists(*PendingPrevious)) Files.Delete(*PendingPrevious,false,true,true);
    };
    FString RoundTrip;
    TSharedPtr<FJsonObject> Staged;
    if (!FFileHelper::SaveStringToFile(Json, *PendingPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) ||
        !FFileHelper::LoadFileToString(RoundTrip,*PendingPath) ||
        !RoundTrip.Equals(Json,ESearchCase::CaseSensitive) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(RoundTrip),Staged) || !Staged.IsValid())
    {
        OutError = TEXT("Failed to stage player profile settings.");
        return false;
    }

    // Keep the last readable profile until its replacement is complete.
    // If Android terminates between these operations, Load still has it.
    if (bCurrentOk)
    {
        // A short copy must not replace the good alternate or authorize a
        // primary write. This is the original file, not the reserialized JSON.
        TSharedPtr<FJsonObject> Reopened; int32 Revision=0;
        if (Files.Copy(*PendingPrevious,*ProfilePath,false,false)!=COPY_OK ||
            Files.FileSize(*PendingPrevious)!=Files.FileSize(*ProfilePath) ||
            !ReadSavedProfile(PendingPrevious,Reopened,Revision) || Revision!=CurrentVersion ||
            !Files.Move(*PreviousPath,*PendingPrevious,true,true))
        {
            OutError=TEXT("Failed to preserve the previous player profile.");
            return false;
        }
    }

    if (!Files.Move(*ProfilePath, *PendingPath, true, true))
    {
        OutError = TEXT("Failed to publish player profile settings.");
        return false;
    }

    return true;
}
}

bool FOGPlayerProfileSettingsService::Save(const FString& ProfilePath,
    const FOGPlayerProfileSettings& Settings,FString& OutError)
{
    static FCriticalSection Writers;
    {
        FScopeLock Scope(&Writers);
        if (!PublishPlayerProfile(ProfilePath,Settings,OutError)) return false;
    }
    if (FPaths::IsSamePath(ProfilePath,DefaultProfilePath())) OnSettingsChanged().Broadcast(Settings);
    return true;
}

FOGPlayerProfileSettingsChanged& FOGPlayerProfileSettingsService::OnSettingsChanged()
{
    static FOGPlayerProfileSettingsChanged Changed;
    return Changed;
}

FString FOGPlayerProfileSettingsService::DefaultProfilePath()
{
    return FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("OfflineGame"),
        TEXT("PlayerProfile.json"));
}

FName FOGPlayerProfileSettingsService::ResolveOrientation(
    const FOGPlayerProfileSettings& Settings,
    FName ModePreferredOrientation)
{
    if (Settings.OrientationLock.IsNone() ||
        Settings.OrientationLock ==
            FName(TEXT("automatic")))
    {
        return ModePreferredOrientation.IsNone()
            ? FName(TEXT("portrait"))
            : ModePreferredOrientation;
    }

    return Settings.OrientationLock;
}
