#pragma once
#include "CoreMinimal.h"
#include "Combat/OGCombatLog.h"
#include "OGNativeReactionEvidence.generated.h"

/** An actual consequence retained by the event that admitted a reaction.
 * These quantities never use a displayed estimate, overkill, attempted
 * healing or the latest unrelated packet against the same participant. */
UENUM(BlueprintType)
enum class EOGNativeReactionMagnitude : uint8
{
    Unspecified,
    ActualHpLoss,
    NominalHpLoss,
    OverflowHpLoss,
    BarrierAbsorbed,
    ActualHpRestored,
    NominalHpRestored,
    OverflowHpRestored,
    OverhealBarrierGranted,
    /** Accepted shared packet before the new recipient's own protection. */
    RedirectedDamage
};

namespace OGNativeReactionEvidence
{
    OFFLINEGAME_API bool Supports(EOGNativeReactionMagnitude Magnitude,FName EventType);
    OFFLINEGAME_API bool FromName(FName Name,EOGNativeReactionMagnitude& Out);
    OFFLINEGAME_API bool Read(const FOGCombatLogEvent& Event,FName EventType,
        EOGNativeReactionMagnitude Magnitude,FOGLargeNumber& Out,FString& Error);
}
