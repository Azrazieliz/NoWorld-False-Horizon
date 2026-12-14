#include "Persistence/OGSQLiteWorldStore.h"
#include "Persistence/OGSQLiteExactInteger.h"

#include "Misc/SecureHash.h"
#include "sqlite/sqlite3.h"

namespace
{
bool BindSovereigntyText(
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

FString SovereigntyColumnText(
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

FOGEntityId ParseSovereigntyEntityId(
    const FString& Value)
{
    FGuid Guid;
    return FGuid::Parse(Value, Guid)
        ? FOGEntityId(Guid)
        : FOGEntityId();
}

bool BindOptionalSovereigntyTick(
    sqlite3_stmt* Statement,
    int32 Index,
    bool bHasValue,
    int64 Value)
{
    return bHasValue
        ? sqlite3_bind_int64(
            Statement,
            Index,
            Value) == SQLITE_OK
        : sqlite3_bind_null(
            Statement,
            Index) == SQLITE_OK;
}

bool IsProjectionTickValid(bool bPresent, int64 Tick, int64 UpdatedTick)
{
    return !bPresent || (Tick >= 0 && Tick <= UpdatedTick);
}

uint32 ReadSovereigntyDigestWord(
    const uint8* Digest)
{
    return
        (static_cast<uint32>(Digest[0]) << 24) |
        (static_cast<uint32>(Digest[1]) << 16) |
        (static_cast<uint32>(Digest[2]) << 8) |
        static_cast<uint32>(Digest[3]);
}

FOGEntityId StableSovereigntyMigrationId(
    const FOGEntityId& TerritoryId,
    const FOGEntityId& RulerId)
{
    const FString Material = FString::Printf(
        TEXT("offlinegame:migration0008:claim:%s:%s"),
        *TerritoryId.ToString(),
        *RulerId.ToString());

    FTCHARToUTF8 Utf8(*Material);
    FMD5 Md5;
    Md5.Update(
        reinterpret_cast<const uint8*>(Utf8.Get()),
        Utf8.Length());

    uint8 Digest[16];
    Md5.Final(Digest);

    FGuid Guid(
        ReadSovereigntyDigestWord(Digest),
        ReadSovereigntyDigestWord(Digest + 4),
        ReadSovereigntyDigestWord(Digest + 8),
        ReadSovereigntyDigestWord(Digest + 12));

    if (!Guid.IsValid())
    {
        Guid.D = 1;
    }

    return FOGEntityId(Guid);
}

bool IsEffectiveControlState(FName State)
{
    return State == FName(TEXT("effective")) ||
        State == FName(TEXT("controlled"));
}

bool ReadValidationCount(
    sqlite3* Database,
    const char* Sql,
    int32& OutCount,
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
            TEXT("Failed to prepare sovereignty migration validation query.");
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step != SQLITE_ROW)
    {
        OutError =
            TEXT("Failed to execute sovereignty migration validation query.");
        sqlite3_finalize(Statement);
        return false;
    }

    OutCount =
        sqlite3_column_int(
            Statement,
            0);
    sqlite3_finalize(Statement);
    return true;
}

bool ReadEarliestLegacyGachaTick(
    sqlite3* Database,
    const FOGEntityId& RulerId,
    bool& bOutFound,
    int64& OutWorldTick,
    FString& OutError)
{
    bOutFound = false;
    OutWorldTick = 0;

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT MIN(world_tick) FROM world_events "
        "WHERE event_type = 'gacha_pull' AND primary_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            TEXT("Failed to prepare legacy gacha-event migration query.");
        return false;
    }

    if (!BindSovereigntyText(
            Statement,
            1,
            RulerId.ToString()))
    {
        OutError =
            TEXT("Failed to bind legacy gacha-event migration query.");
        sqlite3_finalize(Statement);
        return false;
    }

    if (sqlite3_step(Statement) != SQLITE_ROW)
    {
        OutError =
            TEXT("Failed to execute legacy gacha-event migration query.");
        sqlite3_finalize(Statement);
        return false;
    }

    if (sqlite3_column_type(
            Statement,
            0) != SQLITE_NULL)
    {
        bOutFound = true;
        OutWorldTick =
            sqlite3_column_int64(
                Statement,
                0);
    }

    sqlite3_finalize(Statement);

    if (bOutFound)
    {
        return true;
    }

    Statement = nullptr;
    const char* StateSql =
        "SELECT MIN(updated_world_tick) FROM gacha_states "
        "WHERE ruler_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            StateSql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            TEXT("Failed to prepare legacy gacha-state migration query.");
        return false;
    }

    if (!BindSovereigntyText(
            Statement,
            1,
            RulerId.ToString()))
    {
        OutError =
            TEXT("Failed to bind legacy gacha-state migration query.");
        sqlite3_finalize(Statement);
        return false;
    }

    if (sqlite3_step(Statement) != SQLITE_ROW)
    {
        OutError =
            TEXT("Failed to execute legacy gacha-state migration query.");
        sqlite3_finalize(Statement);
        return false;
    }

    if (sqlite3_column_type(
            Statement,
            0) != SQLITE_NULL)
    {
        bOutFound = true;
        OutWorldTick =
            sqlite3_column_int64(
                Statement,
                0);
    }

    sqlite3_finalize(Statement);
    return true;
}
}

bool FOGSQLiteWorldStore::UpsertLocationTerritory(
    const FOGLocationTerritoryRecord& Relation,
    FString& OutError, TOptional<int64> WorldTick)
{
    return WriteLocationTerritoryCoverage(Relation, WorldTick, 2, OutError);
}

bool FOGSQLiteWorldStore::WriteLocationTerritoryCoverage(const FOGLocationTerritoryRecord& Relation,
    TOptional<int64> WorldTick, int32 Origin, FString& OutError)
{
    OutError.Reset();

    if ((WorldTick.IsSet() && WorldTick.GetValue() < 0) ||
        !Relation.LocationId.IsValid() ||
        !Relation.TerritoryId.IsValid() ||
        Relation.RelationKind.IsNone() ||
        Relation.CoverageBps < 0 ||
        Relation.CoverageBps > 10000)
    {
        OutError =
            TEXT("Location/Territory relation is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO location_territories("
        "location_entity_id, territory_entity_id, relation_kind, coverage_bps, coverage_observed_world_tick, coverage_origin"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6 "
        "WHERE (?5 IS NULL AND EXISTS (SELECT 1 FROM location_territories current "
        "WHERE current.location_entity_id = ?1 AND current.territory_entity_id = ?2 "
        "AND current.relation_kind = ?3 AND current.coverage_bps = ?4)) "
        "OR (?5 IS NOT NULL AND EXISTS (SELECT 1 FROM entities l JOIN entities t ON t.id = ?2 "
        "WHERE l.id = ?1 "
        "AND typeof(l.created_world_tick) = 'integer' AND l.created_world_tick BETWEEN 0 AND ?5 "
        "AND typeof(t.created_world_tick) = 'integer' AND t.created_world_tick BETWEEN 0 AND ?5)) "
        "ON CONFLICT(location_entity_id, territory_entity_id) DO UPDATE SET "
        "relation_kind = excluded.relation_kind, "
        "coverage_bps = excluded.coverage_bps, "
        "coverage_observed_world_tick = CASE "
        "WHEN location_territories.coverage_observed_world_tick IS NULL "
        "OR (?5 IS NOT NULL AND ?6 = 2 AND location_territories.coverage_origin <> 2) "
        "THEN excluded.coverage_observed_world_tick "
        "WHEN location_territories.relation_kind = excluded.relation_kind "
        "AND location_territories.coverage_bps = excluded.coverage_bps "
        "THEN location_territories.coverage_observed_world_tick ELSE excluded.coverage_observed_world_tick END, "
        "coverage_legacy_precedes_history = CASE "
        "WHEN location_territories.coverage_observed_world_tick IS NULL "
        "AND excluded.coverage_observed_world_tick IS NOT NULL "
        "THEN 1 ELSE location_territories.coverage_legacy_precedes_history END, "
        "coverage_origin = CASE WHEN ?5 IS NOT NULL AND ?6 = 2 THEN 2 ELSE location_territories.coverage_origin END "
        "WHERE (?6 = 2 OR location_territories.coverage_origin = 1) "
        "AND ((location_territories.relation_kind = excluded.relation_kind "
        "AND (?5 IS NULL OR ?6 = location_territories.coverage_origin) "
        "AND location_territories.coverage_bps = excluded.coverage_bps) "
        "OR (excluded.coverage_observed_world_tick IS NOT NULL AND "
        "(location_territories.coverage_observed_world_tick IS NULL OR "
        "excluded.coverage_observed_world_tick >= location_territories.coverage_observed_world_tick)));";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Location/Territory upsert"));
        return false;
    }

    const bool bBound =
        BindSovereigntyText(
            Statement,
            1,
            Relation.LocationId.ToString()) &&
        BindSovereigntyText(
            Statement,
            2,
            Relation.TerritoryId.ToString()) &&
        BindSovereigntyText(
            Statement,
            3,
            Relation.RelationKind.ToString()) &&
        sqlite3_bind_int(
            Statement,
            4,
            Relation.CoverageBps) == SQLITE_OK &&
        BindOptionalSovereigntyTick(Statement, 5, WorldTick.IsSet(), WorldTick.Get(0)) &&
        sqlite3_bind_int(Statement, 6, Origin) == SQLITE_OK;

    const bool bSucceeded =
        bBound &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError =
            LastError(TEXT("Upsert Location/Territory relation"));
    }

    const bool bAccepted = bSucceeded && sqlite3_changes(Database) == 1;
    if (bSucceeded && !bAccepted)
        OutError = TEXT("Location/Territory coverage requires a current known tick for a real change.");
    sqlite3_finalize(Statement);
    return bAccepted;
}

