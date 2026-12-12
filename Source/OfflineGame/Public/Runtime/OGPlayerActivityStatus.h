#pragma once

#include "CoreMinimal.h"

/** Player projection of a live activity. Technical diagnostics never become
 * display text. A failure is selected by the operation that failed, not by
 * parsing an engine/database error or guessing that an action succeeded. */
enum class EOGPlayerActivityStatus : uint8
{
    Selecting, Ready, Active, Paused, Completed, Loading, MissingContent,
    ParticipantsUnavailable, RequirementsChanged, ControlUnavailable,
    SavePending, Interrupted, Unavailable
};

struct OFFLINEGAME_API FOGPlayerActivityStatus
{
    EOGPlayerActivityStatus State = EOGPlayerActivityStatus::Selecting;
    int32 ParticipantCount = 0;
    bool bPrivacyPresentation = false;
};
