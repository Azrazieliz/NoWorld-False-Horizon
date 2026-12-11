#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"

class IOGWorldStore;
struct FOGContentId;
struct FOGCharacterManifestationRecord;

/**
 * Persist an explicitly created local Ruler and its world-specific active
 * binding in the SAME authoritative SQLite store. This does not create an
 * owned Manifestation, a Character Registry Identity, currency, territory,
 * gacha banners, or a diagnostic/test Ruler.
 *
 * The administrative binding has a reserved internal world-record GUID.
 * It is not a Content ID, Registry ID or owned Manifestation UUID.
 */
struct OFFLINEGAME_API FOGGate12LocalRulerBootstrap
{
    static FOGEntityId LocalBindingRecordId();

    /** Read/validate a previous real local Ruler without ever writing. */
    static bool TryLoad(
        IOGWorldStore& Store,
        bool& bOutFound,
        FOGEntityId& OutRulerId,
        FString& OutError,
        FOGEntityId* OutWorldSelection = nullptr);

    /** Recheck the actual local owner, clock and physical reservations.
     * An empty Identity means derive the exact Identity from the stored copy. */
    static bool ReadDeployableWorldManifestation(IOGWorldStore& Store, const FOGEntityId& RulerId,
        const FOGContentId& IdentityId, const FOGEntityId& ManifestationId, int64 WorldTick,
        FOGCharacterManifestationRecord& Out, FString& OutError);

    /** New player selection (including saved restore/possession) also honors
     * the existing roster lock. Does not revoke physical checkpoint custody. */
    static bool ReadSelectableWorldManifestation(IOGWorldStore& Store, const FOGEntityId& RulerId,
        const FOGContentId& IdentityId,const FOGEntityId& ManifestationId,int64 WorldTick,
        FOGCharacterManifestationRecord& Out,FString& OutError);

    /** Optional local control choice in the same saved binding. Empty selects the Ruler. */
    static bool SaveWorldSelection(IOGWorldStore& Store, const FOGEntityId& RulerId,
        const FOGEntityId& ManifestationId, const FOGContentId& IdentityId,
        int64 WorldTick, FString& OutError);

    /**
     * Explicit new-game operation. Entire world-store write is transactional,
     * including binding and real Ruler shell; collision/reentry fails closed.
     */
    static bool Create(
        IOGWorldStore& Store,
        int64 CanonicalWorldTick,
        FOGEntityId& OutRulerId,
        FString& OutError);
};
