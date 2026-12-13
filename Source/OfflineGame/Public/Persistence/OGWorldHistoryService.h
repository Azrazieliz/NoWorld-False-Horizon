#pragma once
#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Persistence/OGWorldStore.h"

/** Local protected history metadata. Internal paths and IDs are never labels. */
struct OFFLINEGAME_API FOGTerminatedWorldHistory
{
    FString ArchiveId,CreatedUtc,DatabaseFile,ContentHash,BackupId;
    FOGEntityId RulerId,TerminalReceipt;
    int64 WorldTick=0;
    int32 SchemaVersion=0;
};

class OFFLINEGAME_API FOGWorldHistoryService
{
public:
    static bool List(TArray<FOGTerminatedWorldHistory>& Out,FString& Error);
    /** Re-resolves the retained local manifest, verifies the exact database and
     * terminal consequence and opens SQLite READONLY without migrations. */
    static bool Open(const FString& ArchiveId,FOGTerminatedWorldHistory& Out,
        TUniquePtr<IOGWorldStore>& Reader,FString& Error);
};
