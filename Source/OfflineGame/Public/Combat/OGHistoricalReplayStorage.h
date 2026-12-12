#pragma once

#include "Combat/OGCombatHistory.h"

/** Local exercise files are never World backups, canonical events or trusted
 * combat evidence. Paths are constructed only from actual canonical GUIDs. */
class OFFLINEGAME_API FOGHistoricalReplayStorage
{
public:
    static bool Save(const FOGHistoricalCombatReplay& Replay,FString& Error);
    static bool List(const FOGEntityId& Ruler,TArray<FOGHistoricalExerciseView>& Out,FString& Error);
    static bool Load(const FOGEntityId& Ruler,const FOGEntityId& Session,FString& Out,FString& Error);
    static bool Remove(const FOGEntityId& Ruler,const FOGEntityId& Session,FString& Error);
};
