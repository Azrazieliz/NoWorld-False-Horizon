#include "Persistence/OGSQLiteWorldStore.h"
#include "Persistence/OGSQLiteExactInteger.h"

#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "sqlite/sqlite3.h"

namespace
{
bool BindManifestationText(
    sqlite3_stmt* Statement,
    int32 Index,
    const FString& Value)
{
    FTCHARToUTF8 Utf8(*Value);
    return sqlite3_bind_text(
        Statement,
        Index,
        Utf8.Get(),
        Utf8.Length(),
        SQLITE_TRANSIENT) == SQLITE_OK;
}

FString ManifestationColumnText(
    sqlite3_stmt* Statement,
    int32 Column)
{
    const unsigned char* Text =
        sqlite3_column_text(Statement, Column);
    return Text
        ? UTF8_TO_TCHAR(
            reinterpret_cast<const char*>(Text))
        : FString();
}

uint32 ReadDigestWord(const uint8* Digest)
{
    return
        (static_cast<uint32>(Digest[0]) << 24) |
        (static_cast<uint32>(Digest[1]) << 16) |
        (static_cast<uint32>(Digest[2]) << 8) |
        static_cast<uint32>(Digest[3]);
}

FOGEntityId StableMigrationEntityId(
    const FOGEntityId& LegacyManifestationId,
    const FString& Purpose)
{
    const FString Material = FString::Printf(
        TEXT("offlinegame:migration0007:%s:%s"),
        *LegacyManifestationId.ToString(),
        *Purpose);

    FTCHARToUTF8 Utf8(*Material);
    FMD5 Md5;
    Md5.Update(
        reinterpret_cast<const uint8*>(Utf8.Get()),
        Utf8.Length());

    uint8 Digest[16];
    Md5.Final(Digest);

    FGuid Guid(
        ReadDigestWord(Digest),
        ReadDigestWord(Digest + 4),
        ReadDigestWord(Digest + 8),
        ReadDigestWord(Digest + 12));

    if (!Guid.IsValid())
    {
        Guid.D = 1;
    }

    return FOGEntityId(Guid);
}

struct FLegacyManifestationMigrationRow
{
    FOGCharacterManifestationRecord Manifestation;
    int32 DuplicateCount = 0;
    int64 CreatedWorldTick = 0;
};

struct FLegacyGachaEvent
{
    FOGEntityId EventId;
    int64 WorldTick = 0;
    FOGContentId VersionId;
    FName Rarity = NAME_None;
};

bool ParseGachaPayload(
    const FString& PayloadJson,
    FOGContentId& OutIdentityId,
    FOGContentId& OutVersionId,
    FName& OutRarity)
{
    TSharedPtr<FJsonObject> Json;
    const TSharedRef<TJsonReader<>> Reader =
        TJsonReaderFactory<>::Create(PayloadJson);

    if (!FJsonSerializer::Deserialize(Reader, Json) ||
        !Json.IsValid())
    {
        return false;
    }

    FString Identity;
    FString Version;
    FString Rarity;
    if (!Json->TryGetStringField(
            TEXT("identity"),
            Identity) ||
        !Json->TryGetStringField(
            TEXT("version"),
            Version) ||
        !Json->TryGetStringField(
            TEXT("rarity"),
            Rarity))
    {
        return false;
    }

    OutIdentityId = FOGContentId(Identity);
    OutVersionId = FOGContentId(Version);
    OutRarity = FName(*Rarity);
    return OutIdentityId.IsValid() &&
        OutVersionId.IsValid() &&
        !OutRarity.IsNone();
}

bool ReadCountQuery(
    sqlite3* Database,
    const char* Sql,
    int64& OutCount,
    FString& OutError)
{
    OutCount = 0;

    sqlite3_stmt* Statement = nullptr;
    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            TEXT("Failed to prepare migration 0007 validation query.");
        return false;
    }

    if (sqlite3_step(Statement) != SQLITE_ROW)
    {
        OutError =
            TEXT("Failed to execute migration 0007 validation query.");
        sqlite3_finalize(Statement);
        return false;
    }

    OutCount = sqlite3_column_int64(Statement, 0);
    sqlite3_finalize(Statement);
    return true;
}
}