bool FOGSQLiteWorldStore::HasRecordedLocationCoverage(const FOGEntityId& Location,bool& Any,FString& Error) const
{
    Any=false; Error.Reset();
    if (!Database || !Location.IsValid())
    { Error=TEXT("A geographic history lookup requires the exact site."); return false; }
    sqlite3_stmt* Statement=nullptr;
    const char* Sql=
        "SELECT EXISTS(SELECT 1 FROM location_territories WHERE location_entity_id=?1) OR "
        "EXISTS(SELECT 1 FROM location_territory_coverage_history WHERE location_entity_id=?1);";
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare first geographic admission")); return false; }
    const bool Read=BindSovereigntyText(Statement,1,Location.ToString()) && sqlite3_step(Statement)==SQLITE_ROW &&
        OGSQLiteExactInteger::InRange(Statement,0,0,1);
    if (Read) Any=sqlite3_column_int(Statement,0)!=0;
    const bool Valid=Read && sqlite3_step(Statement)==SQLITE_DONE;
    sqlite3_finalize(Statement);
    if (!Valid) Error=TEXT("First geographic admission cannot prove the site's coverage history.");
    return Valid;
}

bool FOGSQLiteWorldStore::ReadLocationTerritoryCoverage(const FOGEntityId& Location,const FOGEntityId& Territory,
    int64 Tick,bool& bFound,int32& Coverage,FString& Error) const
{
    bFound=false; Coverage=0; Error.Reset();
    if (!Location.IsValid() || !Territory.IsValid() || Tick<0)
    { Error=TEXT("Geographic coverage needs exact canonical identities and time."); return false; }
    // Query the same versioned coverage used by claim settlement. No new
    // ownership or independent territorial table is introduced.
    sqlite3_stmt* Statement=nullptr;
    const char* Sql=
        "SELECT lt.coverage_observed_world_tick,lt.coverage_legacy_precedes_history,lt.coverage_bps,"
        "(SELECT h.coverage_bps FROM location_territory_coverage_history h "
        "WHERE h.location_entity_id=lt.location_entity_id AND h.territory_entity_id=lt.territory_entity_id "
        "AND h.effective_world_tick<=?3 ORDER BY h.effective_world_tick DESC LIMIT 1) "
        "FROM location_territories lt WHERE lt.location_entity_id=?1 AND lt.territory_entity_id=?2;";
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Read historical geographic coverage")); return false; }
    const bool Bound=BindSovereigntyText(Statement,1,Location.ToString()) &&
        BindSovereigntyText(Statement,2,Territory.ToString()) && sqlite3_bind_int64(Statement,3,Tick)==SQLITE_OK;
    const int32 Result=Bound?sqlite3_step(Statement):SQLITE_ERROR;
    bool Valid=Result==SQLITE_DONE;
    if (Result==SQLITE_ROW)
    {
        // A known pair without a prior dated membership is absent at this
        // tick, unless an undated legacy relation makes that past ambiguous.
        bFound=true;
        const bool Undated=sqlite3_column_type(Statement,0)==SQLITE_NULL;
        const bool Historical=sqlite3_column_type(Statement,3)!=SQLITE_NULL;
        Valid=(Undated || OGSQLiteExactInteger::InRange(Statement,0,0,MAX_int64)) &&
            OGSQLiteExactInteger::InRange(Statement,1,0,1) &&
            OGSQLiteExactInteger::InRange(Statement,2,0,10000) &&
            (!Historical || OGSQLiteExactInteger::InRange(Statement,3,0,10000));
        if (Valid && Historical) Coverage=sqlite3_column_int(Statement,3);
        else if (Valid && Undated) Coverage=sqlite3_column_int(Statement,2);
        else if (Valid && sqlite3_column_int(Statement,1)==1) Valid=false;
        else if (Valid && sqlite3_column_int64(Statement,0)<=Tick) Valid=false; // missing expected history
    }
    sqlite3_finalize(Statement);
    if (!Valid) Error=TEXT("Geographic coverage is malformed or cannot prove the requested World tick.");
    return Valid;
}

bool FOGSQLiteWorldStore::ReadLocationTerritoryCoverageOrigin(const FOGLocationTerritoryRecord& Relation,
    bool& bFound, int32& Origin, TOptional<int64>& WorldTick, FString& OutError) const
{
    bFound = false;
    Origin = 0;
    WorldTick.Reset();
    sqlite3_stmt* Statement = nullptr;
    if (sqlite3_prepare_v2(Database, "SELECT coverage_origin,coverage_observed_world_tick "
        "FROM location_territories WHERE location_entity_id=? AND territory_entity_id=?;",
        -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Read Location/Territory coverage origin"));
        return false;
    }
    const bool bBound = BindSovereigntyText(Statement, 1, Relation.LocationId.ToString()) &&
        BindSovereigntyText(Statement, 2, Relation.TerritoryId.ToString());
    const int32 Result = bBound ? sqlite3_step(Statement) : SQLITE_ERROR;
    if (Result == SQLITE_ROW && OGSQLiteExactInteger::InRange(Statement, 0, 0, 2) &&
        (sqlite3_column_type(Statement, 1) == SQLITE_NULL || OGSQLiteExactInteger::InRange(Statement, 1, 0, MAX_int64)))
    {
        Origin = sqlite3_column_int(Statement, 0);
        if (sqlite3_column_type(Statement, 1) != SQLITE_NULL)
            WorldTick = sqlite3_column_int64(Statement, 1);
        bFound = true;
    }
    sqlite3_finalize(Statement);
    if (Result == SQLITE_DONE || bFound) return true;
    OutError = TEXT("Location/Territory coverage origin or observation is not readable.");
    return false;
}

bool FOGSQLiteWorldStore::ValidateLocationTerritoryCoverage0020(FString& OutError) const
{
    const char* Sql =
        "SELECT (SELECT COUNT(*) FROM sqlite_master WHERE type='trigger' AND name IN "
        "('record_location_territory_coverage_insert','record_location_territory_coverage_update'))=2 "
        "AND NOT EXISTS (SELECT 1 FROM location_territories lt "
        "WHERE (lt.coverage_observed_world_tick IS NULL AND lt.coverage_legacy_precedes_history<>0) "
        "OR (lt.coverage_observed_world_tick IS NOT NULL AND NOT EXISTS ("
        "SELECT 1 FROM location_territory_coverage_history h "
        "WHERE h.location_entity_id=lt.location_entity_id AND h.territory_entity_id=lt.territory_entity_id "
        "AND h.effective_world_tick=lt.coverage_observed_world_tick AND h.relation_kind=lt.relation_kind "
        "AND h.coverage_bps=lt.coverage_bps))) "
        "AND NOT EXISTS (SELECT 1 FROM location_territory_coverage_history h JOIN location_territories lt "
        "ON lt.location_entity_id=h.location_entity_id AND lt.territory_entity_id=h.territory_entity_id "
        "WHERE lt.coverage_observed_world_tick IS NULL OR h.effective_world_tick>lt.coverage_observed_world_tick);";
    sqlite3_stmt* Statement = nullptr;
    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Validate Location/Territory coverage history"));
        return false;
    }
    const bool bValid = sqlite3_step(Statement) == SQLITE_ROW && sqlite3_column_int(Statement, 0) == 1;
    sqlite3_finalize(Statement);
    if (!bValid) OutError = TEXT("Location/Territory coverage history does not match the retained latest state.");
    return bValid;
}

