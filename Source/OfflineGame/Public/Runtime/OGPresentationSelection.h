#pragma once

#include "CoreMinimal.h"

enum class EOGGameplayMode : uint8
{
    Ruler,
    World
};

enum class EOGPresentationMode : uint8
{
    Flat,
    ImmersiveVR
};

/**
 * Session-local presentation selection, deliberately independent of gameplay
 * persistence and vendor SDKs. The future XR session adapter must supply actual
 * readiness and safe-transition information, not merely headset presence.
 */
class OFFLINEGAME_API FOGPresentationSelection
{
public:
    EOGGameplayMode GetGameplayMode() const { return GameplayMode; }
    EOGPresentationMode GetPresentationMode() const { return PresentationMode; }

    bool TrySelectGameplayMode(EOGGameplayMode Requested, bool bSafeCheckpoint)
    {
        if (!bSafeCheckpoint)
        {
            return false;
        }
        GameplayMode = Requested;
        return true;
    }

    bool TrySelectPresentation(EOGPresentationMode Requested, bool bXRSessionReady, bool bSafeCheckpoint)
    {
        if (!bSafeCheckpoint || (Requested == EOGPresentationMode::ImmersiveVR && !bXRSessionReady))
        {
            return false;
        }
        PresentationMode = Requested;
        return true;
    }

    // Only the presentation state changes. The XR adapter must separately
    // suspend interaction and restore a safe flat camera or pause screen.
    void OnXRSessionLost()
    {
        PresentationMode = EOGPresentationMode::Flat;
    }

private:
    EOGGameplayMode GameplayMode = EOGGameplayMode::Ruler;
    EOGPresentationMode PresentationMode = EOGPresentationMode::Flat;
};
