#pragma once

#include "World/OGItemKnowledgeCharacterRecords.h"

class IOGWorldStore;

/** Unstowed items are individual instances. A physical placement can aggregate identical units. */
class OFFLINEGAME_API FOGPhysicalItemStack
{
public:
    static constexpr const TCHAR* MutationTickField = TEXT("physical_stack_mutated_world_tick_exact");

    static bool Read(IOGWorldStore& Store, const FOGItemInstanceRecord& Item,
        FOGContainerContentRecord& Placement, FString& Error);

    /** Uses exact creation and known shared physical-stack mutation, not inferred legacy history. */
    static bool ReadAvailableAt(const FOGItemInstanceRecord& Item, int64 Tick, bool& bAvailable, FString& Error);

    /** Called inside the consuming action's WorldStore transaction. An empty recipient consumes the units. */
    static bool Take(IOGWorldStore& Store, const FOGItemInstanceRecord& Item,
        const FOGEntityId& Recipient, int32 Units, const FOGEntityId& EventId, int64 Tick,
        TArray<FOGEntityId>& Received, FString& Error,
        const TCHAR* TransferHistoryKey = TEXT("last_object_action_event"));
};