bool FOGSQLiteWorldStore::TryReadNextAcquisitionOrdinal(const FOGEntityId& Owner,const FOGContentId& Identity,
    int64 Tick,int64& Next,FString& Error) const
{
    Next=0; Error.Reset();
    if (!Database || !IsWriteTransactionActive() || !Owner.IsValid() || !Identity.IsValid() || Tick<0)
    { Error=TEXT("The acquisition order requires an actual owner, Identity and owning transaction."); return false; }
    // Migration 0007 already indexes (owner, Identity, acquisition_ordinal).
    // Seek the tail and its immediate predecessor instead of deserializing
    // the entire roster once per draw. Do not ignore retired copies.
    sqlite3_stmt* Statement=nullptr;
    const char* Sql="SELECT manifestation_entity_id,acquisition_ordinal FROM character_manifestations "
        "WHERE owning_ruler_entity_id=?1 AND identity_content_id=?2 ORDER BY acquisition_ordinal DESC LIMIT 2;";
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare acquisition order")); return false; }
    const bool Bound=BindManifestationText(Statement,1,Owner.ToString()) && BindManifestationText(Statement,2,Identity.ToString());
    const int32 Step=Bound?sqlite3_step(Statement):SQLITE_ERROR;
    if (Step==SQLITE_DONE) { sqlite3_finalize(Statement); return true; }
    FGuid Tail;
    if (Step!=SQLITE_ROW || !OGSQLiteExactInteger::InRange(Statement,1,0,MAX_int64-1) ||
        !FGuid::Parse(ManifestationColumnText(Statement,0),Tail) || !Tail.IsValid())
    { sqlite3_finalize(Statement); Error=TEXT("The acquisition order is unavailable, invalid or exhausted."); return false; }
    const int64 Last=sqlite3_column_int64(Statement,1);
    const int32 More=sqlite3_step(Statement);
    const bool Unique=More==SQLITE_DONE || (More==SQLITE_ROW && OGSQLiteExactInteger::InRange(Statement,1,0,Last-1));
    sqlite3_finalize(Statement);
    bool Found=false; FOGCharacterManifestationRecord Copy;
    if (!Unique || !TryReadCharacterManifestation(FOGEntityId(Tail),Found,Copy,Error) || !Found ||
        Copy.OwningRulerId!=Owner || Copy.IdentityId!=Identity || Copy.AcquisitionOrdinal!=Last || Copy.AcquisitionWorldTick>Tick)
    { if (Error.IsEmpty()) Error=TEXT("The last acquired copy does not establish a unique current ordinal."); return false; }
    Next=Last+1;
    return true;
}

bool FOGSQLiteWorldStore::ListCharacterManifestationsByOwnerAndIdentity(
    const FOGEntityId& RulerId,
    const FOGContentId& IdentityId,
    TArray<FOGCharacterManifestationRecord>& OutManifestations,
    FString& OutError) const
{
    OutManifestations.Reset();
    OutError.Reset();

    if (!RulerId.IsValid() ||
        !IdentityId.IsValid())
    {
        OutError =
            TEXT("Manifestation list lookup requires valid owner and Identity IDs.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT manifestation_entity_id "
        "FROM character_manifestations "
        "WHERE owning_ruler_entity_id = ? "
        "AND identity_content_id = ? "
        "ORDER BY acquisition_ordinal ASC, manifestation_entity_id ASC;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Manifestation owner/identity list"));
        return false;
    }

    if (!BindManifestationText(
            Statement,
            1,
            RulerId.ToString()) ||
        !BindManifestationText(
            Statement,
            2,
            IdentityId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Manifestation owner/identity list"));
        sqlite3_finalize(Statement);
        return false;
    }

    TArray<FOGEntityId> ManifestationIds;
    while (true)
    {
        const int32 Step = sqlite3_step(Statement);
        if (Step == SQLITE_DONE)
        {
            break;
        }

        if (Step != SQLITE_ROW)
        {
            OutError =
                LastError(TEXT("Read Manifestation owner/identity list"));
            sqlite3_finalize(Statement);
            return false;
        }

        FGuid Guid;
        if (!FGuid::Parse(
                ManifestationColumnText(Statement, 0),
                Guid))
        {
            OutError =
                TEXT("Stored Manifestation list contains an invalid entity ID.");
            sqlite3_finalize(Statement);
            return false;
        }

        ManifestationIds.Add(FOGEntityId(Guid));
    }

    sqlite3_finalize(Statement);

    OutManifestations.Reserve(
        ManifestationIds.Num());

    for (const FOGEntityId& ManifestationId :
         ManifestationIds)
    {
        bool bFound = false;
        FOGCharacterManifestationRecord Manifestation;
        if (!TryReadCharacterManifestation(
                ManifestationId,
                bFound,
                Manifestation,
                OutError))
        {
            OutManifestations.Reset();
            return false;
        }

        if (!bFound)
        {
            OutError =
                TEXT("Manifestation list referenced a missing persistence row.");
            OutManifestations.Reset();
            return false;
        }

        OutManifestations.Add(MoveTemp(Manifestation));
    }

    return true;
}