bool FOGSQLiteWorldStore::UpsertTerritoryClaim(
    const FOGTerritoryClaimRecord& Claim,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!Claim.ClaimId.IsValid() ||
        !Claim.TerritoryId.IsValid() ||
        !Claim.RulerId.IsValid() ||
        Claim.ClaimKind.IsNone() ||
        Claim.ControlState.IsNone() ||
        Claim.ControlStrengthBps < 0 ||
        Claim.ControlStrengthBps > 10000 ||
        CreatedWorldTick < 0 || Claim.ClaimStartWorldTick < CreatedWorldTick ||
        Claim.UpdatedWorldTick < Claim.ClaimStartWorldTick ||
        (Claim.bHasEffectiveControlStart &&
         (Claim.EffectiveControlStartWorldTick < Claim.ClaimStartWorldTick ||
          Claim.EffectiveControlStartWorldTick > Claim.UpdatedWorldTick)) ||
        (Claim.bHasDisplacedWorldTick &&
         (Claim.DisplacedWorldTick < Claim.ClaimStartWorldTick || Claim.DisplacedWorldTick > Claim.UpdatedWorldTick ||
          (Claim.bHasEffectiveControlStart && Claim.DisplacedWorldTick < Claim.EffectiveControlStartWorldTick))) ||
        (Claim.bHasReclaimDeadline &&
         (!Claim.bHasDisplacedWorldTick ||
          Claim.ReclaimDeadlineWorldTick <
              Claim.DisplacedWorldTick)))
    {
        OutError =
            TEXT("Territory claim record is invalid.");
        return false;
    }

    if (!BeginTransaction(OutError))
    {
        return false;
    }

    auto Fail =
        [this, &OutError](
            const FString& Error)
        {
            OutError = Error;
            FString RollbackError;
            RollbackTransaction(RollbackError);
            return false;
        };

    FString Error;
    bool bEntityFound = false;
    FName ExistingKind;
    FString ExistingState;
    int64 Revision = 0;
    if (!TryReadEntity(Claim.ClaimId, bEntityFound, ExistingKind, ExistingState, Revision, Error))
    {
        return Fail(Error);
    }
    if (bEntityFound && ExistingKind != FName(TEXT("territory_claim")))
    {
        return Fail(TEXT("Territory claim cannot reuse an entity ID of another kind."));
    }
    if (!UpsertEntity(
            Claim.ClaimId,
            TEXT("territory_claim"),
            CreatedWorldTick,
            TEXT("{}"),
            Error))
    {
        return Fail(Error);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO territory_claims("
        "claim_entity_id, territory_entity_id, ruler_entity_id, claim_kind, "
        "control_state, control_strength_bps, claim_start_world_tick, "
        "effective_control_start_world_tick, displaced_world_tick, "
        "reclaim_deadline_world_tick, updated_world_tick, state_json"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12 "
        "WHERE EXISTS (SELECT 1 FROM entities ruler JOIN territories t ON t.territory_entity_id = ?2 "
        "JOIN entities territory ON territory.id = t.territory_entity_id WHERE ruler.id = ?3 "
        "AND typeof(ruler.created_world_tick) = 'integer' AND ruler.created_world_tick BETWEEN 0 AND ?7 "
        "AND typeof(territory.created_world_tick) = 'integer' AND territory.created_world_tick BETWEEN 0 AND ?7) "
        "ON CONFLICT(claim_entity_id) DO UPDATE SET "
        "claim_kind = excluded.claim_kind, "
        "control_state = excluded.control_state, "
        "control_strength_bps = excluded.control_strength_bps, "
        "effective_control_start_world_tick = excluded.effective_control_start_world_tick, "
        "displaced_world_tick = excluded.displaced_world_tick, "
        "reclaim_deadline_world_tick = excluded.reclaim_deadline_world_tick, "
        "updated_world_tick = excluded.updated_world_tick, "
        "state_json = excluded.state_json "
        "WHERE territory_claims.territory_entity_id = excluded.territory_entity_id "
        "AND territory_claims.ruler_entity_id = excluded.ruler_entity_id "
        "AND territory_claims.claim_start_world_tick = excluded.claim_start_world_tick "
        "AND territory_claims.updated_world_tick <= excluded.updated_world_tick "
        "AND (lower(territory_claims.control_state) <> 'lost' "
        "OR lower(excluded.control_state) NOT IN ('controlled', 'effective') "
        "OR excluded.effective_control_start_world_tick >= territory_claims.updated_world_tick);";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(TEXT("Prepare Territory claim upsert")));
    }

    const bool bBound =
        BindSovereigntyText(
            Statement,
            1,
            Claim.ClaimId.ToString()) &&
        BindSovereigntyText(
            Statement,
            2,
            Claim.TerritoryId.ToString()) &&
        BindSovereigntyText(
            Statement,
            3,
            Claim.RulerId.ToString()) &&
        BindSovereigntyText(
            Statement,
            4,
            Claim.ClaimKind.ToString()) &&
        BindSovereigntyText(
            Statement,
            5,
            Claim.ControlState.ToString()) &&
        sqlite3_bind_int(
            Statement,
            6,
            Claim.ControlStrengthBps) == SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            7,
            Claim.ClaimStartWorldTick) == SQLITE_OK &&
        BindOptionalSovereigntyTick(
            Statement,
            8,
            Claim.bHasEffectiveControlStart,
            Claim.EffectiveControlStartWorldTick) &&
        BindOptionalSovereigntyTick(
            Statement,
            9,
            Claim.bHasDisplacedWorldTick,
            Claim.DisplacedWorldTick) &&
        BindOptionalSovereigntyTick(
            Statement,
            10,
            Claim.bHasReclaimDeadline,
            Claim.ReclaimDeadlineWorldTick) &&
        sqlite3_bind_int64(
            Statement,
            11,
            Claim.UpdatedWorldTick) == SQLITE_OK &&
        BindSovereigntyText(
            Statement,
            12,
            Claim.StateJson.IsEmpty()
                ? TEXT("{}")
                : Claim.StateJson);

    const bool bExecuted = bBound && sqlite3_step(Statement) == SQLITE_DONE;
    const bool bSucceeded = bExecuted && sqlite3_changes(Database) == 1;
    FString SqlError;
    if (!bSucceeded)
    {
        SqlError = bExecuted
            ? TEXT("Territory claim conflicts with its existing identity or chronology.")
            : LastError(TEXT("Upsert Territory claim"));
    }
    sqlite3_finalize(Statement);

    if (!bSucceeded)
    {
        return Fail(SqlError);
    }

    if (!CommitTransaction(OutError))
    {
        FString RollbackError;
        RollbackTransaction(RollbackError);
        return false;
    }

    return true;
}

