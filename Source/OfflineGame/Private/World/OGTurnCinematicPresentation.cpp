#include "World/OGStartingRegionPresentation.h"

#include "Combat/OGTurnContactActionComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Runtime/OGImmersivePresentationSubsystem.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "Runtime/OGPresentationModeSubsystem.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
TSharedRef<FJsonObject> ReadPreferences(const FString& Json)
{
    TSharedPtr<FJsonObject> Parsed;
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Parsed) && Parsed)
        return Parsed.ToSharedRef();
    return MakeShared<FJsonObject>();
}

void ReadViewed(const FJsonObject& Root, TSet<FString>& Viewed)
{
    Viewed.Reset();
    const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
    if (!Root.TryGetArrayField(TEXT("viewed_ultimate_cinematics"), Rows)) return;
    for (const auto& Row : *Rows)
    {
        FString Key;
        if (Row && Row->TryGetString(Key) && !Key.IsEmpty()) Viewed.Add(MoveTemp(Key));
    }
}
}

void AOGWorldPrototypeCharacter::ApplyCinematicPreferences(const FString& Json)
{
    const auto Root = ReadPreferences(Json);
    FString Policy;
    Root->TryGetStringField(TEXT("ultimate_cinematics"), Policy);
    if (Policy == TEXT("always") || Policy == TEXT("shortened") ||
        Policy == TEXT("skip_auto") || Policy == TEXT("never"))
        CinematicRepeatPolicy = FName(*Policy);
    else
        CinematicRepeatPolicy = TEXT("first_time");
    ReadViewed(*Root, ViewedUltimateCinematics);
}

FString AOGWorldPrototypeCharacter::GetCinematicPolicyLabel() const
{
    if (CinematicRepeatPolicy == TEXT("always")) return TEXT("Full");
    if (CinematicRepeatPolicy == TEXT("shortened")) return TEXT("Shortened");
    if (CinematicRepeatPolicy == TEXT("skip_auto")) return TEXT("Skip during Auto");
    if (CinematicRepeatPolicy == TEXT("never")) return TEXT("Off");
    return TEXT("First time");
}

void AOGWorldPrototypeCharacter::BeginTurnUltimateCinematic(UOGTurnContactActionComponent& Contact,
    FString Key, bool bAuto)
{
    UltimateCameraContact = &Contact;
    UltimateCameraReceipt = Contact.GetPendingActionReceipt();
    UltimateCameraKey = MoveTemp(Key);
    UltimateCameraStart = GetWorld()->GetTimeSeconds();
    bUltimateCameraInAuto = bAuto;
    bUltimateCameraShown = false;
}

float AOGWorldPrototypeCharacter::ReadUltimateCameraWeight() const
{
    if (CinematicRepeatPolicy == TEXT("never") ||
        (CinematicRepeatPolicy == TEXT("skip_auto") && bUltimateCameraInAuto) ||
        (CinematicRepeatPolicy == TEXT("first_time") && ViewedUltimateCinematics.Contains(UltimateCameraKey)))
        return 0.f;
    const auto* Game = GetGameInstance();
    const auto* Mode = Game ? Game->GetSubsystem<UOGPresentationModeSubsystem>() : nullptr;
    const auto* XR = Game ? Game->GetSubsystem<UOGImmersivePresentationSubsystem>() : nullptr;
    if (!GetWorld() || (Mode && Mode->GetMode() != EOGPresentationMode::World) || (XR && XR->IsImmersive()))
        return 0.f;

    const float Seconds = FMath::Max(0.f, static_cast<float>(GetWorld()->GetTimeSeconds() - UltimateCameraStart));
    const float FadeIn = FMath::Clamp(Seconds * 9.f, 0.f, 1.f);
    if (CinematicRepeatPolicy != TEXT("shortened")) return FadeIn;
    const float FadeOut = FMath::Clamp((.36f - Seconds) * 8.f, 0.f, 1.f);
    return FMath::Min(FadeIn, FadeOut);
}

void AOGWorldPrototypeCharacter::FinishTurnUltimateCinematic(const FOGEntityId& Receipt)
{
    if (Receipt != UltimateCameraReceipt || !bUltimateCameraShown || UltimateCameraKey.IsEmpty() ||
        ViewedUltimateCinematics.Contains(UltimateCameraKey)) return;

    FOGPlayerProfileSettings Profile;
    if (!LoadMutablePlayerProfile(Profile)) return;
    const auto Root = ReadPreferences(Profile.CinematicPreferencesJson);
    TSet<FString> Viewed;
    ReadViewed(*Root, Viewed);
    Viewed.Add(UltimateCameraKey);
    TArray<FString> Keys = Viewed.Array();
    Keys.Sort();
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const FString& Key : Keys) Rows.Add(MakeShared<FJsonValueString>(Key));
    Root->SetArrayField(TEXT("viewed_ultimate_cinematics"), MoveTemp(Rows));
    if (!FJsonSerializer::Serialize(Root, TJsonWriterFactory<>::Create(&Profile.CinematicPreferencesJson))) return;
    FString Error;
    if (FOGPlayerProfileSettingsService::Save(FOGPlayerProfileSettingsService::DefaultProfilePath(), Profile, Error))
        ViewedUltimateCinematics = MoveTemp(Viewed);
}