bool FOGSQLiteWorldStore::ValidateOwnedVersionIdentity(const FOGContentId& Version,
    const FOGContentId& Identity,FString& Error) const
{
    Error.Reset();
    if (!Database || !Version.IsValid() || !Identity.IsValid())
    { Error=TEXT("Owned Version validation requires exact canonical content IDs."); return false; }
    // Only current playable ownership is evidence. Missing or retired Versions
    // establish no release or migration policy for authored optional variants.
    sqlite3_stmt* Statement=nullptr;
    const char* Sql =
        "SELECT 1 FROM character_manifestations "
        "WHERE active_version_content_id=?1 AND identity_content_id<>?2 "
        "AND lower(lifecycle_state) IN ('active','grand') LIMIT 1;";
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare canonical owned Version identity validation")); return false; }
    const bool bBound=BindManifestationText(Statement,1,Version.ToString()) &&
        BindManifestationText(Statement,2,Identity.ToString());
    const int32 Result=bBound?sqlite3_step(Statement):SQLITE_ERROR;
    if (Result==SQLITE_ROW)
        Error=TEXT("Native definition would rebind a currently owned Version to a different Identity.");
    else if (Result!=SQLITE_DONE)
        Error=LastError(TEXT("Validate canonical owned Version identity"));
    sqlite3_finalize(Statement);
    return Result==SQLITE_DONE;
}

bool FOGSQLiteWorldStore::ListCharacterManifestationsByOwner(
    const FOGEntityId& RulerId,
    TArray<FOGCharacterManifestationRecord>& OutManifestations,
    FString& OutError) const
{
    OutManifestations.Reset();
    OutError.Reset();

    if (!RulerId.IsValid())
    {
        OutError =
            TEXT("Manifestation owner list requires a valid Ruler ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT manifestation_entity_id "
        "FROM character_manifestations "
        "WHERE owning_ruler_entity_id = ? "
        "ORDER BY identity_content_id ASC, acquisition_ordinal ASC, manifestation_entity_id ASC;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Manifestation owner list"));
        return false;
    }

    if (!BindManifestationText(
            Statement,
            1,
            RulerId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Manifestation owner list"));
        sqlite3_finalize(Statement);
        return false;
    }

    TArray<FOGEntityId> ManifestationIds;
    while (true)
    {
        const int32 Step = sqlite3_step(Statement);
        if (Step == SQLITE_DONE)
        {
            break;
        }

        if (Step != SQLITE_ROW)
        {
            OutError =
                LastError(TEXT("Read Manifestation owner list"));
            sqlite3_finalize(Statement);
            return false;
        }

        FGuid Guid;
        if (!FGuid::Parse(
                ManifestationColumnText(Statement, 0),
                Guid))
        {
            OutError =
                TEXT("Stored Manifestation list contains an invalid entity ID.");
            sqlite3_finalize(Statement);
            return false;
        }

        ManifestationIds.Add(FOGEntityId(Guid));
    }

    sqlite3_finalize(Statement);

    OutManifestations.Reserve(
        ManifestationIds.Num());

    for (const FOGEntityId& ManifestationId :
         ManifestationIds)
    {
        bool bFound = false;
        FOGCharacterManifestationRecord Manifestation;
        if (!TryReadCharacterManifestation(
                ManifestationId,
                bFound,
                Manifestation,
                OutError))
        {
            OutManifestations.Reset();
            return false;
        }

        if (!bFound)
        {
            OutError =
                TEXT("Manifestation owner list referenced a missing persistence row.");
            OutManifestations.Reset();
            return false;
        }

        OutManifestations.Add(MoveTemp(Manifestation));
    }

    return true;
}

