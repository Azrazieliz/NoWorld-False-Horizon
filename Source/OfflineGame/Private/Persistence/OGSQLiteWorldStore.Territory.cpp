#include "Persistence/OGSQLiteWorldStore.h"

#include "sqlite/sqlite3.h"
#include "Persistence/OGSQLiteExactInteger.h"

namespace
{
bool BindTerritoryText(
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

FString TerritoryColumnText(
    sqlite3_stmt* Statement,
    int32 Column)
{
    const unsigned char* Text =
        sqlite3_column_text(
            Statement,
            Column);

    return Text
        ? UTF8_TO_TCHAR(
            reinterpret_cast<const char*>(Text))
        : FString();
}

FOGEntityId ParseTerritoryEntityId(
    const FString& Value)
{
    if (Value.IsEmpty())
    {
        return FOGEntityId();
    }

    FGuid Guid;
    return FGuid::Parse(Value, Guid)
        ? FOGEntityId(Guid)
        : FOGEntityId();
}

bool BindOptionalTerritoryEntityId(
    sqlite3_stmt* Statement,
    int32 Index,
    const FOGEntityId& EntityId)
{
    if (!EntityId.IsValid())
    {
        return sqlite3_bind_null(
            Statement,
            Index) == SQLITE_OK;
    }

    return BindTerritoryText(
        Statement,
        Index,
        EntityId.ToString());
}
}

bool FOGSQLiteWorldStore::UpsertTerritory(
    const FOGTerritoryRecord& Territory,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (CreatedWorldTick < 0 || !Territory.TerritoryId.IsValid() ||
        !Territory.RootLocationId.IsValid() ||
        Territory.Population < 0 ||
        Territory.ControlState.IsNone() ||
        (Territory.bMainTerritory &&
         !Territory.RulerId.IsValid()))
    {
        OutError = TEXT("Territory record is invalid.");
        return false;
    }

    // The entity revision, Territory row and both Location projections are
    // one mutation. Nested callers may handle a rejection and still commit.
    if (!BeginTransaction(OutError))
    {
        return false;
    }

    auto Fail = [this, &OutError](const FString& Error)
    {
        OutError = Error;
        FString RollbackError;
        if (!RollbackTransaction(RollbackError))
        {
            OutError += TEXT(" | Rollback error: ") + RollbackError;
        }
        return false;
    };

    FString EntityError;
    bool bPriorFound = false;
    FOGTerritoryRecord Prior;
    if (!TryReadTerritory(Territory.TerritoryId, bPriorFound, Prior, EntityError))
        return Fail(EntityError);
    bool bEntityFound = false, bRootFound = false;
    FName ExistingKind;
    FString ExistingState;
    int64 Revision = 0;
    FOGLocationRecord Root;
    if (!TryReadEntity(Territory.TerritoryId, bEntityFound, ExistingKind, ExistingState, Revision, EntityError) ||
        !TryReadLocation(Territory.RootLocationId, bRootFound, Root, EntityError)) return Fail(EntityError);
    if (bEntityFound && ExistingKind != TEXT("territory"))
        return Fail(TEXT("A Territory cannot replace another canonical entity kind."));
    if (!bRootFound || Root.LatestGeometryWorldTick > CreatedWorldTick)
        return Fail(TEXT("Territory root geometry must already exist at the exact World operation tick."));
    if (!UpsertEntity(
            Territory.TerritoryId,
            TEXT("territory"),
            CreatedWorldTick,
            bEntityFound ? ExistingState : TEXT("{}"),
            EntityError))
    {
        return Fail(EntityError);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO territories("
        "territory_entity_id, ruler_entity_id, root_location_entity_id, "
        "is_main, population, control_state"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6 "
        "WHERE EXISTS (SELECT 1 FROM entities identity WHERE identity.id=?1 "
        "AND typeof(identity.created_world_tick)='integer' AND identity.created_world_tick BETWEEN 0 AND ?7) "
        "AND EXISTS (SELECT 1 FROM locations l JOIN entities site ON site.id=l.location_entity_id "
        "WHERE site.id=?3 AND typeof(site.created_world_tick)='integer' AND site.created_world_tick BETWEEN 0 AND ?7) "
        "AND (?2 IS NULL OR EXISTS (SELECT 1 FROM entities owner WHERE owner.id=?2 "
        "AND typeof(owner.created_world_tick)='integer' AND owner.created_world_tick BETWEEN 0 AND ?7)) "
        "ON CONFLICT(territory_entity_id) DO UPDATE SET "
        "ruler_entity_id = excluded.ruler_entity_id, "
        "root_location_entity_id = excluded.root_location_entity_id, "
        "is_main = excluded.is_main, "
        "population = excluded.population, "
        "control_state = excluded.control_state;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(
                TEXT("Prepare territory upsert")));
    }

