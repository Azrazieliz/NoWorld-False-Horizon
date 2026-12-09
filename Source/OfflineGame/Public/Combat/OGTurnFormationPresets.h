#pragma once

#include "Core/OGEntityId.h"

class IOGWorldStore;
struct FOGTurnBattleState;

struct OFFLINEGAME_API FOGTurnFormationPreset
{
    FOGEntityId Id;
    FString Name;
    TArray<FOGEntityId> Slots;
    FOGEntityId Leader;

    bool Validate(FString& Error) const;
};

struct OFFLINEGAME_API FOGTurnFormationPresets
{
    TArray<FOGTurnFormationPreset> Presets;
    FOGEntityId Active;
    int64 Revision = 0;

    static bool Read(IOGWorldStore& Store, const FOGEntityId& Ruler, FOGTurnFormationPresets& Out, FString& Error);
    /** A null draft switches back to the encounter's own formation. */
    static bool Save(IOGWorldStore& Store, const FOGEntityId& Ruler, int64 ExpectedRevision,
        const FOGTurnFormationPreset* Draft, int64 Tick, FOGTurnFormationPresets& Out, FString& Error);
    static bool ApplyToOpening(IOGWorldStore& Store, const FOGEntityId& Ruler, FOGTurnBattleState& State, FString& Error);
};
