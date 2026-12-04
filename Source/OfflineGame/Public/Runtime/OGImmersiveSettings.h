#pragma once

#include "CoreMinimal.h"

struct FOGPlayerProfileSettings;

/** Device-local comfort and input preferences. */
struct OFFLINEGAME_API FOGImmersiveSettings
{
    bool bLeftHanded = false;
    bool bSmoothTurn = false;
    bool bPreferTeleport = false;
    bool bSeated = false;
    bool bReduceCameraEffects = true;
    float MoveScale = .70f;
    float UiScale = 1.f;
    float HeightOffset = 0.f;

    static FOGImmersiveSettings FromProfile(const FOGPlayerProfileSettings& Profile);
    bool Save(FString& Error) const;
};