    const bool bBound =
        BindTerritoryText(
            Statement,
            1,
            Territory.TerritoryId.ToString()) &&
        BindOptionalTerritoryEntityId(
            Statement,
            2,
            Territory.RulerId) &&
        BindTerritoryText(
            Statement,
            3,
            Territory.RootLocationId.ToString()) &&
        sqlite3_bind_int(
            Statement,
            4,
            Territory.bMainTerritory ? 1 : 0) ==
            SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            5,
            Territory.Population) ==
            SQLITE_OK &&
        BindTerritoryText(
            Statement,
            6,
            Territory.ControlState.ToString()) &&
        sqlite3_bind_int64(Statement, 7, CreatedWorldTick) == SQLITE_OK;

    const bool bSucceeded =
        bBound &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    const bool bApplied = bSucceeded && sqlite3_changes(Database) == 1;
    const FString SqlError = !bSucceeded ? LastError(TEXT("Upsert territory")) :
        !bApplied ? TEXT("Territory identity, Ruler and root must already exist at the World operation tick.") : FString();

    sqlite3_finalize(Statement);

    if (!bApplied)
    {
        return Fail(SqlError);
    }

    sqlite3_stmt* LocationStatement = nullptr;
    const char* LocationSql =
        "UPDATE locations SET territory_entity_id = ? "
        "WHERE location_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            LocationSql,
            -1,
            &LocationStatement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(
                TEXT("Prepare root-location ownership update")));
    }

    const bool bLocationBound =
        BindTerritoryText(
            LocationStatement,
            1,
            Territory.TerritoryId.ToString()) &&
        BindTerritoryText(
            LocationStatement,
            2,
            Territory.RootLocationId.ToString());

    const bool bLocationUpdated =
        bLocationBound &&
        sqlite3_step(LocationStatement) ==
            SQLITE_DONE &&
        sqlite3_changes(Database) > 0;

    const FString LocationError =
        bLocationUpdated
            ? FString()
            : TEXT("Territory root location does not exist or could not be linked.");

    sqlite3_finalize(LocationStatement);

    if (!bLocationUpdated)
    {
        return Fail(LocationError);
    }

    FOGLocationTerritoryRecord RootRelation;
    RootRelation.LocationId =
        Territory.RootLocationId;
    RootRelation.TerritoryId =
        Territory.TerritoryId;
    RootRelation.RelationKind =
        FName(TEXT("contained"));
    RootRelation.CoverageBps = 10000;

    FString RelationError;
    bool bOriginFound = false;
    int32 Origin = 0;
    TOptional<int64> PriorObservation;
    if (bPriorFound && Prior.RootLocationId != Territory.RootLocationId)
    {
        auto OldRoot = RootRelation;
        OldRoot.LocationId = Prior.RootLocationId;
        if (!ReadLocationTerritoryCoverageOrigin(OldRoot, bOriginFound, Origin, PriorObservation, RelationError))
            return Fail(RelationError);
        if (bOriginFound && (Origin == 0 ||
            (PriorObservation.IsSet() && CreatedWorldTick < PriorObservation.GetValue())))
            return Fail(TEXT("Old root coverage has unknown origin or a newer observation; reparenting cannot rewrite it."));
        if (bOriginFound && Origin == 1)
        {
            // Retire only coverage proven to have come from the old root.
            // Independent associations have their own authority and survive.
            OldRoot.CoverageBps = 0;
            if (!WriteLocationTerritoryCoverage(OldRoot, CreatedWorldTick, 1, RelationError))
                return Fail(RelationError);
            sqlite3_stmt* Retire = nullptr;
            if (sqlite3_prepare_v2(Database,
                    "UPDATE locations SET territory_entity_id=NULL WHERE location_entity_id=? AND territory_entity_id=?;",
                    -1, &Retire, nullptr) != SQLITE_OK)
                return Fail(LastError(TEXT("Prepare old derived Territory root retirement")));
            const bool bRetired = BindTerritoryText(Retire, 1, OldRoot.LocationId.ToString()) &&
                BindTerritoryText(Retire, 2, Territory.TerritoryId.ToString()) &&
                sqlite3_step(Retire) == SQLITE_DONE;
            sqlite3_finalize(Retire);
            if (!bRetired) return Fail(LastError(TEXT("Retire old derived Territory root")));
        }
    }

    if (!ReadLocationTerritoryCoverageOrigin(RootRelation, bOriginFound, Origin, PriorObservation, RelationError))
        return Fail(RelationError);
    if (PriorObservation.IsSet() && CreatedWorldTick < PriorObservation.GetValue())
        return Fail(TEXT("The root relationship already has a newer coverage observation."));
    // Do not turn an independent or imported association into disposable
    // derived root coverage, or overwrite the authored coverage sources.
    if ((!bOriginFound || Origin == 1) &&
        !WriteLocationTerritoryCoverage(RootRelation, CreatedWorldTick, 1, RelationError))
        return Fail(RelationError);

    if (!CommitTransaction(OutError))
    {
        return Fail(FString(OutError));
    }

    return true;
}