bool FOGSQLiteWorldStore::TryReadTerritoryClaim(
    const FOGEntityId& ClaimId,
    bool& bOutFound,
    FOGTerritoryClaimRecord& OutClaim,
    FString& OutError) const
{
    bOutFound = false;
    OutClaim = FOGTerritoryClaimRecord();
    OutError.Reset();

    if (!ClaimId.IsValid())
    {
        OutError =
            TEXT("Territory claim ID is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT territory_entity_id, ruler_entity_id, claim_kind, control_state, "
        "control_strength_bps, claim_start_world_tick, "
        "effective_control_start_world_tick, displaced_world_tick, "
        "reclaim_deadline_world_tick, updated_world_tick, state_json "
        "FROM territory_claims WHERE claim_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Territory claim read"));
        return false;
    }

    if (!BindSovereigntyText(
            Statement,
            1,
            ClaimId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Territory claim read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);

    if (Step == SQLITE_ROW)
    {
        const FOGEntityId TerritoryId =
            ParseSovereigntyEntityId(
                SovereigntyColumnText(
                    Statement,
                    0));
        const FOGEntityId RulerId =
            ParseSovereigntyEntityId(
                SovereigntyColumnText(
                    Statement,
                    1));

        if (!TerritoryId.IsValid() ||
            !RulerId.IsValid())
        {
            OutError =
                TEXT("Stored Territory claim contains invalid entity IDs.");
            sqlite3_finalize(Statement);
            return false;
        }

        using OGSQLiteExactInteger::InRange;
        const int64 Start = sqlite3_column_int64(Statement, 5);
        const int64 Updated = sqlite3_column_int64(Statement, 9);
        const bool bEffective = sqlite3_column_type(Statement, 6) != SQLITE_NULL;
        const bool bDisplaced = sqlite3_column_type(Statement, 7) != SQLITE_NULL;
        const bool bDeadline = sqlite3_column_type(Statement, 8) != SQLITE_NULL;
        if (!InRange(Statement, 4, 0, 10000) || !InRange(Statement, 5, 0, MAX_int64) ||
            !InRange(Statement, 9, Start, MAX_int64) ||
            (bEffective && !InRange(Statement, 6, Start, Updated)) ||
            (bDisplaced && !InRange(Statement, 7,
                bEffective ? sqlite3_column_int64(Statement, 6) : Start, Updated)) ||
            (bDeadline && (!bDisplaced || !InRange(Statement, 8, sqlite3_column_int64(Statement, 7), MAX_int64))))
        {
            OutError = TEXT("Stored Territory claim dates or control strength contradict the canonical timeline.");
            sqlite3_finalize(Statement);
            return false;
        }

        bOutFound = true;
        OutClaim.ClaimId = ClaimId;
        OutClaim.TerritoryId = TerritoryId;
        OutClaim.RulerId = RulerId;
        OutClaim.ClaimKind =
            FName(*SovereigntyColumnText(
                Statement,
                2));
        OutClaim.ControlState =
            FName(*SovereigntyColumnText(
                Statement,
                3));
        OutClaim.ControlStrengthBps =
            sqlite3_column_int(
                Statement,
                4);
        OutClaim.ClaimStartWorldTick =
            sqlite3_column_int64(
                Statement,
                5);

        if (sqlite3_column_type(
                Statement,
                6) != SQLITE_NULL)
        {
            OutClaim.bHasEffectiveControlStart = true;
            OutClaim.EffectiveControlStartWorldTick =
                sqlite3_column_int64(
                    Statement,
                    6);
        }

        if (sqlite3_column_type(
                Statement,
                7) != SQLITE_NULL)
        {
            OutClaim.bHasDisplacedWorldTick = true;
            OutClaim.DisplacedWorldTick =
                sqlite3_column_int64(
                    Statement,
                    7);
        }

        if (sqlite3_column_type(
                Statement,
                8) != SQLITE_NULL)
        {
            OutClaim.bHasReclaimDeadline = true;
            OutClaim.ReclaimDeadlineWorldTick =
                sqlite3_column_int64(
                    Statement,
                    8);
        }

        OutClaim.UpdatedWorldTick =
            sqlite3_column_int64(
                Statement,
                9);
        OutClaim.StateJson =
            SovereigntyColumnText(
                Statement,
                10);
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(TEXT("Read Territory claim"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

namespace
{
bool ReadClaimIds(
    sqlite3* Database,
    const char* Sql,
    const TArray<FString>& BindValues,
    TArray<FOGEntityId>& OutIds,
    FString& OutError)
{
    OutIds.Reset();

    sqlite3_stmt* Statement = nullptr;
    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            TEXT("Failed to prepare Territory claim list query.");
        return false;
    }

    for (int32 Index = 0;
         Index < BindValues.Num();
         ++Index)
    {
        if (!BindSovereigntyText(
                Statement,
                Index + 1,
                BindValues[Index]))
        {
            OutError =
                TEXT("Failed to bind Territory claim list query.");
            sqlite3_finalize(Statement);
            return false;
        }
    }

    while (true)
    {
        const int32 Step =
            sqlite3_step(Statement);
        if (Step == SQLITE_DONE)
        {
            break;
        }

        if (Step != SQLITE_ROW)
        {
            OutError =
                TEXT("Failed to execute Territory claim list query.");
            sqlite3_finalize(Statement);
            return false;
        }

        const FOGEntityId ClaimId =
            ParseSovereigntyEntityId(
                SovereigntyColumnText(
                    Statement,
                    0));
        if (!ClaimId.IsValid())
        {
            OutError =
                TEXT("Territory claim list contains an invalid ID.");
            sqlite3_finalize(Statement);
            return false;
        }

        OutIds.Add(ClaimId);
    }

    sqlite3_finalize(Statement);
    return true;
}
}

bool FOGSQLiteWorldStore::ListTerritoryClaimsByTerritory(
    const FOGEntityId& TerritoryId,
    TArray<FOGTerritoryClaimRecord>& OutClaims,
    FString& OutError) const
{
    OutClaims.Reset();
    OutError.Reset();

    if (!TerritoryId.IsValid())
    {
        OutError =
            TEXT("Territory claim list requires a valid Territory ID.");
        return false;
    }

    TArray<FOGEntityId> Ids;
    if (!ReadClaimIds(
            Database,
            "SELECT claim_entity_id FROM territory_claims "
            "WHERE territory_entity_id = ? "
            "ORDER BY claim_start_world_tick ASC, claim_entity_id ASC;",
            {TerritoryId.ToString()},
            Ids,
            OutError))
    {
        return false;
    }

    for (const FOGEntityId& Id : Ids)
    {
        bool bFound = false;
        FOGTerritoryClaimRecord Claim;
        if (!TryReadTerritoryClaim(
                Id,
                bFound,
                Claim,
                OutError) ||
            !bFound)
        {
            if (OutError.IsEmpty())
            {
                OutError =
                    TEXT("Territory claim disappeared during list read.");
            }
            OutClaims.Reset();
            return false;
        }
        OutClaims.Add(MoveTemp(Claim));
    }

    return true;
}

bool FOGSQLiteWorldStore::ListTerritoryClaimsByRuler(
    const FOGEntityId& RulerId,
    TArray<FOGTerritoryClaimRecord>& OutClaims,
    FString& OutError) const
{
    OutClaims.Reset();
    OutError.Reset();

    if (!RulerId.IsValid())
    {
        OutError =
            TEXT("Ruler claim list requires a valid Ruler ID.");
        return false;
    }

    TArray<FOGEntityId> Ids;
    if (!ReadClaimIds(
            Database,
            "SELECT claim_entity_id FROM territory_claims "
            "WHERE ruler_entity_id = ? "
            "ORDER BY claim_start_world_tick ASC, claim_entity_id ASC;",
            {RulerId.ToString()},
            Ids,
            OutError))
    {
        return false;
    }

    for (const FOGEntityId& Id : Ids)
    {
        bool bFound = false;
        FOGTerritoryClaimRecord Claim;
        if (!TryReadTerritoryClaim(
                Id,
                bFound,
                Claim,
                OutError) ||
            !bFound)
        {
            if (OutError.IsEmpty())
            {
                OutError =
                    TEXT("Ruler claim disappeared during list read.");
            }
            OutClaims.Reset();
            return false;
        }
        OutClaims.Add(MoveTemp(Claim));
    }

    return true;
}

bool FOGSQLiteWorldStore::ListActiveClaimsForLocation(
    const FOGEntityId& LocationId,
    TArray<FOGTerritoryClaimRecord>& OutClaims,
    FString& OutError, int64 AsOfWorldTick) const
{
    OutClaims.Reset();
    OutError.Reset();

    if (!LocationId.IsValid() || AsOfWorldTick < 0)
    {
        OutError =
            TEXT("Location claim list requires a valid Location ID and observation tick.");
        return false;
    }

    TArray<FOGEntityId> Ids;
    if (!ReadClaimIds(
            Database,
            "SELECT tc.claim_entity_id "
            "FROM location_territories lt "
            "JOIN territory_claims tc "
            "ON tc.territory_entity_id = lt.territory_entity_id "
            "JOIN entities place ON place.id = lt.location_entity_id "
            "JOIN entities territory ON territory.id = lt.territory_entity_id "
            "JOIN entities claim ON claim.id = tc.claim_entity_id "
            "JOIN entities ruler ON ruler.id = tc.ruler_entity_id "
            // Retained zero-coverage links prove no physical claim here.
            // These are exact existence floors, not historical geographic revision snapshots.
            "WHERE lt.location_entity_id = ?1 "
            "AND COALESCE((SELECT h.coverage_bps FROM location_territory_coverage_history h "
            "WHERE h.location_entity_id=lt.location_entity_id AND h.territory_entity_id=lt.territory_entity_id "
            "AND h.effective_world_tick<=CAST(?2 AS INTEGER) ORDER BY h.effective_world_tick DESC LIMIT 1), "
            "CASE WHEN lt.coverage_observed_world_tick IS NULL THEN lt.coverage_bps ELSE 0 END) > 0 "
            "AND tc.control_state NOT IN ('lost','expired','withdrawn') "
            "AND typeof(place.created_world_tick) = 'integer' "
            "AND place.created_world_tick BETWEEN 0 AND CAST(?2 AS INTEGER) "
            "AND typeof(territory.created_world_tick) = 'integer' "
            "AND territory.created_world_tick BETWEEN 0 AND CAST(?2 AS INTEGER) "
            "AND typeof(claim.created_world_tick) = 'integer' "
            "AND claim.created_world_tick BETWEEN 0 AND CAST(?2 AS INTEGER) "
            "AND typeof(ruler.created_world_tick) = 'integer' "
            "AND ruler.created_world_tick BETWEEN 0 AND CAST(?2 AS INTEGER) "
            "AND typeof(tc.updated_world_tick) = 'integer' "
            "AND tc.updated_world_tick BETWEEN 0 AND CAST(?2 AS INTEGER) "
            "ORDER BY tc.updated_world_tick DESC, tc.claim_entity_id ASC;",
            {LocationId.ToString(), LexToString(AsOfWorldTick)},
            Ids,
            OutError))
    {
        return false;
    }

    // Before the first dated change to an imported untimed association,
    // a missing snapshot is not proof of no coverage (notably for rivals).
    TArray<FOGEntityId> Unknown;
    if (!ReadClaimIds(Database,
            "SELECT lt.territory_entity_id FROM location_territories lt "
            "JOIN entities territory ON territory.id=lt.territory_entity_id "
            "WHERE lt.location_entity_id=?1 AND lt.coverage_legacy_precedes_history=1 "
            "AND typeof(territory.created_world_tick)='integer' "
            "AND territory.created_world_tick BETWEEN 0 AND CAST(?2 AS INTEGER) "
            "AND NOT EXISTS (SELECT 1 FROM location_territory_coverage_history h "
            "WHERE h.location_entity_id=lt.location_entity_id AND h.territory_entity_id=lt.territory_entity_id "
            "AND h.effective_world_tick<=CAST(?2 AS INTEGER)) LIMIT 1;",
            {LocationId.ToString(), LexToString(AsOfWorldTick)}, Unknown, OutError))
        return false;
    if (!Unknown.IsEmpty())
    {
        OutError = TEXT("Location control before its first retained coverage observation is unproven.");
        return false;
    }

    for (const FOGEntityId& Id : Ids)
    {
        bool bFound = false;
        FOGTerritoryClaimRecord Claim;
        if (!TryReadTerritoryClaim(
                Id,
                bFound,
                Claim,
                OutError) ||
            !bFound)
        {
            if (OutError.IsEmpty())
            {
                OutError =
                    TEXT("Location claim disappeared during list read.");
            }
            OutClaims.Reset();
            return false;
        }
        OutClaims.Add(MoveTemp(Claim));
    }

    return true;
}

bool FOGSQLiteWorldStore::HasUnprovenLocationClaimState(const FOGEntityId& LocationId, int64 AsOfWorldTick,
    const FOGEntityId& RulerId, const FOGEntityId& RequiredTerritoryId, bool bHasOwnedClaim,
    bool& bOutUnproven, FString& OutError) const
{
    bOutUnproven = false;
    OutError.Reset();
    if (!LocationId.IsValid() || AsOfWorldTick < 0)
    { OutError = TEXT("Location claim observation requires an exact Location and tick."); return false; }
    TArray<FOGEntityId> Unknown;
    // Do not filter by today's control_state: a later lost claim may have
    // controlled or contested this site at the actual requested deadline.
    if (!ReadClaimIds(Database,
            "SELECT tc.claim_entity_id FROM location_territories lt "
            "JOIN territory_claims tc ON tc.territory_entity_id=lt.territory_entity_id "
            "JOIN entities place ON place.id=lt.location_entity_id "
            "JOIN entities territory ON territory.id=lt.territory_entity_id "
            "JOIN entities claim ON claim.id=tc.claim_entity_id "
            "JOIN entities ruler ON ruler.id=tc.ruler_entity_id "
            "WHERE lt.location_entity_id=?1 "
            "AND COALESCE((SELECT h.coverage_bps FROM location_territory_coverage_history h "
            "WHERE h.location_entity_id=lt.location_entity_id AND h.territory_entity_id=lt.territory_entity_id "
            "AND h.effective_world_tick<=CAST(?2 AS INTEGER) ORDER BY h.effective_world_tick DESC LIMIT 1), "
            "CASE WHEN lt.coverage_observed_world_tick IS NULL THEN lt.coverage_bps ELSE 0 END) > 0 "
            "AND typeof(place.created_world_tick)='integer' AND place.created_world_tick BETWEEN 0 AND CAST(?2 AS INTEGER) "
            "AND typeof(territory.created_world_tick)='integer' AND territory.created_world_tick BETWEEN 0 AND CAST(?2 AS INTEGER) "
            "AND typeof(claim.created_world_tick)='integer' AND claim.created_world_tick BETWEEN 0 AND CAST(?2 AS INTEGER) "
            "AND typeof(ruler.created_world_tick)='integer' AND ruler.created_world_tick BETWEEN 0 AND CAST(?2 AS INTEGER) "
            "AND (typeof(tc.claim_start_world_tick)<>'integer' OR tc.claim_start_world_tick<=CAST(?2 AS INTEGER)) "
            "AND (typeof(tc.updated_world_tick)<>'integer' OR tc.updated_world_tick<0 "
            "OR tc.updated_world_tick<tc.claim_start_world_tick OR tc.updated_world_tick>CAST(?2 AS INTEGER)) "
            "AND (?3='' OR tc.ruler_entity_id<>?3 OR (CAST(?4 AS INTEGER)=0 "
            "AND (?5='' OR tc.territory_entity_id=?5))) LIMIT 1;",
            {LocationId.ToString(), LexToString(AsOfWorldTick),
                RulerId.IsValid() ? RulerId.ToString() : FString(), bHasOwnedClaim ? TEXT("1") : TEXT("0"),
                RequiredTerritoryId.IsValid() ? RequiredTerritoryId.ToString() : FString()}, Unknown, OutError))
        return false;
    bOutUnproven = !Unknown.IsEmpty();
    return true;
}

bool FOGSQLiteWorldStore::UpsertRulerSovereigntyState(
    const FOGRulerSovereigntyStateRecord& State,
    FString& OutError)
{
    OutError.Reset();

    const auto IsUniversalSovereigntyTitle =
        [](FName Title)
        {
            return Title == FName(TEXT("none")) ||
                Title == FName(TEXT("ruler")) ||
                Title == FName(TEXT("overlord"));
        };

    if (!State.RulerId.IsValid() ||
        !IsUniversalSovereigntyTitle(
            State.CurrentTitle) ||
        !IsUniversalSovereigntyTitle(
            State.HistoricalPeakTitle) ||
        State.UpdatedWorldTick < 0 ||
        !IsProjectionTickValid(State.bHasContinuousControlStart,
            State.ContinuousControlStartWorldTick, State.UpdatedWorldTick) ||
        !IsProjectionTickValid(State.bHasLastEffectiveControlTick,
            State.LastEffectiveControlWorldTick, State.UpdatedWorldTick))
    {
        OutError =
            TEXT("Ruler sovereignty state has an invalid ID, universal title or chronology.");
        return false;
    }

    // Both the supplied history and any observed current title witness the peak.
    FName PeakTitle = State.HistoricalPeakTitle;
    if (State.CurrentTitle == FName(TEXT("overlord")) ||
        (PeakTitle.IsNone() && State.CurrentTitle == FName(TEXT("ruler"))))
    {
        PeakTitle = State.CurrentTitle;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO ruler_sovereignty_state("
        "ruler_entity_id, current_title, historical_peak_title, "
        "continuous_control_start_world_tick, last_effective_control_world_tick, "
        "scope_state_json, updated_world_tick"
        ") VALUES(?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(ruler_entity_id) DO UPDATE SET "
        "current_title = excluded.current_title, "
        "historical_peak_title = CASE "
        "WHEN lower(ruler_sovereignty_state.historical_peak_title) = 'overlord' "
        "OR lower(ruler_sovereignty_state.current_title) = 'overlord' "
        "OR excluded.historical_peak_title = 'overlord' THEN 'overlord' "
        "WHEN lower(ruler_sovereignty_state.historical_peak_title) = 'ruler' "
        "OR lower(ruler_sovereignty_state.current_title) = 'ruler' "
        "OR excluded.historical_peak_title = 'ruler' THEN 'ruler' ELSE 'none' END, "
        "continuous_control_start_world_tick = excluded.continuous_control_start_world_tick, "
        "last_effective_control_world_tick = CASE "
        "WHEN ruler_sovereignty_state.last_effective_control_world_tick IS NULL "
        "OR excluded.last_effective_control_world_tick > ruler_sovereignty_state.last_effective_control_world_tick "
        "THEN excluded.last_effective_control_world_tick "
        "ELSE ruler_sovereignty_state.last_effective_control_world_tick END, "
        "scope_state_json = excluded.scope_state_json, "
        "updated_world_tick = excluded.updated_world_tick "
        "WHERE excluded.updated_world_tick >= ruler_sovereignty_state.updated_world_tick;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare sovereignty-state upsert"));
        return false;
    }

    const bool bBound =
        BindSovereigntyText(
            Statement,
            1,
            State.RulerId.ToString()) &&
        BindSovereigntyText(
            Statement,
            2,
            State.CurrentTitle.ToString().ToLower()) &&
        BindSovereigntyText(
            Statement,
            3,
            PeakTitle.ToString().ToLower()) &&
        BindOptionalSovereigntyTick(
            Statement,
            4,
            State.bHasContinuousControlStart,
            State.ContinuousControlStartWorldTick) &&
        BindOptionalSovereigntyTick(
            Statement,
            5,
            State.bHasLastEffectiveControlTick,
            State.LastEffectiveControlWorldTick) &&
        BindSovereigntyText(
            Statement,
            6,
            State.ScopeStateJson.IsEmpty()
                ? TEXT("{}")
                : State.ScopeStateJson) &&
        sqlite3_bind_int64(
            Statement,
            7,
            State.UpdatedWorldTick) == SQLITE_OK;

    const bool bExecuted = bBound && sqlite3_step(Statement) == SQLITE_DONE;
    const bool bSucceeded = bExecuted && sqlite3_changes(Database) == 1;
    if (!bSucceeded)
    {
        OutError = bExecuted
            ? TEXT("Sovereignty projection predates the current canonical state.")
            : LastError(TEXT("Upsert sovereignty state"));
    }

    sqlite3_finalize(Statement);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::TryReadRulerSovereigntyState(
    const FOGEntityId& RulerId,
    bool& bOutFound,
    FOGRulerSovereigntyStateRecord& OutState,
    FString& OutError) const
{
    bOutFound = false;
    OutState = FOGRulerSovereigntyStateRecord();
    OutError.Reset();

    if (!RulerId.IsValid())
    {
        OutError =
            TEXT("Sovereignty-state lookup requires a valid Ruler ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT current_title, historical_peak_title, "
        "continuous_control_start_world_tick, last_effective_control_world_tick, "
        "scope_state_json, updated_world_tick "
        "FROM ruler_sovereignty_state WHERE ruler_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare sovereignty-state read"));
        return false;
    }

    if (!BindSovereigntyText(
            Statement,
            1,
            RulerId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind sovereignty-state read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        bOutFound = true;
        OutState.RulerId = RulerId;
        OutState.CurrentTitle =
            FName(*SovereigntyColumnText(
                Statement,
                0));
        OutState.HistoricalPeakTitle =
            FName(*SovereigntyColumnText(
                Statement,
                1));

        if (sqlite3_column_type(
                Statement,
                2) != SQLITE_NULL)
        {
            OutState.bHasContinuousControlStart = true;
            OutState.ContinuousControlStartWorldTick =
                sqlite3_column_int64(
                    Statement,
                    2);
        }

        if (sqlite3_column_type(
                Statement,
                3) != SQLITE_NULL)
        {
            OutState.bHasLastEffectiveControlTick = true;
            OutState.LastEffectiveControlWorldTick =
                sqlite3_column_int64(
                    Statement,
                    3);
        }

        OutState.ScopeStateJson =
            SovereigntyColumnText(
                Statement,
                4);
        OutState.UpdatedWorldTick =
            sqlite3_column_int64(
                Statement,
                5);
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(TEXT("Read sovereignty state"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertRulerGachaAccess(
    const FOGRulerGachaAccessRecord& Access,
    FString& OutError)
{
    OutError.Reset();

    if (!Access.RulerId.IsValid() ||
        Access.UpdatedWorldTick < 0 ||
        Access.bPermanentlyUnlocked != Access.bHasUnlockedWorldTick ||
        !IsProjectionTickValid(Access.bHasQualificationStart,
            Access.QualificationStartWorldTick, Access.UpdatedWorldTick) ||
        !IsProjectionTickValid(Access.bHasQualificationSuspendedTick,
            Access.QualificationSuspendedWorldTick, Access.UpdatedWorldTick) ||
        !IsProjectionTickValid(Access.bHasUnlockedWorldTick,
            Access.UnlockedWorldTick, Access.UpdatedWorldTick) ||
        (Access.bHasQualificationSuspendedTick &&
         (!Access.bHasQualificationStart ||
          Access.QualificationSuspendedWorldTick < Access.QualificationStartWorldTick)) ||
        (Access.bHasQualificationStart && Access.bHasUnlockedWorldTick &&
         Access.UnlockedWorldTick < Access.QualificationStartWorldTick))
    {
        OutError =
            TEXT("Ruler gacha access state is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO ruler_gacha_access("
        "ruler_entity_id, qualification_start_world_tick, "
        "qualification_suspended_world_tick, unlocked_world_tick, "
        "permanently_unlocked, updated_world_tick"
        ") VALUES(?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(ruler_entity_id) DO UPDATE SET "
        "qualification_start_world_tick = CASE WHEN ruler_gacha_access.permanently_unlocked = 1 "
        "THEN ruler_gacha_access.qualification_start_world_tick ELSE excluded.qualification_start_world_tick END, "
        "qualification_suspended_world_tick = CASE WHEN ruler_gacha_access.permanently_unlocked = 1 "
        "THEN ruler_gacha_access.qualification_suspended_world_tick ELSE excluded.qualification_suspended_world_tick END, "
        "unlocked_world_tick = CASE WHEN ruler_gacha_access.permanently_unlocked = 1 "
        "THEN ruler_gacha_access.unlocked_world_tick ELSE excluded.unlocked_world_tick END, "
        "permanently_unlocked = max(ruler_gacha_access.permanently_unlocked, excluded.permanently_unlocked), "
        "updated_world_tick = excluded.updated_world_tick "
        "WHERE excluded.updated_world_tick >= ruler_gacha_access.updated_world_tick;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare gacha-access upsert"));
        return false;
    }

    const bool bBound =
        BindSovereigntyText(
            Statement,
            1,
            Access.RulerId.ToString()) &&
        BindOptionalSovereigntyTick(
            Statement,
            2,
            Access.bHasQualificationStart,
            Access.QualificationStartWorldTick) &&
        BindOptionalSovereigntyTick(
            Statement,
            3,
            Access.bHasQualificationSuspendedTick,
            Access.QualificationSuspendedWorldTick) &&
        BindOptionalSovereigntyTick(
            Statement,
            4,
            Access.bHasUnlockedWorldTick,
            Access.UnlockedWorldTick) &&
        sqlite3_bind_int(
            Statement,
            5,
            Access.bPermanentlyUnlocked
                ? 1
                : 0) == SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            6,
            Access.UpdatedWorldTick) == SQLITE_OK;

    const bool bExecuted = bBound && sqlite3_step(Statement) == SQLITE_DONE;
    const bool bSucceeded = bExecuted && sqlite3_changes(Database) == 1;
    if (!bSucceeded)
    {
        OutError = bExecuted
            ? TEXT("Gacha-access projection predates the current canonical state.")
            : LastError(TEXT("Upsert gacha-access state"));
    }

    sqlite3_finalize(Statement);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::TryReadRulerGachaAccess(
    const FOGEntityId& RulerId,
    bool& bOutFound,
    FOGRulerGachaAccessRecord& OutAccess,
    FString& OutError) const
{
    bOutFound = false;
    OutAccess = FOGRulerGachaAccessRecord();
    OutError.Reset();

    if (!RulerId.IsValid())
    {
        OutError =
            TEXT("Gacha-access lookup requires a valid Ruler ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT qualification_start_world_tick, qualification_suspended_world_tick, "
        "unlocked_world_tick, permanently_unlocked, updated_world_tick "
        "FROM ruler_gacha_access WHERE ruler_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare gacha-access read"));
        return false;
    }

    if (!BindSovereigntyText(
            Statement,
            1,
            RulerId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind gacha-access read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        bOutFound = true;
        OutAccess.RulerId = RulerId;

        if (sqlite3_column_type(
                Statement,
                0) != SQLITE_NULL)
        {
            OutAccess.bHasQualificationStart = true;
            OutAccess.QualificationStartWorldTick =
                sqlite3_column_int64(
                    Statement,
                    0);
        }

        if (sqlite3_column_type(
                Statement,
                1) != SQLITE_NULL)
        {
            OutAccess.bHasQualificationSuspendedTick = true;
            OutAccess.QualificationSuspendedWorldTick =
                sqlite3_column_int64(
                    Statement,
                    1);
        }

        if (sqlite3_column_type(
                Statement,
                2) != SQLITE_NULL)
        {
            OutAccess.bHasUnlockedWorldTick = true;
            OutAccess.UnlockedWorldTick =
                sqlite3_column_int64(
                    Statement,
                    2);
        }

        OutAccess.bPermanentlyUnlocked =
            sqlite3_column_int(
                Statement,
                3) != 0;
        OutAccess.UpdatedWorldTick =
            sqlite3_column_int64(
                Statement,
                4);
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(TEXT("Read gacha-access state"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::MigrateTerritorySovereignty0008(
    FString& OutError)
{
    OutError.Reset();

    if (!ExecuteSql(
            TEXT("INSERT OR IGNORE INTO location_territories(")
            TEXT("location_entity_id, territory_entity_id, relation_kind, coverage_bps) ")
            TEXT("SELECT root_location_entity_id, territory_entity_id, 'contained', 10000 ")
            TEXT("FROM territories;"),
            OutError))
    {
        return false;
    }

    struct FLegacyTerritory
    {
        FOGEntityId TerritoryId;
        FOGEntityId RulerId;
        FName ControlState = NAME_None;
        int64 CreatedWorldTick = 0;
    };

    TArray<FLegacyTerritory> Territories;

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT t.territory_entity_id, t.ruler_entity_id, "
        "t.control_state, e.created_world_tick "
        "FROM territories t "
        "JOIN entities e ON e.id = t.territory_entity_id "
        "WHERE t.ruler_entity_id IS NOT NULL "
        "AND t.ruler_entity_id <> '' "
        "ORDER BY t.ruler_entity_id ASC, t.territory_entity_id ASC;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare migration 0008 legacy Territory scan"));
        return false;
    }

    while (true)
    {
        const int32 Step =
            sqlite3_step(Statement);
        if (Step == SQLITE_DONE)
        {
            break;
        }

        if (Step != SQLITE_ROW)
        {
            OutError =
                LastError(TEXT("Read migration 0008 legacy Territory"));
            sqlite3_finalize(Statement);
            return false;
        }

        FLegacyTerritory Row;
        Row.TerritoryId =
            ParseSovereigntyEntityId(
                SovereigntyColumnText(
                    Statement,
                    0));
        Row.RulerId =
            ParseSovereigntyEntityId(
                SovereigntyColumnText(
                    Statement,
                    1));
        Row.ControlState =
            FName(*SovereigntyColumnText(
                Statement,
                2));
        Row.CreatedWorldTick =
            sqlite3_column_int64(
                Statement,
                3);

        if (!Row.TerritoryId.IsValid() ||
            !Row.RulerId.IsValid())
        {
            OutError =
                TEXT("Migration 0008 found invalid legacy Territory ownership.");
            sqlite3_finalize(Statement);
            return false;
        }

        Territories.Add(MoveTemp(Row));
    }

    sqlite3_finalize(Statement);

    TMap<FOGEntityId, int64> EarliestEffectiveControl;
    TMap<FOGEntityId, int64> LatestEffectiveControl;
    TSet<FOGEntityId> TerritoryRulers;
    TSet<FOGEntityId> LegacyRulers;

    for (const FLegacyTerritory& Legacy :
         Territories)
    {
        TerritoryRulers.Add(Legacy.RulerId);
        LegacyRulers.Add(Legacy.RulerId);

        FOGTerritoryClaimRecord Claim;
        Claim.ClaimId =
            StableSovereigntyMigrationId(
                Legacy.TerritoryId,
                Legacy.RulerId);
        Claim.TerritoryId =
            Legacy.TerritoryId;
        Claim.RulerId =
            Legacy.RulerId;
        Claim.ClaimKind =
            FName(TEXT("legacy_control"));
        Claim.ControlState =
            Legacy.ControlState.IsNone()
                ? FName(TEXT("controlled"))
                : Legacy.ControlState;
        Claim.ControlStrengthBps =
            IsEffectiveControlState(
                Claim.ControlState)
                ? 10000
                : 0;
        Claim.ClaimStartWorldTick =
            Legacy.CreatedWorldTick;
        Claim.UpdatedWorldTick =
            Legacy.CreatedWorldTick;

        if (IsEffectiveControlState(
                Claim.ControlState))
        {
            Claim.bHasEffectiveControlStart = true;
            Claim.EffectiveControlStartWorldTick =
                Legacy.CreatedWorldTick;

            int64* ExistingEarliest =
                EarliestEffectiveControl.Find(
                    Legacy.RulerId);
            if (!ExistingEarliest ||
                Legacy.CreatedWorldTick <
                    *ExistingEarliest)
            {
                EarliestEffectiveControl.Add(
                    Legacy.RulerId,
                    Legacy.CreatedWorldTick);
            }

            int64* ExistingLatest =
                LatestEffectiveControl.Find(
                    Legacy.RulerId);
            if (!ExistingLatest ||
                Legacy.CreatedWorldTick >
                    *ExistingLatest)
            {
                LatestEffectiveControl.Add(
                    Legacy.RulerId,
                    Legacy.CreatedWorldTick);
            }
        }

        if (!UpsertTerritoryClaim(
                Claim,
                Legacy.CreatedWorldTick,
                OutError))
        {
            return false;
        }
    }

    // Include rulers that used the stale pre-qualification gacha even if they
    // no longer own a legacy Territory. Past valid gameplay is never revoked.
    Statement = nullptr;
    const char* RulerSql =
        "SELECT DISTINCT ruler_entity_id FROM gacha_states "
        "UNION "
        "SELECT DISTINCT primary_entity_id FROM world_events "
        "WHERE event_type = 'gacha_pull' AND primary_entity_id IS NOT NULL;";

    if (sqlite3_prepare_v2(
            Database,
            RulerSql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare migration 0008 legacy gacha Ruler scan"));
        return false;
    }

    while (true)
    {
        const int32 Step =
            sqlite3_step(Statement);
        if (Step == SQLITE_DONE)
        {
            break;
        }

        if (Step != SQLITE_ROW)
        {
            OutError =
                LastError(TEXT("Read migration 0008 legacy gacha Ruler"));
            sqlite3_finalize(Statement);
            return false;
        }

        const FOGEntityId RulerId =
            ParseSovereigntyEntityId(
                SovereigntyColumnText(
                    Statement,
                    0));
        if (RulerId.IsValid())
        {
            LegacyRulers.Add(RulerId);
        }
    }

    sqlite3_finalize(Statement);

    for (const FOGEntityId& RulerId :
         LegacyRulers)
    {
        const int64* Earliest =
            EarliestEffectiveControl.Find(
                RulerId);
        const int64* Latest =
            LatestEffectiveControl.Find(
                RulerId);

        if (TerritoryRulers.Contains(
                RulerId))
        {
            FOGRulerSovereigntyStateRecord Sovereignty;
            Sovereignty.RulerId = RulerId;
            Sovereignty.CurrentTitle =
                Earliest
                    ? FName(TEXT("ruler"))
                    : FName(TEXT("none"));
            Sovereignty.HistoricalPeakTitle =
                FName(TEXT("ruler"));

            if (Earliest)
            {
                Sovereignty.bHasContinuousControlStart = true;
                Sovereignty.ContinuousControlStartWorldTick =
                    *Earliest;
            }

            if (Latest)
            {
                Sovereignty.bHasLastEffectiveControlTick = true;
                Sovereignty.LastEffectiveControlWorldTick =
                    *Latest;
                Sovereignty.UpdatedWorldTick =
                    *Latest;
            }

            if (!UpsertRulerSovereigntyState(
                    Sovereignty,
                    OutError))
            {
                return false;
            }
        }

        bool bPriorGachaUse = false;
        int64 PriorGachaTick = 0;
        if (!ReadEarliestLegacyGachaTick(
                Database,
                RulerId,
                bPriorGachaUse,
                PriorGachaTick,
                OutError))
        {
            return false;
        }

        FOGRulerGachaAccessRecord Access;
        Access.RulerId = RulerId;

        if (bPriorGachaUse)
        {
            Access.bPermanentlyUnlocked = true;
            Access.bHasUnlockedWorldTick = true;
            Access.UnlockedWorldTick =
                PriorGachaTick;
            Access.UpdatedWorldTick =
                PriorGachaTick;
        }
        else if (Earliest)
        {
            Access.bHasQualificationStart = true;
            Access.QualificationStartWorldTick =
                *Earliest;
            Access.UpdatedWorldTick =
                *Latest;
        }

        if (!UpsertRulerGachaAccess(
                Access,
                OutError))
        {
            return false;
        }
    }

    return true;
}

bool FOGSQLiteWorldStore::ValidateTerritorySovereigntyMigration0008(
    FString& OutError) const
{
    OutError.Reset();

    int32 MissingRootRelations = 0;
    if (!ReadValidationCount(
            Database,
            "SELECT COUNT(*) FROM territories t "
            "LEFT JOIN location_territories lt "
            "ON lt.location_entity_id = t.root_location_entity_id "
            "AND lt.territory_entity_id = t.territory_entity_id "
            "WHERE lt.location_entity_id IS NULL;",
            MissingRootRelations,
            OutError))
    {
        return false;
    }

    if (MissingRootRelations != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0008 left %d Territory roots without normalized location membership."),
            MissingRootRelations);
        return false;
    }

    int32 MissingLegacyClaims = 0;
    if (!ReadValidationCount(
            Database,
            "SELECT COUNT(*) FROM territories t "
            "LEFT JOIN territory_claims tc "
            "ON tc.territory_entity_id = t.territory_entity_id "
            "AND tc.ruler_entity_id = t.ruler_entity_id "
            "WHERE t.ruler_entity_id IS NOT NULL "
            "AND t.ruler_entity_id <> '' "
            "AND tc.claim_entity_id IS NULL;",
            MissingLegacyClaims,
            OutError))
    {
        return false;
    }

    if (MissingLegacyClaims != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0008 left %d legacy Territory owners without claims."),
            MissingLegacyClaims);
        return false;
    }

    int32 InvalidUnlockRows = 0;
    if (!ReadValidationCount(
            Database,
            "SELECT COUNT(*) FROM ruler_gacha_access "
            "WHERE permanently_unlocked = 1 AND unlocked_world_tick IS NULL;",
            InvalidUnlockRows,
            OutError))
    {
        return false;
    }

    if (InvalidUnlockRows != 0)
    {
        OutError =
            TEXT("Migration 0008 produced permanently unlocked gacha access without an unlock tick.");
        return false;
    }

    int32 UngrantedLegacyGachaRows = 0;
    if (!ReadValidationCount(
            Database,
            "SELECT COUNT(*) FROM ("
            "SELECT DISTINCT ruler_entity_id AS ruler_id FROM gacha_states "
            "UNION "
            "SELECT DISTINCT primary_entity_id AS ruler_id FROM world_events "
            "WHERE event_type = 'gacha_pull' AND primary_entity_id IS NOT NULL"
            ") legacy "
            "LEFT JOIN ruler_gacha_access a ON a.ruler_entity_id = legacy.ruler_id "
            "WHERE a.ruler_entity_id IS NULL OR a.permanently_unlocked <> 1;",
            UngrantedLegacyGachaRows,
            OutError))
    {
        return false;
    }

    if (UngrantedLegacyGachaRows != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0008 would retroactively revoke gacha access for %d legacy Rulers."),
            UngrantedLegacyGachaRows);
        return false;
    }

    return true;
}

bool FOGSQLiteWorldStore::ValidateCanonicalAuthorityMigration0016(FString& OutError) const
{
    OutError.Reset();
    int32 GuardCount = 0;
    if (!ReadValidationCount(Database,
            "SELECT COUNT(*) FROM sqlite_master WHERE type = 'trigger' AND name IN ("
            "'retain_gacha_unlock_history', 'retain_sovereignty_peak', 'retain_war_front_origin', "
            "'validate_war_objective_front_insert', 'validate_war_objective_front_update', "
            "'validate_war_order_front_insert', 'validate_war_order_front_update');",
            GuardCount, OutError))
    {
        return false;
    }
    if (GuardCount != 7)
    {
        OutError = TEXT("Canonical authority history constraints are missing.");
        return false;
    }

    int32 HasUnpreservedReceipt = 0;
    if (!ReadValidationCount(Database,
            "SELECT EXISTS (SELECT 1 FROM ("
            "SELECT primary_entity_id AS ruler_id, MIN(world_tick) AS unlock_tick FROM world_events "
            "WHERE lower(event_type) = 'gacha.permanently_unlocked' AND primary_entity_id IS NOT NULL "
            "AND typeof(world_tick) = 'integer' AND world_tick >= 0 GROUP BY primary_entity_id"
            ") AS first_unlock LEFT JOIN ruler_gacha_access AS access ON access.ruler_entity_id = ruler_id "
            "WHERE access.permanently_unlocked IS NOT 1 OR access.unlocked_world_tick IS NOT unlock_tick);",
            HasUnpreservedReceipt, OutError))
    {
        return false;
    }
    if (HasUnpreservedReceipt != 0)
    {
        OutError = TEXT("Permanent gacha access disagrees with a retained canonical unlock receipt.");
        return false;
    }

    return true;
}
