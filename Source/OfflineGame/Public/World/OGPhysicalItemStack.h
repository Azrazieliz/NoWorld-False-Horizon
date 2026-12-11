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

    /** Require a witnessed physical slot and no competing worn or stowed claim. */
    static bool RequireExclusiveEquipmentClaim(const IOGWorldStore& Store,
        const FOGEquipmentBindingRecord& Binding,FString& Error);

    /** Uses exact creation and known shared physical-stack mutation, not inferred legacy history. */
    static bool ReadAvailableAt(const FOGItemInstanceRecord& Item, int64 Tick, bool& bAvailable, FString& Error);

    /** Actual custody for an active use or physical mutation. A reservation does
     * not erase passive mechanics of an item that remains physically worn.
     * Work and transport settlement may name only their exact retained owner. */
    static bool ReadCustodyAvailability(const IOGWorldStore& Store,const FOGItemInstanceRecord& Item,
        bool& bAvailable,FString& Reason,FString& Error,
        const FOGEntityId& ExecutingProject=FOGEntityId(),const FOGEntityId& ExecutingShipment=FOGEntityId());

    /** Called inside the consuming action's WorldStore transaction. An empty recipient consumes the units. */
    static bool Take(IOGWorldStore& Store, const FOGItemInstanceRecord& Item,
        const FOGEntityId& Recipient, int32 Units, const FOGEntityId& EventId, int64 Tick,
        TArray<FOGEntityId>& Received, FString& Error,
        const TCHAR* TransferHistoryKey = TEXT("last_object_action_event"),
        const FOGEntityId& ExecutingProject=FOGEntityId(),const FOGEntityId& ExecutingShipment=FOGEntityId());
};