bool FOGSQLiteWorldStore::TryReadTerritory(
    const FOGEntityId& TerritoryId,
    bool& bOutFound,
    FOGTerritoryRecord& OutTerritory,
    FString& OutError) const
{
    bOutFound = false;
    OutTerritory = FOGTerritoryRecord();
    OutError.Reset();

    if (!TerritoryId.IsValid())
    {
        OutError = TEXT("Territory ID is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT ruler_entity_id, root_location_entity_id, "
        "is_main, population, control_state "
        "FROM territories WHERE territory_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare territory read"));
        return false;
    }

    if (!BindTerritoryText(
            Statement,
            1,
            TerritoryId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind territory read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 StepResult =
        sqlite3_step(Statement);

    if (StepResult == SQLITE_ROW)
    {
        const FOGEntityId RootLocation =
            ParseTerritoryEntityId(
                TerritoryColumnText(
                    Statement,
                    1));

        if (!RootLocation.IsValid())
        {
            OutError =
                TEXT("Stored territory references an invalid root location.");
            sqlite3_finalize(Statement);
            return false;
        }

        if (!OGSQLiteExactInteger::InRange(Statement, 2, 0, 1) ||
            !OGSQLiteExactInteger::InRange(Statement, 3, 0, MAX_int64))
        {
            OutError = TEXT("Stored territory contains a noncanonical population or main-territory flag.");
            sqlite3_finalize(Statement);
            return false;
        }

        bOutFound = true;
        OutTerritory.TerritoryId =
            TerritoryId;
        OutTerritory.RulerId =
            ParseTerritoryEntityId(
                TerritoryColumnText(
                    Statement,
                    0));
        OutTerritory.RootLocationId =
            RootLocation;
        OutTerritory.bMainTerritory =
            sqlite3_column_int(
                Statement,
                2) != 0;
        OutTerritory.Population =
            sqlite3_column_int64(
                Statement,
                3);
        OutTerritory.ControlState =
            FName(
                *TerritoryColumnText(
                    Statement,
                    4));
    }
    else if (StepResult != SQLITE_DONE)
    {
        OutError =
            LastError(
                TEXT("Read territory"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertDomainCore(
    const FOGDomainCoreRecord& Core,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!Core.CoreId.IsValid() ||
        !Core.TerritoryId.IsValid() ||
        static_cast<uint8>(Core.Lifecycle) > static_cast<uint8>(EOGDomainCoreLifecycle::Absorbed) ||
        !Core.CurrentDurability.HasValidExactEncoding() ||
        !Core.MaxDurability.HasValidExactEncoding() ||
        Core.CurrentDurability.GetSign() < 0 ||
        Core.MaxDurability.GetSign() < 0 ||
        FOGLargeNumber::Compare(
            Core.CurrentDurability,
            Core.MaxDurability) > 0)
    {
        OutError = TEXT("Domain Core record is invalid.");
        return false;
    }

    if (Core.Lifecycle == EOGDomainCoreLifecycle::Broken)
    {
        if (!Core.CurrentDurability.IsZero() ||
            Core.ControllerRulerId.IsValid())
        {
            OutError =
                TEXT("A broken Domain Core must have zero durability and no active controller.");
            return false;
        }
    }

    if (Core.Lifecycle == EOGDomainCoreLifecycle::Absorbed &&
        Core.ControllerRulerId.IsValid())
    {
        OutError =
            TEXT("An absorbed Domain Core cannot retain an active controller.");
        return false;
    }

    // Normalize legacy authored scientific pairs without discarding retained
    // exact digits. Validate the same codec used by the reader before writing.
    FOGLargeNumber Current = Core.CurrentDurability;
    FOGLargeNumber Maximum = Core.MaxDurability;
    Current.Normalize();
    Maximum.Normalize();
    FOGLargeNumber DecodedCurrent, DecodedMaximum;
    const FString CurrentText = Current.ToExactString();
    const FString MaximumText = Maximum.ToExactString();
    if (!FOGLargeNumber::TryParseExactString(CurrentText, DecodedCurrent) ||
        !FOGLargeNumber::TryParseExactString(MaximumText, DecodedMaximum) ||
        !(DecodedCurrent == Current) || !(DecodedMaximum == Maximum))
    {
        OutError = TEXT("Domain Core durability cannot be encoded canonically.");
        return false;
    }

    TSet<FOGContentId> AspectIds;
    for (const FOGDomainCoreAspect& Aspect :
         Core.Aspects)
    {
        if (!Aspect.AspectId.IsValid() ||
            Aspect.Grade < 0 ||
            AspectIds.Contains(
                Aspect.AspectId))
        {
            OutError =
                TEXT("Domain Core contains invalid or duplicate Aspects.");
            return false;
        }

        AspectIds.Add(
            Aspect.AspectId);
    }

    // The entity revision, exact Core state, Aspects and Concept projections
    // are one mutation, including when a parent writer handles a rejection.
    if (!BeginTransaction(OutError))
    {
        return false;
    }

    auto Fail = [this, &OutError](const FString& Error)
    {
        OutError = Error;
        FString RollbackError;
        if (!RollbackTransaction(RollbackError))
        {
            OutError += TEXT(" | Rollback error: ") + RollbackError;
        }
        return false;
    };

    FString EntityError;
    if (!UpsertEntity(
            Core.CoreId,
            TEXT("domain_core"),
            CreatedWorldTick,
            TEXT("{}"),
            EntityError))
    {
        return Fail(EntityError);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO domain_cores("
        "core_entity_id, territory_entity_id, controller_ruler_entity_id, lifecycle, "
        "durability_sig, durability_exp, max_durability_sig, max_durability_exp, "
        "durability_exact, max_durability_exact"
        ") VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(core_entity_id) DO UPDATE SET "
        "territory_entity_id = excluded.territory_entity_id, "
        "controller_ruler_entity_id = excluded.controller_ruler_entity_id, "
        "lifecycle = excluded.lifecycle, "
        "durability_sig = excluded.durability_sig, "
        "durability_exp = excluded.durability_exp, "
        "max_durability_sig = excluded.max_durability_sig, "
        "max_durability_exp = excluded.max_durability_exp, "
        "durability_exact = excluded.durability_exact, "
        "max_durability_exact = excluded.max_durability_exact "
        "WHERE domain_cores.territory_entity_id IS excluded.territory_entity_id OR NOT EXISTS("
        "SELECT 1 FROM territory_domain_state WHERE active_core_entity_id = domain_cores.core_entity_id"
        ");";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(
                TEXT("Prepare Domain Core upsert")));
    }

    const bool bBound =
        BindTerritoryText(
            Statement,
            1,
            Core.CoreId.ToString()) &&
        BindTerritoryText(
            Statement,
            2,
            Core.TerritoryId.ToString()) &&
        BindOptionalTerritoryEntityId(
            Statement,
            3,
            Core.ControllerRulerId) &&
        sqlite3_bind_int(
            Statement,
            4,
            static_cast<int32>(
                Core.Lifecycle)) ==
            SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            5,
            Current.Significand) ==
            SQLITE_OK &&
        sqlite3_bind_int(
            Statement,
            6,
            Current.Exponent10) ==
            SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            7,
            Maximum.Significand) ==
            SQLITE_OK &&
        sqlite3_bind_int(
            Statement,
            8,
            Maximum.Exponent10) ==
            SQLITE_OK &&
        BindTerritoryText(Statement, 9, CurrentText) &&
        BindTerritoryText(Statement, 10, MaximumText);

    const bool bExecuted = bBound && sqlite3_step(Statement) == SQLITE_DONE;
    const bool bSucceeded = bExecuted && sqlite3_changes(Database) == 1;
    const FString SqlError = bSucceeded
        ? FString()
        : bExecuted
            ? TEXT("An active Domain heart cannot change its Core's Territory.")
            : LastError(TEXT("Upsert Domain Core"));

    sqlite3_finalize(Statement);

    if (!bSucceeded)
    {
        return Fail(SqlError);
    }

    sqlite3_stmt* DeleteStatement = nullptr;
    if (sqlite3_prepare_v2(
            Database,
            "DELETE FROM domain_core_aspects WHERE core_entity_id = ?;",
            -1,
            &DeleteStatement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(
                TEXT("Prepare Domain Core Aspect reset")));
    }

    const bool bDeleteSucceeded =
        BindTerritoryText(
            DeleteStatement,
            1,
            Core.CoreId.ToString()) &&
        sqlite3_step(DeleteStatement) ==
            SQLITE_DONE;

    const FString DeleteError =
        bDeleteSucceeded
            ? FString()
            : LastError(
                TEXT("Reset Domain Core Aspects"));

    sqlite3_finalize(DeleteStatement);

    if (!bDeleteSucceeded)
    {
        return Fail(DeleteError);
    }

    for (const FOGDomainCoreAspect& Aspect :
         Core.Aspects)
    {
        sqlite3_stmt* AspectStatement =
            nullptr;

        const char* AspectSql =
            "INSERT INTO domain_core_aspects("
            "core_entity_id, aspect_content_id, grade"
            ") VALUES(?, ?, ?);";

        if (sqlite3_prepare_v2(
                Database,
                AspectSql,
                -1,
                &AspectStatement,
                nullptr) != SQLITE_OK)
        {
            return Fail(
                LastError(
                    TEXT("Prepare Domain Core Aspect insert")));
        }

        const bool bAspectBound =
            BindTerritoryText(
                AspectStatement,
                1,
                Core.CoreId.ToString()) &&
            BindTerritoryText(
                AspectStatement,
                2,
                Aspect.AspectId.ToString()) &&
            sqlite3_bind_int(
                AspectStatement,
                3,
                Aspect.Grade) ==
                SQLITE_OK;

        const bool bAspectSucceeded =
            bAspectBound &&
            sqlite3_step(AspectStatement) ==
                SQLITE_DONE;

        const FString AspectError =
            bAspectSucceeded
                ? FString()
                : LastError(
                    TEXT("Insert Domain Core Aspect"));

        sqlite3_finalize(
            AspectStatement);

        if (!bAspectSucceeded)
        {
            return Fail(AspectError);
        }

        // Migration 0009 promotes Aspects into normalized Concepts. Keep the
        // legacy projection populated for new Cores without overwriting richer
        // fusion/synthesis provenance that may already exist.
        sqlite3_stmt* ConceptStatement = nullptr;
        const char* ConceptSql =
            "INSERT OR IGNORE INTO domain_core_concepts("
            "core_entity_id, concept_content_id, grade, "
            "origin_source_core_entity_id, synthesis_rule_content_id, state_json"
            ") VALUES(?, ?, ?, ?, NULL, '{}');";

        if (sqlite3_prepare_v2(
                Database,
                ConceptSql,
                -1,
                &ConceptStatement,
                nullptr) != SQLITE_OK)
        {
            return Fail(
                LastError(
                    TEXT("Prepare Domain Core Concept projection")));
        }

        const bool bConceptBound =
            BindTerritoryText(
                ConceptStatement,
                1,
                Core.CoreId.ToString()) &&
            BindTerritoryText(
                ConceptStatement,
                2,
                Aspect.AspectId.ToString()) &&
            sqlite3_bind_int(
                ConceptStatement,
                3,
                Aspect.Grade) == SQLITE_OK &&
            BindTerritoryText(
                ConceptStatement,
                4,
                Core.CoreId.ToString());

        const bool bConceptSucceeded =
            bConceptBound &&
            sqlite3_step(ConceptStatement) ==
                SQLITE_DONE;
        const FString ConceptError =
            bConceptSucceeded
                ? FString()
                : LastError(
                    TEXT("Project Domain Core Concept"));

        sqlite3_finalize(
            ConceptStatement);

        if (!bConceptSucceeded)
        {
            return Fail(ConceptError);
        }
    }

    if (!CommitTransaction(OutError))
    {
        return Fail(FString(OutError));
    }

    return true;
}

bool FOGSQLiteWorldStore::TryReadDomainCore(
    const FOGEntityId& CoreId,
    bool& bOutFound,
    FOGDomainCoreRecord& OutCore,
    FString& OutError) const
{
    bOutFound = false;
    OutCore = FOGDomainCoreRecord();
    OutError.Reset();

    if (!CoreId.IsValid())
    {
        OutError =
            TEXT("Domain Core ID is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT territory_entity_id, controller_ruler_entity_id, lifecycle, "
        "durability_sig, durability_exp, max_durability_sig, max_durability_exp, "
        "durability_exact, max_durability_exact, e.created_world_tick "
        "FROM domain_cores c JOIN entities e ON e.id=c.core_entity_id WHERE c.core_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare Domain Core read"));
        return false;
    }

    if (!BindTerritoryText(
            Statement,
            1,
            CoreId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind Domain Core read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 StepResult =
        sqlite3_step(Statement);

    if (StepResult == SQLITE_ROW)
    {
        const FOGEntityId TerritoryId =
            ParseTerritoryEntityId(
                TerritoryColumnText(
                    Statement,
                    0));

        if (!TerritoryId.IsValid())
        {
            OutError =
                TEXT("Stored Domain Core references an invalid territory.");
            sqlite3_finalize(Statement);
            return false;
        }

        if (!OGSQLiteExactInteger::InRange(Statement, 2, 0, static_cast<int64>(EOGDomainCoreLifecycle::Absorbed)) ||
            !OGSQLiteExactInteger::InRange(Statement, 3, 0, FOGLargeNumber::MaxSignificand) ||
            !OGSQLiteExactInteger::InRange(Statement, 4, MIN_int32, MAX_int32) ||
            !OGSQLiteExactInteger::InRange(Statement, 5, 0, FOGLargeNumber::MaxSignificand) ||
            !OGSQLiteExactInteger::InRange(Statement, 6, MIN_int32, MAX_int32) ||
            sqlite3_column_type(Statement, 7) != SQLITE_TEXT ||
            sqlite3_column_type(Statement, 8) != SQLITE_TEXT ||
            !OGSQLiteExactInteger::InRange(Statement, 9, 0, MAX_int64))
        {
            OutError = TEXT("Stored Domain Core lifecycle, durability or creation tick is invalid.");
            sqlite3_finalize(Statement);
            return false;
        }

        FOGLargeNumber ExactCurrent, ExactMaximum;
        if (!FOGLargeNumber::TryParseExactString(TerritoryColumnText(Statement, 7), ExactCurrent) ||
            !FOGLargeNumber::TryParseExactString(TerritoryColumnText(Statement, 8), ExactMaximum) ||
            ExactCurrent.Significand != sqlite3_column_int64(Statement, 3) ||
            ExactCurrent.Exponent10 != sqlite3_column_int(Statement, 4) ||
            ExactMaximum.Significand != sqlite3_column_int64(Statement, 5) ||
            ExactMaximum.Exponent10 != sqlite3_column_int(Statement, 6) ||
            ExactCurrent.GetSign() < 0 || ExactMaximum.GetSign() < 0 ||
            FOGLargeNumber::Compare(ExactCurrent, ExactMaximum) > 0)
        {
            OutError = TEXT("Stored Domain Core durability is invalid or disagrees with its projection.");
            sqlite3_finalize(Statement);
            return false;
        }
        OutCore.CoreId = CoreId;
        OutCore.CreatedWorldTick = sqlite3_column_int64(Statement, 9);
        OutCore.TerritoryId = TerritoryId;
        OutCore.ControllerRulerId = ParseTerritoryEntityId(TerritoryColumnText(Statement, 1));
        OutCore.Lifecycle = static_cast<EOGDomainCoreLifecycle>(sqlite3_column_int(Statement, 2));
        if ((OutCore.Lifecycle == EOGDomainCoreLifecycle::Broken &&
             (!ExactCurrent.IsZero() || OutCore.ControllerRulerId.IsValid())) ||
            (OutCore.Lifecycle == EOGDomainCoreLifecycle::Absorbed && OutCore.ControllerRulerId.IsValid()))
        {
            OutCore = FOGDomainCoreRecord();
            OutError = TEXT("Stored Domain Core durability disagrees with lifecycle authority.");
            sqlite3_finalize(Statement);
            return false;
        }
        OutCore.CurrentDurability = MoveTemp(ExactCurrent);
        OutCore.MaxDurability = MoveTemp(ExactMaximum);
        bOutFound = true;
    }
    else if (StepResult != SQLITE_DONE)
    {
        OutError =
            LastError(
                TEXT("Read Domain Core"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);

    if (!bOutFound)
    {
        return true;
    }

    sqlite3_stmt* AspectStatement =
        nullptr;

    const char* AspectSql =
        "SELECT aspect_content_id, grade "
        "FROM domain_core_aspects "
        "WHERE core_entity_id = ? "
        "ORDER BY aspect_content_id;";

    if (sqlite3_prepare_v2(
            Database,
            AspectSql,
            -1,
            &AspectStatement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare Domain Core Aspect read"));
        return false;
    }

    if (!BindTerritoryText(
            AspectStatement,
            1,
            CoreId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind Domain Core Aspect read"));
        sqlite3_finalize(
            AspectStatement);
        return false;
    }

    while (true)
    {
        const int32 AspectStep =
            sqlite3_step(
                AspectStatement);

        if (AspectStep == SQLITE_ROW)
        {
            FOGDomainCoreAspect Aspect;
            Aspect.AspectId =
                FOGContentId(
                    TerritoryColumnText(
                        AspectStatement,
                        0));
            Aspect.Grade =
                sqlite3_column_int(
                    AspectStatement,
                    1);

            if (!Aspect.AspectId.IsValid())
            {
                OutError =
                    TEXT("Stored Domain Core Aspect ID is invalid.");
                sqlite3_finalize(
                    AspectStatement);
                return false;
            }

            OutCore.Aspects.Add(
                MoveTemp(Aspect));
            continue;
        }

        if (AspectStep == SQLITE_DONE)
        {
            break;
        }

        OutError =
            LastError(
                TEXT("Read Domain Core Aspects"));
        sqlite3_finalize(
            AspectStatement);
        return false;
    }

    sqlite3_finalize(AspectStatement);
    return true;
}


bool FOGSQLiteWorldStore::MigrateDomainCoreDurability0015(FString& OutError)
{
    OutError.Reset();
    // Migration preserves the exact operational value of each legacy pair.
    // Previously discarded precision is not reconstructed or invented.
    struct FLegacyCore
    {
        FString Id;
        FOGLargeNumber Current;
        FOGLargeNumber Maximum;
    };
    TArray<FLegacyCore> Rows;
    sqlite3_stmt* Statement = nullptr;
    if (sqlite3_prepare_v2(Database,
        "SELECT core_entity_id, durability_sig, durability_exp, max_durability_sig, max_durability_exp FROM domain_cores;",
        -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare legacy Domain Core durability read"));
        return false;
    }
    int32 Step = SQLITE_OK;
    while ((Step = sqlite3_step(Statement)) == SQLITE_ROW)
    {
        FLegacyCore Row;
        Row.Id = TerritoryColumnText(Statement, 0);
        if (!ParseTerritoryEntityId(Row.Id).IsValid() ||
            !OGSQLiteExactInteger::InRange(Statement, 1, 0, FOGLargeNumber::MaxSignificand) ||
            !OGSQLiteExactInteger::InRange(Statement, 2, MIN_int32, MAX_int32) ||
            !OGSQLiteExactInteger::InRange(Statement, 3, 0, FOGLargeNumber::MaxSignificand) ||
            !OGSQLiteExactInteger::InRange(Statement, 4, MIN_int32, MAX_int32))
        {
            OutError = TEXT("Legacy Domain Core durability is not a valid integer projection.");
            sqlite3_finalize(Statement);
            return false;
        }
        Row.Current = FOGLargeNumber(sqlite3_column_int64(Statement, 1), sqlite3_column_int(Statement, 2));
        Row.Maximum = FOGLargeNumber(sqlite3_column_int64(Statement, 3), sqlite3_column_int(Statement, 4));
        // The old reader normalized scientific pairs. Retain that meaning;
        // fail if the result cannot be represented canonically.
        if (!Row.Current.HasValidExactEncoding() || !Row.Maximum.HasValidExactEncoding() ||
            Row.Current.GetSign() < 0 || Row.Maximum.GetSign() < 0 ||
            FOGLargeNumber::Compare(Row.Current, Row.Maximum) > 0)
        {
            OutError = TEXT("Legacy Domain Core durability is inconsistent.");
            sqlite3_finalize(Statement);
            return false;
        }
        Rows.Add(MoveTemp(Row));
    }
    if (Step != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read legacy Domain Core durability"));
        sqlite3_finalize(Statement);
        return false;
    }
    sqlite3_finalize(Statement);
    Statement = nullptr;
    if (sqlite3_prepare_v2(Database,
        "UPDATE domain_cores SET durability_sig=?, durability_exp=?, max_durability_sig=?, max_durability_exp=?, "
        "durability_exact=?, max_durability_exact=? WHERE core_entity_id=?;",
        -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare Domain Core durability migration"));
        return false;
    }
    for (const FLegacyCore& Row : Rows)
    {
        const bool bSaved = sqlite3_bind_int64(Statement, 1, Row.Current.Significand) == SQLITE_OK &&
            sqlite3_bind_int(Statement, 2, Row.Current.Exponent10) == SQLITE_OK &&
            sqlite3_bind_int64(Statement, 3, Row.Maximum.Significand) == SQLITE_OK &&
            sqlite3_bind_int(Statement, 4, Row.Maximum.Exponent10) == SQLITE_OK &&
            BindTerritoryText(Statement, 5, Row.Current.ToExactString()) &&
            BindTerritoryText(Statement, 6, Row.Maximum.ToExactString()) &&
            BindTerritoryText(Statement, 7, Row.Id) &&
            sqlite3_step(Statement) == SQLITE_DONE && sqlite3_changes(Database) == 1;
        if (!bSaved || sqlite3_reset(Statement) != SQLITE_OK ||
            sqlite3_clear_bindings(Statement) != SQLITE_OK)
        {
            OutError = LastError(TEXT("Migrate Domain Core durability"));
            sqlite3_finalize(Statement);
            return false;
        }
    }
    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ValidateDomainCoreDurability0015(FString& OutError) const
{
    OutError.Reset();
    sqlite3_stmt* Statement = nullptr;
    if (sqlite3_prepare_v2(Database, "SELECT core_entity_id FROM domain_cores;", -1,
        &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare Domain Core durability validation"));
        return false;
    }
    TArray<FOGEntityId> CoreIds;
    int32 Step = SQLITE_OK;
    while ((Step = sqlite3_step(Statement)) == SQLITE_ROW)
    {
        const FOGEntityId Id = ParseTerritoryEntityId(TerritoryColumnText(Statement, 0));
        if (!Id.IsValid())
        {
            OutError = TEXT("Stored Domain Core identity is invalid.");
            sqlite3_finalize(Statement);
            return false;
        }
        CoreIds.Add(Id);
    }
    if (Step != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read Domain Core identities for validation"));
        sqlite3_finalize(Statement);
        return false;
    }
    sqlite3_finalize(Statement);
    for (const FOGEntityId& Id : CoreIds)
    {
        bool bFound = false;
        FOGDomainCoreRecord Core;
        if (!TryReadDomainCore(Id, bFound, Core, OutError) || !bFound)
        {
            if (OutError.IsEmpty()) OutError = TEXT("Domain Core disappeared during validation.");
            return false;
        }
    }
    return true;
}

bool FOGSQLiteWorldStore::SetResourceBalance(
    const FOGEntityId& OwnerEntityId,
    const FOGContentId& ResourceId,
    int64 Amount,
    FString& OutError,
    TOptional<int64> AppliedWorldTick)
{
    OutError.Reset();

    if (!OwnerEntityId.IsValid() ||
        !ResourceId.IsValid() ||
        Amount < 0 || (AppliedWorldTick.IsSet() && AppliedWorldTick.GetValue() < 0))
    {
        OutError =
            TEXT("Resource balance requires valid IDs and a non-negative amount.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO resource_balances("
        "owner_entity_id, resource_content_id, amount, updated_world_tick"
        ") SELECT ?1, ?2, ?3, ?4 WHERE EXISTS ("
        "SELECT 1 FROM entities owner WHERE owner.id = ?1 "
        "AND typeof(owner.created_world_tick) = 'integer' AND owner.created_world_tick >= 0 "
        "AND (?4 IS NULL OR owner.created_world_tick <= ?4)) "
        "ON CONFLICT(owner_entity_id, resource_content_id) DO UPDATE SET "
        "amount = excluded.amount, "
        "updated_world_tick = COALESCE(excluded.updated_world_tick, resource_balances.updated_world_tick) "
        "WHERE resource_balances.updated_world_tick IS NULL "
        "OR (excluded.updated_world_tick IS NULL AND excluded.amount = resource_balances.amount) "
        "OR (typeof(resource_balances.updated_world_tick) = 'integer' "
        "AND excluded.updated_world_tick >= resource_balances.updated_world_tick);";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare resource balance upsert"));
        return false;
    }

    const bool bBound =
        BindTerritoryText(
            Statement,
            1,
            OwnerEntityId.ToString()) &&
        BindTerritoryText(
            Statement,
            2,
            ResourceId.ToString()) &&
        sqlite3_bind_int64(
            Statement,
            3,
            Amount) == SQLITE_OK &&
        (AppliedWorldTick.IsSet() ? sqlite3_bind_int64(Statement, 4, AppliedWorldTick.GetValue()) :
            sqlite3_bind_null(Statement, 4)) == SQLITE_OK;

    const bool bSucceeded =
        bBound &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError =
            LastError(
                TEXT("Set resource balance"));
    }

    const bool bApplied = bSucceeded && sqlite3_changes(Database) == 1;
    sqlite3_finalize(Statement);
    if (bSucceeded && !bApplied)
        OutError = TEXT("Resource update cannot predate its exact owner or replace a known balance from an earlier or unproven tick.");
    return bApplied;
}

bool FOGSQLiteWorldStore::TryReadResourceBalance(
    const FOGEntityId& OwnerEntityId,
    const FOGContentId& ResourceId,
    bool& bOutKnown,
    int64& OutAmount,
    FString& OutError,
    TOptional<int64> AsOfWorldTick) const
{
    bOutKnown = false;
    OutAmount = 0;
    OutError.Reset();

    if (!OwnerEntityId.IsValid() ||
        !ResourceId.IsValid() || (AsOfWorldTick.IsSet() && AsOfWorldTick.GetValue() < 0))
    {
        OutError =
            TEXT("Resource balance lookup requires valid IDs.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT b.amount, b.updated_world_tick, owner.created_world_tick FROM resource_balances b "
        "LEFT JOIN entities owner ON owner.id = b.owner_entity_id "
        "WHERE b.owner_entity_id = ? AND b.resource_content_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare resource balance read"));
        return false;
    }

    const bool bBound =
        BindTerritoryText(
            Statement,
            1,
            OwnerEntityId.ToString()) &&
        BindTerritoryText(
            Statement,
            2,
            ResourceId.ToString());

    if (!bBound)
    {
        OutError =
            LastError(
                TEXT("Bind resource balance read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 StepResult =
        sqlite3_step(Statement);

    if (StepResult == SQLITE_ROW)
    {
        if (!OGSQLiteExactInteger::InRange(Statement, 0, 0, MAX_int64))
        {
            OutError = TEXT("Stored resource balance is not a nonnegative exact integer.");
            sqlite3_finalize(Statement);
            return false;
        }

        if (!OGSQLiteExactInteger::InRange(Statement, 2, 0, MAX_int64))
        {
            OutError = TEXT("Stored resource balance has no exact canonical owner birth.");
            sqlite3_finalize(Statement);
            return false;
        }
        const int64 OwnerBirthTick = sqlite3_column_int64(Statement, 2);
        if (AsOfWorldTick.IsSet() && OwnerBirthTick > AsOfWorldTick.GetValue())
        {
            OutError = TEXT("Resource owner did not exist for this causal World action.");
            sqlite3_finalize(Statement);
            return false;
        }

        if (sqlite3_column_type(Statement, 1) != SQLITE_NULL)
        {
            if (!OGSQLiteExactInteger::InRange(Statement, 1, 0, MAX_int64))
            {
                OutError = TEXT("Stored resource balance timing is invalid.");
                sqlite3_finalize(Statement);
                return false;
            }
            const int64 LatestWorldTick = sqlite3_column_int64(Statement, 1);
            if (LatestWorldTick < OwnerBirthTick)
            {
                OutError = TEXT("Stored resource balance predates its canonical owner.");
                sqlite3_finalize(Statement);
                return false;
            }
            if (AsOfWorldTick.IsSet() && LatestWorldTick > AsOfWorldTick.GetValue())
            {
                // Latest-value rows are not historical balance snapshots.
                OutError = TEXT("The available resource balance is newer than this causal World action.");
                sqlite3_finalize(Statement);
                return false;
            }
        }
        bOutKnown = true;
        OutAmount =
            sqlite3_column_int64(
                Statement,
                0);
    }
    else if (StepResult != SQLITE_DONE)
    {
        OutError =
            LastError(
                TEXT("Read resource balance"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ValidateResourceWalletTimeline0019(FString& OutError) const
{
    sqlite3_stmt* Statement = nullptr;
    const char* Sql = "SELECT 1 FROM resource_balances WHERE updated_world_tick IS NOT NULL "
        "AND (typeof(updated_world_tick) <> 'integer' OR updated_world_tick < 0) LIMIT 1;";
    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Validate resource wallet timeline"));
        return false;
    }
    const int32 Result = sqlite3_step(Statement);
    sqlite3_finalize(Statement);
    if (Result == SQLITE_DONE) return true;
    OutError = TEXT("Resource wallet timeline contains invalid canonical ticks.");
    return false;
}

bool FOGSQLiteWorldStore::UpsertProject(
    const FOGProjectRecord& Project,
    int64 CreatedWorldTick,
    FString& OutError,
    const FOGProjectWriteAuthority* Authority)
{
    OutError.Reset();

    if (!Project.ProjectId.IsValid() ||
        !Project.OwnerEntityId.IsValid() ||
        !Project.LocationId.IsValid() ||
        !Project.ProjectTypeId.IsValid() ||
        CreatedWorldTick < 0 || Project.StartWorldTick < CreatedWorldTick ||
        Project.ResolveWorldTick <
            Project.StartWorldTick ||
        Project.ProgressBps < 0 ||
        Project.ProgressBps > 10000)
    {
        OutError = TEXT("Project record is invalid.");
        return false;
    }

    if (Authority && !IsWriteTransactionActive())
    { OutError = TEXT("Authored Project header changes require their originating World transaction."); return false; }
    // Project identity/envelope and typed progress form one canonical
    // update, including when a narrative or strategic caller owns the outer scope.
    if (!BeginTransaction(OutError))
    {
        return false;
    }

    auto Fail = [this, &OutError](const FString& Error)
    {
        OutError = Error;
        FString RollbackError;
        if (!RollbackTransaction(RollbackError))
            OutError += TEXT(" | Rollback error: ") + RollbackError;
        return false;
    };

    FOGProjectRecord Prior;
    bool bProjectFound = false, bRequiresOwner = false;
    if (!TryReadProject(Project.ProjectId, bProjectFound, Prior, OutError) ||
        (bProjectFound && !RequiresOwnedProjectExecution(Prior, bRequiresOwner, OutError)))
        return Fail(FString(OutError));
    if (bRequiresOwner)
    {
        if (!Authority)
            return Fail(TEXT("Installed Project headers can only be updated by their owning execution."));
        if (Project.OwnerEntityId != Prior.OwnerEntityId || Project.LocationId != Prior.LocationId ||
            Project.ProjectTypeId != Prior.ProjectTypeId || Project.StartWorldTick != Prior.StartWorldTick ||
            Project.ResolveWorldTick != Prior.ResolveWorldTick || Project.PayloadJson != Prior.PayloadJson)
            return Fail(TEXT("An issued installed Project cannot rewrite its origin, site, contract or deadline."));
    }

    FString EntityError, ExistingState;
    bool bExisting = false;
    FName ExistingKind;
    int64 ExistingRevision = 0;
    if (!TryReadEntity(Project.ProjectId, bExisting, ExistingKind, ExistingState, ExistingRevision, EntityError))
        return Fail(EntityError);
    if (bExisting && ExistingKind != TEXT("project"))
        return Fail(TEXT("A Project cannot replace an unrelated canonical entity."));
    if (!UpsertEntity(
            Project.ProjectId,
            TEXT("project"),
            CreatedWorldTick,
            bExisting ? ExistingState : TEXT("{}"),
            EntityError))
    {
        return Fail(EntityError);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO projects("
        "project_entity_id, owner_entity_id, location_entity_id, "
        "project_type_content_id, status, start_world_tick, resolve_world_tick, "
        "progress_bps, payload_json"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9 "
        "WHERE EXISTS (SELECT 1 FROM entities owner JOIN locations site ON site.location_entity_id = ?3 "
        "JOIN entities place ON place.id = site.location_entity_id WHERE owner.id = ?2 "
        "AND typeof(owner.created_world_tick) = 'integer' AND owner.created_world_tick BETWEEN 0 AND ?6 "
        "AND typeof(place.created_world_tick) = 'integer' AND place.created_world_tick BETWEEN 0 AND ?6) "
        "ON CONFLICT(project_entity_id) DO UPDATE SET "
        "location_entity_id = excluded.location_entity_id, "
        "project_type_content_id = excluded.project_type_content_id, "
        "status = excluded.status, "
        "start_world_tick = excluded.start_world_tick, "
        "resolve_world_tick = excluded.resolve_world_tick, "
        "progress_bps = excluded.progress_bps, "
        "payload_json = excluded.payload_json "
        "WHERE projects.owner_entity_id = excluded.owner_entity_id "
        "AND ((projects.start_world_tick = excluded.start_world_tick "
        "AND projects.resolve_world_tick = excluded.resolve_world_tick "
        "AND projects.location_entity_id = excluded.location_entity_id "
        "AND projects.project_type_content_id = excluded.project_type_content_id) "
        "OR NOT EXISTS (SELECT 1 FROM project_phases p WHERE p.project_entity_id = projects.project_entity_id "
        "AND (p.start_world_tick < excluded.start_world_tick OR p.resolve_world_tick > excluded.resolve_world_tick "
        "OR projects.location_entity_id <> excluded.location_entity_id "
        "OR projects.project_type_content_id <> excluded.project_type_content_id)));";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(
                TEXT("Prepare project upsert")));
    }

    const bool bBound =
        BindTerritoryText(
            Statement,
            1,
            Project.ProjectId.ToString()) &&
        BindTerritoryText(
            Statement,
            2,
            Project.OwnerEntityId.ToString()) &&
        BindTerritoryText(
            Statement,
            3,
            Project.LocationId.ToString()) &&
        BindTerritoryText(
            Statement,
            4,
            Project.ProjectTypeId.ToString()) &&
        sqlite3_bind_int(
            Statement,
            5,
            static_cast<int32>(
                Project.Status)) ==
            SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            6,
            Project.StartWorldTick) ==
            SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            7,
            Project.ResolveWorldTick) ==
            SQLITE_OK &&
        sqlite3_bind_int(
            Statement,
            8,
            Project.ProgressBps) ==
            SQLITE_OK &&
        BindTerritoryText(
            Statement,
            9,
            Project.PayloadJson.IsEmpty()
                ? TEXT("{}")
                : Project.PayloadJson);

    const bool bSucceeded =
        bBound &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    const FString SqlError =
        bSucceeded
            ? FString()
            : LastError(
                TEXT("Upsert project"));

    const bool bApplied = bSucceeded && sqlite3_changes(Database) == 1;
    sqlite3_finalize(Statement);

    if (!bSucceeded)
    {
        return Fail(SqlError);
    }

    if (!bApplied)
        return Fail(TEXT("Project write would predate its owner/site, reassign ownership or contradict retained phases."));
    if (!CommitTransaction(OutError))
        return Fail(FString(OutError));

    return true;
}

bool FOGSQLiteWorldStore::TryReadProject(
    const FOGEntityId& ProjectId,
    bool& bOutFound,
    FOGProjectRecord& OutProject,
    FString& OutError) const
{
    bOutFound = false;
    OutProject = FOGProjectRecord();
    OutError.Reset();

    if (!ProjectId.IsValid())
    {
        OutError =
            TEXT("Project ID is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT owner_entity_id, location_entity_id, project_type_content_id, "
        "status, start_world_tick, resolve_world_tick, progress_bps, payload_json "
        "FROM projects WHERE project_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare project read"));
        return false;
    }

    if (!BindTerritoryText(
            Statement,
            1,
            ProjectId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind project read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 StepResult =
        sqlite3_step(Statement);

    if (StepResult == SQLITE_ROW)
    {
        const FOGEntityId Owner =
            ParseTerritoryEntityId(
                TerritoryColumnText(
                    Statement,
                    0));

        const FOGEntityId Location =
            ParseTerritoryEntityId(
                TerritoryColumnText(
                    Statement,
                    1));

        FOGContentId ProjectType(
            TerritoryColumnText(
                Statement,
                2));

        if (!Owner.IsValid() ||
            !Location.IsValid() ||
            !ProjectType.IsValid())
        {
            OutError =
                TEXT("Stored project contains invalid IDs.");
            sqlite3_finalize(Statement);
            return false;
        }

        if (!OGSQLiteExactInteger::InRange(Statement, 3, 0, static_cast<int64>(EOGProjectStatus::Cancelled)) ||
            !OGSQLiteExactInteger::IsExact(Statement, 4) ||
            !OGSQLiteExactInteger::IsExact(Statement, 5) ||
            !OGSQLiteExactInteger::InRange(Statement, 6, 0, 10000))
        {
            OutError = TEXT("Stored project contains invalid status, clock or progress.");
            sqlite3_finalize(Statement);
            return false;
        }
        if (sqlite3_column_int64(Statement, 5) < sqlite3_column_int64(Statement, 4))
        {
            OutError = TEXT("Stored project resolution precedes its start.");
            sqlite3_finalize(Statement);
            return false;
        }

        bOutFound = true;
        OutProject.ProjectId =
            ProjectId;
        OutProject.OwnerEntityId =
            Owner;
        OutProject.LocationId =
            Location;
        OutProject.ProjectTypeId =
            MoveTemp(ProjectType);
        OutProject.Status =
            static_cast<EOGProjectStatus>(
                sqlite3_column_int(
                    Statement,
                    3));
        OutProject.StartWorldTick =
            sqlite3_column_int64(
                Statement,
                4);
        OutProject.ResolveWorldTick =
            sqlite3_column_int64(
                Statement,
                5);
        OutProject.ProgressBps =
            sqlite3_column_int(
                Statement,
                6);
        OutProject.PayloadJson =
            TerritoryColumnText(
                Statement,
                7);
    }
    else if (StepResult != SQLITE_DONE)
    {
        OutError =
            LastError(
                TEXT("Read project"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}
