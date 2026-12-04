#include "Runtime/OGImmersiveSettings.h"

#include "Dom/JsonObject.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

FOGImmersiveSettings FOGImmersiveSettings::FromProfile(const FOGPlayerProfileSettings& Profile)
{
    FOGImmersiveSettings Settings;
    Settings.bLeftHanded = Profile.bLeftHandedControls;
    TSharedPtr<FJsonObject> Root;
    const TSharedPtr<FJsonObject>* Comfort = nullptr;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Profile.ControlProfileJson), Root) || !Root ||
        !Root->TryGetObjectField(TEXT("immersive_v1"), Comfort) || !Comfort || !Comfort->IsValid())
        return Settings;

    const FJsonObject& Data = **Comfort;
    Data.TryGetBoolField(TEXT("left_handed"), Settings.bLeftHanded);
    Data.TryGetBoolField(TEXT("smooth_turn"), Settings.bSmoothTurn);
    Data.TryGetBoolField(TEXT("prefer_teleport"), Settings.bPreferTeleport);
    Data.TryGetBoolField(TEXT("seated"), Settings.bSeated);
    Data.TryGetBoolField(TEXT("reduce_camera_effects"), Settings.bReduceCameraEffects);
    auto ReadSetting = [&](const TCHAR* Key, float Default, float Minimum, float Maximum)
    {
        double Value;
        return Data.TryGetNumberField(Key, Value) && FMath::IsFinite(Value) ?
            static_cast<float>(FMath::Clamp(Value, static_cast<double>(Minimum), static_cast<double>(Maximum))) : Default;
    };
    Settings.MoveScale = ReadSetting(TEXT("move_scale"), Settings.MoveScale, .30f, 1.f);
    Settings.UiScale = ReadSetting(TEXT("ui_scale"), Settings.UiScale, .8f, 1.5f);
    Settings.HeightOffset = ReadSetting(TEXT("height_offset_cm"), Settings.HeightOffset, -35.f, 35.f);
    return Settings;
}

bool FOGImmersiveSettings::Save(FString& Error) const
{
    FOGPlayerProfileSettings Profile;
    const FString Path = FOGPlayerProfileSettingsService::DefaultProfilePath();
    if (!FOGPlayerProfileSettingsService::Load(Path, Profile, Error)) return false;

    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Profile.ControlProfileJson), Root) || !Root)
    {
        Error = TEXT("The existing control profile could not be read.");
        return false;
    }
    auto Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("left_handed"), bLeftHanded);
    Data->SetBoolField(TEXT("smooth_turn"), bSmoothTurn);
    Data->SetBoolField(TEXT("prefer_teleport"), bPreferTeleport);
    Data->SetBoolField(TEXT("seated"), bSeated);
    Data->SetBoolField(TEXT("reduce_camera_effects"), bReduceCameraEffects);
    Data->SetNumberField(TEXT("move_scale"), MoveScale);
    Data->SetNumberField(TEXT("ui_scale"), UiScale);
    Data->SetNumberField(TEXT("height_offset_cm"), HeightOffset);
    Root->SetObjectField(TEXT("immersive_v1"), Data);
    FString Saved;
    if (!FJsonSerializer::Serialize(Root.ToSharedRef(), TJsonWriterFactory<>::Create(&Saved)))
    {
        Error = TEXT("The VR controls could not be saved.");
        return false;
    }
    Profile.ControlProfileJson = MoveTemp(Saved);
    return FOGPlayerProfileSettingsService::Save(Path, Profile, Error);
}