bool FOGSQLiteWorldStore::SetManifestationAnchor(
    const FOGEntityId& ManifestationId,
    const FOGEntityId& TerritoryId,
    int64 WorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!ManifestationId.IsValid() ||
        !TerritoryId.IsValid() ||
        WorldTick < 0)
    {
        OutError =
            TEXT("Manifestation anchoring requires valid Manifestation/Territory IDs and a non-negative tick.");
        return false;
    }

    bool bManifestationFound = false;
    FOGCharacterManifestationRecord Existing;
    if (!TryReadCharacterManifestation(
            ManifestationId,
            bManifestationFound,
            Existing,
            OutError))
    {
        return false;
    }

    if (!bManifestationFound)
    {
        OutError =
            TEXT("Cannot anchor an unknown Manifestation.");
        return false;
    }

    if (!Existing.IsLiveLifecycle() || WorldTick < Existing.AcquisitionWorldTick)
    {
        OutError = TEXT("World Mode anchor requires an already-acquired live Manifestation.");
        return false;
    }

    bool bTerritoryFound = false;
    FOGTerritoryRecord Territory;
    if (!TryReadTerritory(
            TerritoryId,
            bTerritoryFound,
            Territory,
            OutError))
    {
        return false;
    }

    if (!bTerritoryFound)
    {
        OutError =
            TEXT("Cannot anchor a Manifestation to an unknown Territory.");
        return false;
    }

    if (Existing.WorldModeAnchorTerritoryId.IsValid())
    {
        if (Existing.WorldModeAnchorTerritoryId ==
                TerritoryId &&
            Existing.WorldModeAnchorTick ==
                WorldTick)
        {
            return true;
        }

        OutError =
            TEXT("Manifestation first World Mode anchor is immutable once established.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "UPDATE character_manifestations "
        "SET world_mode_anchor_territory_id = ?1, "
        "world_mode_anchor_tick = ?2 "
        "WHERE manifestation_entity_id = ?3 "
        "AND world_mode_anchor_territory_id IS NULL "
        "AND lower(lifecycle_state) IN ('active', 'grand') "
        "AND typeof(acquisition_world_tick) = 'integer' "
        "AND acquisition_world_tick >= 0 AND acquisition_world_tick <= ?2 "
        "AND EXISTS (SELECT 1 FROM territory_claims c WHERE c.territory_entity_id = ?1 "
        "AND c.ruler_entity_id = character_manifestations.owning_ruler_entity_id "
        "AND lower(c.control_state) IN ('controlled', 'effective') "
        "AND typeof(c.claim_start_world_tick) = 'integer' AND c.claim_start_world_tick BETWEEN 0 AND ?2 "
        "AND typeof(c.updated_world_tick) = 'integer' AND c.updated_world_tick BETWEEN 0 AND ?2 "
        "AND (c.effective_control_start_world_tick IS NULL OR "
        "(typeof(c.effective_control_start_world_tick) = 'integer' AND c.effective_control_start_world_tick BETWEEN 0 AND ?2)));";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Manifestation anchor update"));
        return false;
    }

    const bool bBound =
        BindManifestationText(
            Statement,
            1,
            TerritoryId.ToString()) &&
        sqlite3_bind_int64(
            Statement,
            2,
            WorldTick) == SQLITE_OK &&
        BindManifestationText(
            Statement,
            3,
            ManifestationId.ToString());

    const bool bStepped =
        bBound &&
        sqlite3_step(Statement) == SQLITE_DONE;
    const int32 Changed =
        bStepped
            ? sqlite3_changes(Database)
            : 0;

    if (!bStepped)
    {
        OutError =
            LastError(TEXT("Update Manifestation anchor"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);

    if (Changed != 1)
    {
        OutError =
            TEXT("First World Mode anchor requires its owning Ruler's effective claim at that tick.");
        return false;
    }

    return true;
}

bool FOGSQLiteWorldStore::SetManifestationLifecycle(
    const FOGEntityId& ManifestationId,
    FName LifecycleState,
    FString& OutError)
{
    OutError.Reset();

    if (!ManifestationId.IsValid() ||
        LifecycleState.IsNone())
    {
        OutError =
            TEXT("Manifestation lifecycle update requires a valid ID and non-empty state.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "UPDATE character_manifestations "
        "SET lifecycle_state = ?1 "
        "WHERE manifestation_entity_id = ?2 "
        "AND (lower(lifecycle_state) <> 'converged' OR lower(?1) = 'converged') "
        "AND (lower(?1) <> 'converged' OR lower(lifecycle_state) = 'converged' OR EXISTS "
        "(SELECT 1 FROM character_convergence_sources s "
        "WHERE s.source_manifestation_entity_id = ?2));";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Manifestation lifecycle update"));
        return false;
    }

    const bool bBound =
        BindManifestationText(
            Statement,
            1,
            LifecycleState.ToString()) &&
        BindManifestationText(
            Statement,
            2,
            ManifestationId.ToString());

    const bool bStepped =
        bBound &&
        sqlite3_step(Statement) == SQLITE_DONE;
    const int32 Changed =
        bStepped
            ? sqlite3_changes(Database)
            : 0;

    if (!bStepped)
    {
        OutError =
            LastError(TEXT("Update Manifestation lifecycle"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);

    if (Changed != 1)
    {
        OutError =
            TEXT("Cannot update lifecycle for an unknown Manifestation or revive a converged source.");
        return false;
    }

    return true;
}

bool FOGSQLiteWorldStore::MigrateLegacyDuplicateManifestations0007(
    FString& OutError)
{
    OutError.Reset();

    // Only the 0007 transform, after its DDL and before recording its ledger
    // entry, may reconstruct acquisition evidence for historical rows.
    const int32 SchemaVersion = GetSchemaVersion(OutError);
    if (SchemaVersion == INDEX_NONE) return false;
    if (SchemaVersion != 6 || !bTransactionActive)
    {
        OutError = TEXT("Legacy Manifestation acquisition reconstruction requires the migration 0007 transaction.");
        return false;
    }

    TArray<FLegacyManifestationMigrationRow> LegacyRows;

    sqlite3_stmt* LegacyStatement = nullptr;
    const char* LegacySql =
        "SELECT cm.manifestation_entity_id, cm.owning_ruler_entity_id, "
        "cm.identity_content_id, cm.active_version_content_id, cm.level, "
        "cm.current_rarity, cm.progression_state_json, "
        "cm.duplicate_acquisition_count, e.created_world_tick "
        "FROM character_manifestations cm "
        "LEFT JOIN entities e ON e.id = cm.manifestation_entity_id "
        "ORDER BY cm.owning_ruler_entity_id ASC, "
        "cm.identity_content_id ASC, cm.manifestation_entity_id ASC;";

    if (sqlite3_prepare_v2(
            Database,
            LegacySql,
            -1,
            &LegacyStatement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare migration 0007 legacy Manifestation scan"));
        return false;
    }

    while (true)
    {
        const int32 Step =
            sqlite3_step(LegacyStatement);
        if (Step == SQLITE_DONE)
        {
            break;
        }

        if (Step != SQLITE_ROW)
        {
            OutError =
                LastError(TEXT("Read migration 0007 legacy Manifestation"));
            sqlite3_finalize(LegacyStatement);
            return false;
        }

        FLegacyManifestationMigrationRow Row;

        FGuid ManifestationGuid;
        FGuid OwnerGuid;
        if (!FGuid::Parse(
                ManifestationColumnText(
                    LegacyStatement,
                    0),
                ManifestationGuid) ||
            !FGuid::Parse(
                ManifestationColumnText(
                    LegacyStatement,
                    1),
                OwnerGuid))
        {
            OutError =
                TEXT("Migration 0007 found invalid legacy Manifestation/owner IDs.");
            sqlite3_finalize(LegacyStatement);
            return false;
        }

        Row.Manifestation.ManifestationId =
            FOGEntityId(ManifestationGuid);
        Row.Manifestation.OwningRulerId =
            FOGEntityId(OwnerGuid);
        Row.Manifestation.IdentityId =
            FOGContentId(
                ManifestationColumnText(
                    LegacyStatement,
                    2));
        Row.Manifestation.ActiveVersionId =
            FOGContentId(
                ManifestationColumnText(
                    LegacyStatement,
                    3));
        if (!OGSQLiteExactInteger::InRange(LegacyStatement, 4, 1, MAX_int32) ||
            !OGSQLiteExactInteger::InRange(LegacyStatement, 7, 0, MAX_int32) ||
            (sqlite3_column_type(LegacyStatement, 8) != SQLITE_NULL &&
                !OGSQLiteExactInteger::InRange(LegacyStatement, 8, 0, MAX_int64)))
        {
            OutError = TEXT("Migration 0007 cannot preserve an inexact legacy Level, duplicate count or creation tick.");
            sqlite3_finalize(LegacyStatement);
            return false;
        }
        Row.Manifestation.Level =
            sqlite3_column_int(
                LegacyStatement,
                4);
        Row.Manifestation.CurrentRarity =
            FName(*ManifestationColumnText(
                LegacyStatement,
                5));
        Row.Manifestation.ProgressionStateJson =
            ManifestationColumnText(
                LegacyStatement,
                6);
        Row.Manifestation.AcquisitionOrdinal = 0;
        Row.Manifestation.LifecycleState =
            FName(TEXT("active"));
        Row.DuplicateCount =
            sqlite3_column_int(
                LegacyStatement,
                7);
        Row.CreatedWorldTick =
            sqlite3_column_type(
                LegacyStatement,
                8) == SQLITE_NULL
                ? 0
                : sqlite3_column_int64(
                    LegacyStatement,
                    8);

        LegacyRows.Add(MoveTemp(Row));
    }

    sqlite3_finalize(LegacyStatement);

    TMap<FString, int64> NextOrdinalByOwnerIdentity;

    for (FLegacyManifestationMigrationRow& Row :
         LegacyRows)
    {
        const FString GroupKey = FString::Printf(
            TEXT("%s|%s"),
            *Row.Manifestation.OwningRulerId.ToString(),
            *Row.Manifestation.IdentityId.ToString());
        int64& NextOrdinal =
            NextOrdinalByOwnerIdentity.FindOrAdd(GroupKey);
        const int64 BaseAcquisitionOrdinal =
            NextOrdinal;
        Row.Manifestation.AcquisitionOrdinal =
            BaseAcquisitionOrdinal;
        if (Row.DuplicateCount<0 || NextOrdinal>MAX_int64-static_cast<int64>(Row.DuplicateCount)-1)
        { OutError=TEXT("Legacy Manifestation acquisition ordinal is invalid or exhausted."); return false; }
        NextOrdinal += static_cast<int64>(Row.DuplicateCount)+1;

        TArray<FLegacyGachaEvent> Events;

        sqlite3_stmt* EventStatement = nullptr;
        const char* EventSql =
            "SELECT event_id, world_tick, payload_json, related_entities_json "
            "FROM world_events "
            "WHERE event_type = 'gacha_pull' "
            "AND primary_entity_id = ? "
            "ORDER BY world_tick ASC, event_id ASC;";

        if (sqlite3_prepare_v2(
                Database,
                EventSql,
                -1,
                &EventStatement,
                nullptr) != SQLITE_OK)
        {
            OutError =
                LastError(TEXT("Prepare migration 0007 gacha event scan"));
            return false;
        }

        if (!BindManifestationText(
                EventStatement,
                1,
                Row.Manifestation.OwningRulerId.ToString()))
        {
            OutError =
                LastError(TEXT("Bind migration 0007 gacha event owner"));
            sqlite3_finalize(EventStatement);
            return false;
        }

        while (true)
        {
            const int32 Step =
                sqlite3_step(EventStatement);
            if (Step == SQLITE_DONE)
            {
                break;
            }

            if (Step != SQLITE_ROW)
            {
                OutError =
                    LastError(TEXT("Read migration 0007 gacha event"));
                sqlite3_finalize(EventStatement);
                return false;
            }

            const FString RelatedJson =
                ManifestationColumnText(
                    EventStatement,
                    3);
            if (!RelatedJson.Contains(
                    Row.Manifestation.ManifestationId.ToString(),
                    ESearchCase::CaseSensitive))
            {
                continue;
            }

            FOGContentId EventIdentityId;
            FOGContentId EventVersionId;
            FName EventRarity = NAME_None;
            if (!ParseGachaPayload(
                    ManifestationColumnText(
                        EventStatement,
                        2),
                    EventIdentityId,
                    EventVersionId,
                    EventRarity) ||
                EventIdentityId !=
                    Row.Manifestation.IdentityId)
            {
                continue;
            }

            FGuid EventGuid;
            if (!FGuid::Parse(
                    ManifestationColumnText(
                        EventStatement,
                        0),
                    EventGuid))
            {
                OutError =
                    TEXT("Migration 0007 found an invalid historical gacha event ID.");
                sqlite3_finalize(EventStatement);
                return false;
            }

            FLegacyGachaEvent Event;
            Event.EventId =
                FOGEntityId(EventGuid);
            Event.WorldTick =
                sqlite3_column_int64(
                    EventStatement,
                    1);
            Event.VersionId =
                EventVersionId;
            Event.Rarity =
                EventRarity;
            Events.Add(MoveTemp(Event));
        }

        sqlite3_finalize(EventStatement);

        if (!Events.IsEmpty())
        {
            Row.Manifestation.AcquisitionWorldTick =
                Events[0].WorldTick;
            Row.Manifestation.OriginPullEventId =
                Events[0].EventId;
        }
        else
        {
            Row.Manifestation.AcquisitionWorldTick =
                Row.CreatedWorldTick;
        }

        if (!UpsertCharacterManifestationRow(
                Row.Manifestation,
                Row.CreatedWorldTick,
                true,
                OutError))
        {
            return false;
        }

        TArray<FOGEntityId> ReconstructedIds;
        int32 MissingHistoricalEvents = 0;

        for (int64 LocalRepeatOrdinal = 1;
             LocalRepeatOrdinal <= Row.DuplicateCount;
             ++LocalRepeatOrdinal)
        {
            const int64 AcquisitionOrdinal =
                BaseAcquisitionOrdinal +
                LocalRepeatOrdinal;

            FOGCharacterManifestationRecord Copy;
            Copy.ManifestationId =
                StableMigrationEntityId(
                    Row.Manifestation.ManifestationId,
                    FString::Printf(
                        TEXT("manifestation:%lld"),
                        static_cast<long long>(AcquisitionOrdinal)));
            Copy.OwningRulerId =
                Row.Manifestation.OwningRulerId;
            Copy.IdentityId =
                Row.Manifestation.IdentityId;
            Copy.Level = 1;
            Copy.AcquisitionOrdinal =
                AcquisitionOrdinal;
            Copy.LifecycleState =
                FName(TEXT("active"));
            Copy.ProgressionStateJson =
                TEXT("{}");

            if (Events.IsValidIndex(static_cast<int32>(LocalRepeatOrdinal)))
            {
                const FLegacyGachaEvent& Event =
                    Events[static_cast<int32>(LocalRepeatOrdinal)];
                Copy.ActiveVersionId =
                    Event.VersionId;
                Copy.CurrentRarity =
                    Event.Rarity;
                Copy.AcquisitionWorldTick =
                    Event.WorldTick;
                Copy.OriginPullEventId =
                    Event.EventId;
            }
            else
            {
                ++MissingHistoricalEvents;
                Copy.ActiveVersionId =
                    Row.Manifestation.ActiveVersionId;
                Copy.CurrentRarity =
                    Row.Manifestation.CurrentRarity;
                Copy.AcquisitionWorldTick =
                    Row.CreatedWorldTick;
            }

            bool bExisting = false;
            FName ExistingKind = NAME_None;
            FString ExistingState;
            int64 ExistingRevision = 0;
            if (!TryReadEntity(
                    Copy.ManifestationId,
                    bExisting,
                    ExistingKind,
                    ExistingState,
                    ExistingRevision,
                    OutError))
            {
                return false;
            }

            if (bExisting &&
                ExistingKind !=
                    FName(TEXT("character_manifestation")))
            {
                OutError =
                    TEXT("Migration 0007 deterministic Manifestation ID collided with a non-Manifestation entity.");
                return false;
            }

            if (!UpsertCharacterManifestationRow(
                    Copy,
                    Copy.AcquisitionWorldTick,
                    true,
                    OutError))
            {
                return false;
            }

            ReconstructedIds.Add(
                Copy.ManifestationId);
        }

        sqlite3_stmt* ResetStatement = nullptr;
        const char* ResetSql =
            "UPDATE character_manifestations "
            "SET duplicate_acquisition_count = 0 "
            "WHERE manifestation_entity_id = ?;";

        if (sqlite3_prepare_v2(
                Database,
                ResetSql,
                -1,
                &ResetStatement,
                nullptr) != SQLITE_OK)
        {
            OutError =
                LastError(TEXT("Prepare migration 0007 legacy counter reset"));
            return false;
        }

        const bool bResetBound =
            BindManifestationText(
                ResetStatement,
                1,
                Row.Manifestation.ManifestationId.ToString());
        const bool bResetSucceeded =
            bResetBound &&
            sqlite3_step(ResetStatement) ==
                SQLITE_DONE;

        if (!bResetSucceeded)
        {
            OutError =
                LastError(TEXT("Reset migration 0007 legacy duplicate counter"));
            sqlite3_finalize(ResetStatement);
            return false;
        }

        sqlite3_finalize(ResetStatement);

        if (MissingHistoricalEvents > 0)
        {
            FOGWorldEvent AuditEvent;
            AuditEvent.EventId =
                StableMigrationEntityId(
                    Row.Manifestation.ManifestationId,
                    TEXT("audit"));
            AuditEvent.EventType =
                FName(TEXT("migration.0007.reconstructed_manifestations"));
            AuditEvent.WorldTick =
                Row.CreatedWorldTick;
            AuditEvent.PrimaryEntity =
                Row.Manifestation.OwningRulerId;
            AuditEvent.RelatedEntities.Add(
                Row.Manifestation.ManifestationId);
            AuditEvent.RelatedEntities.Append(
                ReconstructedIds);
            AuditEvent.bChronicleEligible = false;
            AuditEvent.PayloadJson =
                FString::Printf(
                    TEXT("{\"identity\":\"%s\",\"legacy_duplicates\":%d,\"historical_events\":%d,\"reconstructed_without_event\":%d}"),
                    *Row.Manifestation.IdentityId.ToString(),
                    Row.DuplicateCount,
                    Events.Num(),
                    MissingHistoricalEvents);

            if (!AppendWorldEvent(
                    AuditEvent,
                    OutError))
            {
                return false;
            }
        }
    }

    return true;
}

bool FOGSQLiteWorldStore::ValidateManifestationMigration0007(
    FString& OutError) const
{
    OutError.Reset();

    int64 LegacyCounterRows = 0;
    if (!ReadCountQuery(
            Database,
            "SELECT COUNT(*) FROM character_manifestations "
            "WHERE typeof(duplicate_acquisition_count)<>'integer' OR duplicate_acquisition_count <> 0;",
            LegacyCounterRows,
            OutError))
    {
        return false;
    }

    if (LegacyCounterRows != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0007 left %lld invalid gameplay duplicate counters."),
            static_cast<long long>(LegacyCounterRows));
        return false;
    }

    int64 InvalidStateRows = 0;
    if (!ReadCountQuery(
            Database,
            "SELECT COUNT(*) FROM character_manifestations "
            "WHERE typeof(level)<>'integer' OR level NOT BETWEEN 1 AND 2147483647 "
            "OR typeof(acquisition_ordinal)<>'integer' OR acquisition_ordinal < 0 "
            "OR typeof(acquisition_world_tick)<>'integer' OR acquisition_world_tick<0 "
            "OR (world_mode_anchor_tick IS NOT NULL AND "
            "(typeof(world_mode_anchor_tick)<>'integer' OR world_mode_anchor_tick<0)) "
            "OR lifecycle_state IS NULL "
            "OR lifecycle_state = '';",
            InvalidStateRows,
            OutError))
    {
        return false;
    }

    if (InvalidStateRows != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0007 produced %lld Manifestations with invalid Level, acquisition or lifecycle state."),
            static_cast<long long>(InvalidStateRows));
        return false;
    }

    int64 DuplicateOrdinalGroups = 0;
    if (!ReadCountQuery(
            Database,
            "SELECT COUNT(*) FROM ("
            "SELECT owning_ruler_entity_id, identity_content_id, acquisition_ordinal "
            "FROM character_manifestations "
            "GROUP BY owning_ruler_entity_id, identity_content_id, acquisition_ordinal "
            "HAVING COUNT(*) > 1);",
            DuplicateOrdinalGroups,
            OutError))
    {
        return false;
    }

    if (DuplicateOrdinalGroups != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0007 produced %lld duplicate owner/Identity acquisition ordinals."),
            static_cast<long long>(DuplicateOrdinalGroups));
        return false;
    }

    return true;
}
