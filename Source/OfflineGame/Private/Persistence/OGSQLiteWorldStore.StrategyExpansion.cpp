#include "Persistence/OGSQLiteWorldStore.h"
#include "World/OGProjectPhasePlan.h"
#include "Persistence/OGSQLiteExactInteger.h"

#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "sqlite/sqlite3.h"

namespace
{
bool BindExpansionText(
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

FString ExpansionColumnText(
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

FOGEntityId ParseExpansionEntityId(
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

bool BindOptionalExpansionEntityId(
    sqlite3_stmt* Statement,
    int32 Index,
    const FOGEntityId& EntityId)
{
    return EntityId.IsValid()
        ? BindExpansionText(
            Statement,
            Index,
            EntityId.ToString())
        : sqlite3_bind_null(
            Statement,
            Index) == SQLITE_OK;
}

bool BindOptionalExpansionTick(
    sqlite3_stmt* Statement,
    int32 Index,
    bool bHasTick,
    int64 Tick)
{
    return bHasTick
        ? sqlite3_bind_int64(
            Statement,
            Index,
            Tick) == SQLITE_OK
        : sqlite3_bind_null(
            Statement,
            Index) == SQLITE_OK;
}

bool ReadExpansionCount(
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
            TEXT("Failed to prepare strategy migration validation query.");
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step != SQLITE_ROW)
    {
        OutError =
            TEXT("Failed to execute strategy migration validation query.");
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

bool CheckWarEntityKind(FOGSQLiteWorldStore& Store, const FOGEntityId& Id, FName ExpectedKind, FString& OutError)
{
    bool bFound = false;
    FName ExistingKind;
    FString ExistingState;
    int64 Revision = 0;
    if (!Store.TryReadEntity(Id, bFound, ExistingKind, ExistingState, Revision, OutError))
    {
        return false;
    }
    if (bFound && ExistingKind != ExpectedKind)
    {
        OutError = TEXT("War record cannot reuse an entity ID of another kind.");
        return false;
    }
    return true;
}
}

bool FOGSQLiteWorldStore::UpsertDispatchObjective(
    const FOGDispatchObjectiveRecord& Objective,
    FString& OutError)
{
    OutError.Reset();

    if (!Objective.DispatchId.IsValid() ||
        !Objective.ObjectiveId.IsValid())
    {
        OutError =
            TEXT("Dispatch objective is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO dispatch_objectives("
        "dispatch_entity_id, objective_content_id, priority, mandatory, target_entity_id, state_json"
        ") VALUES(?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(dispatch_entity_id, objective_content_id) DO UPDATE SET "
        "state_json = excluded.state_json "
        "WHERE typeof(dispatch_objectives.priority) = 'integer' "
        "AND typeof(dispatch_objectives.mandatory) = 'integer' "
        "AND dispatch_objectives.priority = excluded.priority "
        "AND dispatch_objectives.mandatory = excluded.mandatory "
        "AND dispatch_objectives.target_entity_id IS excluded.target_entity_id "
        "AND dispatch_objectives.state_json = excluded.state_json;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare dispatch objective upsert"));
        return false;
    }

    const bool bSucceeded =
        BindExpansionText(
            Statement,
            1,
            Objective.DispatchId.ToString()) &&
        BindExpansionText(
            Statement,
            2,
            Objective.ObjectiveId.ToString()) &&
        sqlite3_bind_int(
            Statement,
            3,
            Objective.Priority) == SQLITE_OK &&
        sqlite3_bind_int(
            Statement,
            4,
            Objective.bMandatory ? 1 : 0) == SQLITE_OK &&
        BindOptionalExpansionEntityId(
            Statement,
            5,
            Objective.TargetEntityId) &&
        BindExpansionText(
            Statement,
            6,
            Objective.StateJson.IsEmpty()
                ? TEXT("{}")
                : Objective.StateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError =
            LastError(TEXT("Upsert dispatch objective"));
    }

    const bool bAccepted = bSucceeded && sqlite3_changes(Database) == 1;
    if (bSucceeded && !bAccepted)
        OutError = TEXT("An admitted Dispatch objective cannot be rewritten.");
    sqlite3_finalize(Statement);
    return bAccepted;
}

bool FOGSQLiteWorldStore::ListDispatchObjectives(
    const FOGEntityId& DispatchId,
    TArray<FOGDispatchObjectiveRecord>& OutObjectives,
    FString& OutError) const
{
    OutObjectives.Reset();
    OutError.Reset();

    if (!DispatchId.IsValid())
    {
        OutError =
            TEXT("Dispatch objective list requires a valid Dispatch ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT objective_content_id, priority, mandatory, target_entity_id, state_json "
        "FROM dispatch_objectives WHERE dispatch_entity_id = ? "
        "ORDER BY mandatory DESC, priority DESC, objective_content_id ASC;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare dispatch objective list"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            DispatchId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind dispatch objective list"));
        sqlite3_finalize(Statement);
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
                LastError(TEXT("Read dispatch objective list"));
            sqlite3_finalize(Statement);
            OutObjectives.Reset();
            return false;
        }

        if (!OGSQLiteExactInteger::InRange(Statement, 1, MIN_int32, MAX_int32) ||
            !OGSQLiteExactInteger::InRange(Statement, 2, 0, 1))
        {
            OutError = TEXT("Stored Dispatch objective has noncanonical priority or mandatory flag.");
            sqlite3_finalize(Statement);
            OutObjectives.Reset();
            return false;
        }
        FOGDispatchObjectiveRecord Objective;
        Objective.DispatchId =
            DispatchId;
        Objective.ObjectiveId =
            FOGContentId(
                ExpansionColumnText(
                    Statement,
                    0));
        Objective.Priority =
            sqlite3_column_int(
                Statement,
                1);
        Objective.bMandatory =
            sqlite3_column_int(
                Statement,
                2) != 0;
        Objective.TargetEntityId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    3));
        Objective.StateJson =
            ExpansionColumnText(
                Statement,
                4);

        if (!Objective.ObjectiveId.IsValid() ||
            (sqlite3_column_type(Statement, 3) != SQLITE_NULL && !Objective.TargetEntityId.IsValid()))
        {
            OutError =
                TEXT("Stored Dispatch objective has invalid content or target identity.");
            sqlite3_finalize(Statement);
            OutObjectives.Reset();
            return false;
        }

        OutObjectives.Add(
            MoveTemp(Objective));
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertDispatchConstraint(
    const FOGDispatchConstraintRecord& Constraint,
    FString& OutError)
{
    OutError.Reset();

    if (!Constraint.DispatchId.IsValid() ||
        !Constraint.ConstraintId.IsValid())
    {
        OutError =
            TEXT("Dispatch constraint is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO dispatch_constraints("
        "dispatch_entity_id, constraint_content_id, state_json"
        ") VALUES(?, ?, ?) "
        "ON CONFLICT(dispatch_entity_id, constraint_content_id) DO UPDATE SET "
        "state_json = excluded.state_json "
        "WHERE dispatch_constraints.state_json = excluded.state_json;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare dispatch constraint upsert"));
        return false;
    }

    const bool bSucceeded =
        BindExpansionText(
            Statement,
            1,
            Constraint.DispatchId.ToString()) &&
        BindExpansionText(
            Statement,
            2,
            Constraint.ConstraintId.ToString()) &&
        BindExpansionText(
            Statement,
            3,
            Constraint.StateJson.IsEmpty()
                ? TEXT("{}")
                : Constraint.StateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError =
            LastError(TEXT("Upsert dispatch constraint"));
    }

    const bool bAccepted = bSucceeded && sqlite3_changes(Database) == 1;
    if (bSucceeded && !bAccepted)
        OutError = TEXT("An admitted Dispatch constraint cannot be rewritten.");
    sqlite3_finalize(Statement);
    return bAccepted;
}

bool FOGSQLiteWorldStore::ListDispatchConstraints(
    const FOGEntityId& DispatchId,
    TArray<FOGDispatchConstraintRecord>& OutConstraints,
    FString& OutError) const
{
    OutConstraints.Reset();
    OutError.Reset();

    if (!DispatchId.IsValid())
    {
        OutError =
            TEXT("Dispatch constraint list requires a valid Dispatch ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT constraint_content_id, state_json "
        "FROM dispatch_constraints WHERE dispatch_entity_id = ? "
        "ORDER BY constraint_content_id ASC;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare dispatch constraint list"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            DispatchId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind dispatch constraint list"));
        sqlite3_finalize(Statement);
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
                LastError(TEXT("Read dispatch constraint list"));
            sqlite3_finalize(Statement);
            OutConstraints.Reset();
            return false;
        }

        FOGDispatchConstraintRecord Constraint;
        Constraint.DispatchId =
            DispatchId;
        Constraint.ConstraintId =
            FOGContentId(
                ExpansionColumnText(
                    Statement,
                    0));
        Constraint.StateJson =
            ExpansionColumnText(
                Statement,
                1);

        if (!Constraint.ConstraintId.IsValid())
        {
            OutError =
                TEXT("Stored Dispatch constraint has an invalid content ID.");
            sqlite3_finalize(Statement);
            OutConstraints.Reset();
            return false;
        }

        OutConstraints.Add(
            MoveTemp(Constraint));
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertArmyCapability(
    const FOGArmyCapabilityRecord& Capability,
    FString& OutError)
{
    OutError.Reset();

    if (!Capability.ArmyId.IsValid() ||
        !Capability.CapabilityId.IsValid())
    {
        OutError =
            TEXT("Army capability is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO army_capabilities("
        "army_entity_id, capability_content_id, magnitude_sig, magnitude_exp, state_json"
        ") VALUES(?, ?, ?, ?, ?) "
        "ON CONFLICT(army_entity_id, capability_content_id) DO UPDATE SET "
        "magnitude_sig = excluded.magnitude_sig, magnitude_exp = excluded.magnitude_exp, "
        "state_json = excluded.state_json;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Army capability upsert"));
        return false;
    }

    const bool bSucceeded =
        BindExpansionText(
            Statement,
            1,
            Capability.ArmyId.ToString()) &&
        BindExpansionText(
            Statement,
            2,
            Capability.CapabilityId.ToString()) &&
        sqlite3_bind_int64(
            Statement,
            3,
            Capability.Magnitude.Significand) == SQLITE_OK &&
        sqlite3_bind_int(
            Statement,
            4,
            Capability.Magnitude.Exponent10) == SQLITE_OK &&
        BindExpansionText(
            Statement,
            5,
            Capability.StateJson.IsEmpty()
                ? TEXT("{}")
                : Capability.StateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError =
            LastError(TEXT("Upsert Army capability"));
    }

    sqlite3_finalize(Statement);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::ListArmyCapabilities(
    const FOGEntityId& ArmyId,
    TArray<FOGArmyCapabilityRecord>& OutCapabilities,
    FString& OutError) const
{
    OutCapabilities.Reset();
    OutError.Reset();

    if (!ArmyId.IsValid())
    {
        OutError =
            TEXT("Army capability list requires a valid Army ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT capability_content_id, magnitude_sig, magnitude_exp, state_json "
        "FROM army_capabilities WHERE army_entity_id = ? "
        "ORDER BY capability_content_id ASC;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Army capability list"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            ArmyId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Army capability list"));
        sqlite3_finalize(Statement);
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
                LastError(TEXT("Read Army capability list"));
            sqlite3_finalize(Statement);
            OutCapabilities.Reset();
            return false;
        }

        FOGArmyCapabilityRecord Capability;
        Capability.ArmyId =
            ArmyId;
        Capability.CapabilityId =
            FOGContentId(
                ExpansionColumnText(
                    Statement,
                    0));
        Capability.Magnitude =
            FOGLargeNumber(
                sqlite3_column_int64(
                    Statement,
                    1),
                sqlite3_column_int(
                    Statement,
                    2));
        Capability.StateJson =
            ExpansionColumnText(
                Statement,
                3);

        if (!Capability.CapabilityId.IsValid())
        {
            OutError =
                TEXT("Stored Army capability has an invalid content ID.");
            sqlite3_finalize(Statement);
            OutCapabilities.Reset();
            return false;
        }

        OutCapabilities.Add(
            MoveTemp(Capability));
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertWarFront(
    const FOGWarFrontRecord& Front,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!Front.FrontId.IsValid() ||
        !Front.WarId.IsValid() ||
        (!Front.LocationId.IsValid() && !Front.RealityId.IsValid()) ||
        Front.State.IsNone() ||
        CreatedWorldTick < 0 || Front.StartWorldTick < CreatedWorldTick ||
        (Front.bHasEndWorldTick &&
         Front.EndWorldTick <
             Front.StartWorldTick))
    {
        OutError =
            TEXT("War front is invalid.");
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
    bool bWarFound = false;
    FOGWarRecord War;
    if (!TryReadWar(Front.WarId, bWarFound, War, Error))
    {
        return Fail(Error);
    }
    if (!bWarFound || Front.StartWorldTick < War.StartWorldTick ||
        (War.Status != EOGWarStatus::Active && Front.StartWorldTick > War.EndWorldTick))
    {
        return Fail(TEXT("War front must start within its parent War chronology."));
    }
    if (!CheckWarEntityKind(*this, Front.FrontId, FName(TEXT("war_front")), Error) ||
        !UpsertEntity(
            Front.FrontId,
            FName(TEXT("war_front")),
            CreatedWorldTick,
            TEXT("{}"),
            Error))
    {
        return Fail(Error);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO war_fronts("
        "front_entity_id, war_entity_id, location_entity_id, reality_entity_id, "
        "state, start_world_tick, end_world_tick, state_json"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8 "
        "WHERE EXISTS(SELECT 1 FROM war_fronts retained WHERE retained.front_entity_id = ?1) "
        "OR ((?3 IS NULL OR EXISTS (SELECT 1 FROM locations l JOIN entities place ON place.id = l.location_entity_id "
        "WHERE l.location_entity_id = ?3 AND typeof(place.created_world_tick) = 'integer' "
        "AND place.created_world_tick BETWEEN 0 AND ?6)) "
        "AND (?4 IS NULL OR EXISTS (SELECT 1 FROM reality_nodes r JOIN entities node ON node.id = r.reality_entity_id "
        "WHERE r.reality_entity_id = ?4 AND typeof(node.created_world_tick) = 'integer' "
        "AND node.created_world_tick BETWEEN 0 AND ?6))) "
        "ON CONFLICT(front_entity_id) DO UPDATE SET "
        "war_entity_id = excluded.war_entity_id, "
        "location_entity_id = excluded.location_entity_id, "
        "reality_entity_id = excluded.reality_entity_id, "
        "state = excluded.state, start_world_tick = excluded.start_world_tick, "
        "end_world_tick = excluded.end_world_tick, state_json = excluded.state_json;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(TEXT("Prepare War front upsert")));
    }

    const bool bSucceeded =
        BindExpansionText(
            Statement,
            1,
            Front.FrontId.ToString()) &&
        BindExpansionText(
            Statement,
            2,
            Front.WarId.ToString()) &&
        BindOptionalExpansionEntityId(
            Statement,
            3,
            Front.LocationId) &&
        BindOptionalExpansionEntityId(
            Statement,
            4,
            Front.RealityId) &&
        BindExpansionText(
            Statement,
            5,
            Front.State.ToString()) &&
        sqlite3_bind_int64(
            Statement,
            6,
            Front.StartWorldTick) == SQLITE_OK &&
        BindOptionalExpansionTick(
            Statement,
            7,
            Front.bHasEndWorldTick,
            Front.EndWorldTick) &&
        BindExpansionText(
            Statement,
            8,
            Front.StateJson.IsEmpty()
                ? TEXT("{}")
                : Front.StateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    const bool bApplied = bSucceeded && sqlite3_changes(Database) == 1;
    const FString SqlError = bApplied ? FString() :
        (bSucceeded ? TEXT("New War fronts require their exact Location or Reality to exist at the opening tick.") :
            LastError(TEXT("Upsert War front")));
    sqlite3_finalize(Statement);

    if (!bApplied)
    {
        return Fail(SqlError);
    }

    if (!CommitTransaction(OutError))
    {
        FString RollbackError;
        RollbackTransaction(
            RollbackError);
        return false;
    }

    return true;
}

bool FOGSQLiteWorldStore::TryReadWarFront(
    const FOGEntityId& FrontId,
    bool& bOutFound,
    FOGWarFrontRecord& OutFront,
    FString& OutError) const
{
    bOutFound = false;
    OutFront =
        FOGWarFrontRecord();
    OutError.Reset();

    if (!FrontId.IsValid())
    {
        OutError =
            TEXT("War front lookup requires a valid ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT war_entity_id, location_entity_id, reality_entity_id, state, "
        "start_world_tick, end_world_tick, state_json "
        "FROM war_fronts WHERE front_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare War front read"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            FrontId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind War front read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        bOutFound = true;
        OutFront.FrontId =
            FrontId;
        OutFront.WarId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    0));
        OutFront.LocationId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    1));
        OutFront.RealityId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    2));
        OutFront.State =
            FName(*ExpansionColumnText(
                Statement,
                3));
        OutFront.StartWorldTick =
            sqlite3_column_int64(
                Statement,
                4);

        if (sqlite3_column_type(
                Statement,
                5) != SQLITE_NULL)
        {
            OutFront.bHasEndWorldTick =
                true;
            OutFront.EndWorldTick =
                sqlite3_column_int64(
                    Statement,
                    5);
        }

        OutFront.StateJson =
            ExpansionColumnText(
                Statement,
                6);

        if (!OutFront.WarId.IsValid() ||
            OutFront.State.IsNone())
        {
            OutError =
                TEXT("Stored War front is invalid.");
            sqlite3_finalize(Statement);
            return false;
        }
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(TEXT("Read War front"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListWarFronts(
    const FOGEntityId& WarId,
    TArray<FOGWarFrontRecord>& OutFronts,
    FString& OutError) const
{
    OutFronts.Reset();
    OutError.Reset();

    if (!WarId.IsValid())
    {
        OutError =
            TEXT("War front list requires a valid War ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT front_entity_id FROM war_fronts "
        "WHERE war_entity_id = ? ORDER BY start_world_tick, front_entity_id;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare War front list"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            WarId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind War front list"));
        sqlite3_finalize(Statement);
        return false;
    }

    TArray<FOGEntityId> FrontIds;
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
                LastError(TEXT("Read War front list"));
            sqlite3_finalize(Statement);
            return false;
        }

        const FOGEntityId FrontId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    0));

        if (!FrontId.IsValid())
        {
            OutError =
                TEXT("Stored War front list contains invalid ID.");
            sqlite3_finalize(Statement);
            return false;
        }

        FrontIds.Add(FrontId);
    }

    sqlite3_finalize(Statement);

    for (const FOGEntityId& FrontId :
         FrontIds)
    {
        bool bFound = false;
        FOGWarFrontRecord Front;
        if (!TryReadWarFront(
                FrontId,
                bFound,
                Front,
                OutError) ||
            !bFound)
        {
            if (OutError.IsEmpty())
            {
                OutError =
                    TEXT("War front disappeared during list read.");
            }
            OutFronts.Reset();
            return false;
        }

        OutFronts.Add(
            MoveTemp(Front));
    }

    return true;
}

bool FOGSQLiteWorldStore::UpsertWarObjective(
    const FOGWarObjectiveRecord& Objective,
    FString& OutError)
{
    OutError.Reset();

    if (!Objective.WarId.IsValid() ||
        !Objective.ObjectiveId.IsValid() ||
        Objective.Status.IsNone())
    {
        OutError =
            TEXT("War objective is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO war_objectives("
        "war_entity_id, front_entity_id, objective_content_id, target_entity_id, "
        "priority, status, state_json"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6, ?7 "
        "WHERE EXISTS (SELECT 1 FROM wars w WHERE w.war_entity_id = ?1 "
        "AND (w.status = 0 OR EXISTS (SELECT 1 FROM war_objectives o "
        "WHERE o.war_entity_id = ?1 AND o.front_entity_id = ?2 AND o.objective_content_id = ?3 "
        "AND o.target_entity_id IS ?4 AND o.priority = ?5 AND o.status = ?6 "
        "AND o.state_json = ?7))) "
        "ON CONFLICT(war_entity_id, front_entity_id, objective_content_id) DO UPDATE SET "
        "target_entity_id = excluded.target_entity_id, priority = excluded.priority, "
        "status = excluded.status, state_json = excluded.state_json "
        "WHERE EXISTS (SELECT 1 FROM wars w WHERE w.war_entity_id = ?1 AND w.status = 0) "
        "OR (war_objectives.target_entity_id IS excluded.target_entity_id "
        "AND war_objectives.priority = excluded.priority "
        "AND war_objectives.status = excluded.status "
        "AND war_objectives.state_json = excluded.state_json);";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare War objective upsert"));
        return false;
    }

    const bool bSucceeded =
        BindExpansionText(
            Statement,
            1,
            Objective.WarId.ToString()) &&
        BindExpansionText(
            Statement,
            2,
            Objective.FrontId.IsValid()
                ? Objective.FrontId.ToString()
                : FString()) &&
        BindExpansionText(
            Statement,
            3,
            Objective.ObjectiveId.ToString()) &&
        BindOptionalExpansionEntityId(
            Statement,
            4,
            Objective.TargetEntityId) &&
        sqlite3_bind_int(
            Statement,
            5,
            Objective.Priority) == SQLITE_OK &&
        BindExpansionText(
            Statement,
            6,
            Objective.Status.ToString()) &&
        BindExpansionText(
            Statement,
            7,
            Objective.StateJson.IsEmpty()
                ? TEXT("{}")
                : Objective.StateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError =
            LastError(TEXT("Upsert War objective"));
    }

    const bool bAccepted = bSucceeded && sqlite3_changes(Database) == 1;
    if (bSucceeded && !bAccepted)
        OutError = TEXT("A settled War cannot add or rewrite an objective.");
    sqlite3_finalize(Statement);
    return bAccepted;
}

bool FOGSQLiteWorldStore::ListWarObjectives(
    const FOGEntityId& WarId,
    TArray<FOGWarObjectiveRecord>& OutObjectives,
    FString& OutError) const
{
    OutObjectives.Reset();
    OutError.Reset();

    if (!WarId.IsValid())
    {
        OutError =
            TEXT("War objective list requires a valid War ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT o.front_entity_id, o.objective_content_id, o.target_entity_id, "
        "o.priority, o.status, o.state_json, f.front_entity_id IS NOT NULL "
        "FROM war_objectives o LEFT JOIN war_fronts f "
        "ON f.front_entity_id = o.front_entity_id AND f.war_entity_id = o.war_entity_id "
        "WHERE o.war_entity_id = ? "
        "ORDER BY o.priority DESC, o.objective_content_id ASC, o.front_entity_id ASC;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare War objective list"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            WarId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind War objective list"));
        sqlite3_finalize(Statement);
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
                LastError(TEXT("Read War objective list"));
            sqlite3_finalize(Statement);
            OutObjectives.Reset();
            return false;
        }

        FOGWarObjectiveRecord Objective;
        Objective.WarId =
            WarId;
        const FString StoredFrontId = ExpansionColumnText(Statement, 0);
        Objective.FrontId = ParseExpansionEntityId(StoredFrontId);
        if (!StoredFrontId.IsEmpty() &&
            (!Objective.FrontId.IsValid() || sqlite3_column_int(Statement, 6) == 0))
        {
            OutError = TEXT("Stored War objective references a front outside its parent War.");
            sqlite3_finalize(Statement);
            OutObjectives.Reset();
            return false;
        }
        Objective.ObjectiveId =
            FOGContentId(
                ExpansionColumnText(
                    Statement,
                    1));
        Objective.TargetEntityId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    2));
        Objective.Priority =
            sqlite3_column_int(
                Statement,
                3);
        Objective.Status =
            FName(*ExpansionColumnText(
                Statement,
                4));
        Objective.StateJson =
            ExpansionColumnText(
                Statement,
                5);

        if (!Objective.ObjectiveId.IsValid() ||
            Objective.Status.IsNone())
        {
            OutError =
                TEXT("Stored War objective is invalid.");
            sqlite3_finalize(Statement);
            OutObjectives.Reset();
            return false;
        }

        OutObjectives.Add(
            MoveTemp(Objective));
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertWarOrder(
    const FOGWarOrderRecord& Order,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!Order.OrderId.IsValid() ||
        !Order.WarId.IsValid() ||
        !Order.IssuerEntityId.IsValid() ||
        !Order.RecipientEntityId.IsValid() ||
        !Order.IntentId.IsValid() ||
        CreatedWorldTick < 0 || Order.IssuedWorldTick < CreatedWorldTick ||
        Order.OutcomeState.IsNone())
    {
        OutError =
            TEXT("War order is invalid.");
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
    bool bWarFound = false;
    FOGWarRecord War;
    if (!TryReadWar(Order.WarId, bWarFound, War, Error))
    {
        return Fail(Error);
    }
    if (!bWarFound || Order.IssuedWorldTick < War.StartWorldTick ||
        (War.Status != EOGWarStatus::Active && Order.IssuedWorldTick > War.EndWorldTick))
    {
        return Fail(TEXT("War order must be issued within the parent War chronology."));
    }
    if (Order.FrontId.IsValid())
    {
        bool bFrontFound = false;
        FOGWarFrontRecord Front;
        if (!TryReadWarFront(Order.FrontId, bFrontFound, Front, Error))
        {
            return Fail(Error);
        }
        if (!bFrontFound || Front.WarId != Order.WarId || Order.IssuedWorldTick < Front.StartWorldTick ||
            (Front.bHasEndWorldTick && Order.IssuedWorldTick > Front.EndWorldTick))
        {
            return Fail(TEXT("War order must be issued on a front of its parent War within the front chronology."));
        }
    }
    if (!CheckWarEntityKind(*this, Order.OrderId, FName(TEXT("war_order")), Error) ||
        !UpsertEntity(
            Order.OrderId,
            FName(TEXT("war_order")),
            CreatedWorldTick,
            TEXT("{}"),
            Error))
    {
        return Fail(Error);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO war_orders("
        "order_entity_id, war_entity_id, front_entity_id, issuer_entity_id, "
        "recipient_entity_id, intent_content_id, constraints_json, issued_world_tick, "
        "outcome_state, outcome_json"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10 "
        "WHERE EXISTS(SELECT 1 FROM war_orders saved WHERE saved.order_entity_id = ?1) "
        "OR EXISTS(SELECT 1 FROM entities issuer JOIN entities recipient ON recipient.id = ?5 "
        "WHERE issuer.id = ?4 AND typeof(issuer.created_world_tick) = 'integer' "
        "AND issuer.created_world_tick BETWEEN 0 AND ?8 AND typeof(recipient.created_world_tick) = 'integer' "
        "AND recipient.created_world_tick BETWEEN 0 AND ?8) "
        "ON CONFLICT(order_entity_id) DO UPDATE SET "
        "outcome_state = excluded.outcome_state, outcome_json = excluded.outcome_json "
        "WHERE war_orders.war_entity_id = excluded.war_entity_id "
        "AND war_orders.front_entity_id IS excluded.front_entity_id "
        "AND war_orders.issuer_entity_id = excluded.issuer_entity_id "
        "AND war_orders.recipient_entity_id = excluded.recipient_entity_id "
        "AND war_orders.intent_content_id = excluded.intent_content_id "
        "AND war_orders.constraints_json = excluded.constraints_json "
        "AND war_orders.issued_world_tick = excluded.issued_world_tick;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(TEXT("Prepare War order upsert")));
    }

    const bool bExecuted =
        BindExpansionText(
            Statement,
            1,
            Order.OrderId.ToString()) &&
        BindExpansionText(
            Statement,
            2,
            Order.WarId.ToString()) &&
        BindOptionalExpansionEntityId(
            Statement,
            3,
            Order.FrontId) &&
        BindExpansionText(
            Statement,
            4,
            Order.IssuerEntityId.ToString()) &&
        BindExpansionText(
            Statement,
            5,
            Order.RecipientEntityId.ToString()) &&
        BindExpansionText(
            Statement,
            6,
            Order.IntentId.ToString()) &&
        BindExpansionText(
            Statement,
            7,
            Order.ConstraintsJson.IsEmpty()
                ? TEXT("{}")
                : Order.ConstraintsJson) &&
        sqlite3_bind_int64(
            Statement,
            8,
            Order.IssuedWorldTick) == SQLITE_OK &&
        BindExpansionText(
            Statement,
            9,
            Order.OutcomeState.ToString()) &&
        BindExpansionText(
            Statement,
            10,
            Order.OutcomeJson.IsEmpty()
                ? TEXT("{}")
                : Order.OutcomeJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    const bool bSucceeded = bExecuted && sqlite3_changes(Database) == 1;
    FString SqlError;
    if (!bSucceeded)
    {
        SqlError = bExecuted
            ? TEXT("War orders must follow actor creation and retain issued identity, intent and chronology.")
            : LastError(TEXT("Upsert War order"));
    }
    sqlite3_finalize(Statement);

    if (!bSucceeded)
    {
        return Fail(SqlError);
    }

    if (!CommitTransaction(OutError))
    {
        FString RollbackError;
        RollbackTransaction(
            RollbackError);
        return false;
    }

    return true;
}

bool FOGSQLiteWorldStore::TryReadWarOrder(
    const FOGEntityId& OrderId,
    bool& bOutFound,
    FOGWarOrderRecord& OutOrder,
    FString& OutError) const
{
    bOutFound = false;
    OutOrder =
        FOGWarOrderRecord();
    OutError.Reset();

    if (!OrderId.IsValid())
    {
        OutError =
            TEXT("War order lookup requires a valid ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT o.war_entity_id, o.front_entity_id, o.issuer_entity_id, o.recipient_entity_id, "
        "o.intent_content_id, o.constraints_json, o.issued_world_tick, o.outcome_state, o.outcome_json, "
        "f.front_entity_id IS NOT NULL FROM war_orders o LEFT JOIN war_fronts f "
        "ON f.front_entity_id = o.front_entity_id AND f.war_entity_id = o.war_entity_id "
        "WHERE o.order_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare War order read"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            OrderId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind War order read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        bOutFound = true;
        OutOrder.OrderId =
            OrderId;
        OutOrder.WarId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    0));
        const bool bHasStoredFront = sqlite3_column_type(Statement, 1) != SQLITE_NULL;
        OutOrder.FrontId = ParseExpansionEntityId(ExpansionColumnText(Statement, 1));
        OutOrder.IssuerEntityId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    2));
        OutOrder.RecipientEntityId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    3));
        OutOrder.IntentId =
            FOGContentId(
                ExpansionColumnText(
                    Statement,
                    4));
        OutOrder.ConstraintsJson =
            ExpansionColumnText(
                Statement,
                5);
        OutOrder.IssuedWorldTick =
            sqlite3_column_int64(
                Statement,
                6);
        OutOrder.OutcomeState =
            FName(*ExpansionColumnText(
                Statement,
                7));
        OutOrder.OutcomeJson =
            ExpansionColumnText(
                Statement,
                8);

        if (bHasStoredFront &&
            (!OutOrder.FrontId.IsValid() || sqlite3_column_int(Statement, 9) == 0))
        {
            OutError = TEXT("Stored War order references a front outside its parent War.");
            sqlite3_finalize(Statement);
            return false;
        }

        if (!OutOrder.WarId.IsValid() ||
            !OutOrder.IssuerEntityId.IsValid() ||
            !OutOrder.RecipientEntityId.IsValid() ||
            !OutOrder.IntentId.IsValid() ||
            OutOrder.OutcomeState.IsNone())
        {
            OutError =
                TEXT("Stored War order is invalid.");
            sqlite3_finalize(Statement);
            return false;
        }
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(TEXT("Read War order"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListWarOrders(
    const FOGEntityId& WarId,
    TArray<FOGWarOrderRecord>& OutOrders,
    FString& OutError) const
{
    OutOrders.Reset();
    OutError.Reset();

    if (!WarId.IsValid())
    {
        OutError =
            TEXT("War order list requires a valid War ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT order_entity_id FROM war_orders "
        "WHERE war_entity_id = ? ORDER BY issued_world_tick, order_entity_id;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare War order list"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            WarId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind War order list"));
        sqlite3_finalize(Statement);
        return false;
    }

    TArray<FOGEntityId> OrderIds;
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
                LastError(TEXT("Read War order list"));
            sqlite3_finalize(Statement);
            return false;
        }

        const FOGEntityId OrderId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    0));
        if (!OrderId.IsValid())
        {
            OutError =
                TEXT("Stored War order list contains invalid ID.");
            sqlite3_finalize(Statement);
            return false;
        }

        OrderIds.Add(OrderId);
    }

    sqlite3_finalize(Statement);

    for (const FOGEntityId& OrderId :
         OrderIds)
    {
        bool bFound = false;
        FOGWarOrderRecord Order;
        if (!TryReadWarOrder(
                OrderId,
                bFound,
                Order,
                OutError) ||
            !bFound)
        {
            if (OutError.IsEmpty())
            {
                OutError =
                    TEXT("War order disappeared during list read.");
            }
            OutOrders.Reset();
            return false;
        }

        OutOrders.Add(
            MoveTemp(Order));
    }

    return true;
}

namespace OGIssuedOrderStorage
{
// Older readable IDs may compare differently as database strings. A
// sparse exception index keeps the normal path a pair of seeks even for
// campaigns with many same-tick orders. Never hide an older issuer alias.
FString LegacyPredicate()
{
    const auto NonCanonical=[](const TCHAR* Name)
    {
        return FString::Printf(
            TEXT("typeof(%s)<>'text' OR instr(%s,char(0))<>0 OR length(%s)<>36 ")
            TEXT("OR substr(%s,9,1)<>'-' OR substr(%s,14,1)<>'-' ")
            TEXT("OR substr(%s,19,1)<>'-' OR substr(%s,24,1)<>'-' ")
            TEXT("OR length(replace(%s,'-',''))<>32 OR %s GLOB '*[^a-f0-9-]*' ")
            TEXT("OR %s='00000000-0000-0000-0000-000000000000'"),
            Name,Name,Name,Name,Name,Name,Name,Name,Name,Name);
    };
    return NonCanonical(TEXT("issuer_entity_id"))+TEXT(" OR ")+NonCanonical(TEXT("order_entity_id"))+
        TEXT(" OR typeof(issued_world_tick)<>'integer'");
}
}

bool FOGSQLiteWorldStore::EnsureIssuedOrderIndexes(FString& Error) const
{
    return ExecuteSql(TEXT("CREATE INDEX IF NOT EXISTS idx_orders_issuer_seek ON war_orders(")
        TEXT("war_entity_id,issuer_entity_id,issued_world_tick DESC,order_entity_id ASC);"),Error) &&
        ExecuteSql(FString::Printf(TEXT("CREATE INDEX IF NOT EXISTS idx_orders_issuer_legacy ")
            TEXT("ON war_orders(war_entity_id) WHERE %s;"),*OGIssuedOrderStorage::LegacyPredicate()),Error);
}

bool FOGSQLiteWorldStore::ListIssuedWarOrdersPage(const FOGEntityId& War,const FOGEntityId& Issuer,int64 At,
    const FOGIssuedOrderCursor& From,int32 Limit,FOGIssuedOrderPage& Out,FString& Error) const
{
    Out={}; Error.Reset();
    if (!Database || !War.IsValid() || !Issuer.IsValid() || At<0 || Limit<=0 ||
        (From.bTowardNewer && !From.OrderId.IsValid()))
    { Error=TEXT("Command history needs a current campaign, issuer and valid page."); return false; }

    bool Legacy=false;
    {
        const auto Query=FString::Printf(TEXT("SELECT 1 FROM war_orders WHERE war_entity_id=?1 AND (%s) LIMIT 1;"),
            *OGIssuedOrderStorage::LegacyPredicate());
        sqlite3_stmt* S=nullptr;
        ON_SCOPE_EXIT { if (S) sqlite3_finalize(S); };
        if (sqlite3_prepare_v2(Database,TCHAR_TO_UTF8(*Query),-1,&S,nullptr)!=SQLITE_OK ||
            !BindExpansionText(S,1,War.ToString()))
        { Error=LastError(TEXT("Prepare original command spelling check")); return false; }
        const int Step=sqlite3_step(S);
        if (Step!=SQLITE_DONE && Step!=SQLITE_ROW)
        { Error=LastError(TEXT("Read original command spelling check")); return false; }
        Legacy=Step==SQLITE_ROW;
    }
    if (Legacy) return IOGWorldStore::ListIssuedWarOrdersPage(War,Issuer,At,From,Limit,Out,Error);

    FOGIssuedOrderPage Page;
    bool More=false;
    const auto Seek=[&](bool SameTick)
    {
        FString Query=TEXT("SELECT o.order_entity_id,o.issued_world_tick,o.intent_content_id,o.outcome_state,")
            TEXT("o.recipient_entity_id,o.front_entity_id,f.front_entity_id IS NOT NULL ")
            TEXT("FROM war_orders o LEFT JOIN war_fronts f ON f.front_entity_id=o.front_entity_id ")
            TEXT("AND f.war_entity_id=o.war_entity_id WHERE o.war_entity_id=?1 AND o.issuer_entity_id=?2 ")
            TEXT("AND o.issued_world_tick<=?3 ");
        if (SameTick) Query+=From.bTowardNewer
            ? TEXT("AND o.issued_world_tick=?4 AND o.order_entity_id<?5 ")
            : TEXT("AND o.issued_world_tick=?4 AND o.order_entity_id>?5 ");
        else if (From.OrderId.IsValid()) Query+=From.bTowardNewer
            ? TEXT("AND o.issued_world_tick>?4 ") : TEXT("AND o.issued_world_tick<?4 ");
        Query+=From.bTowardNewer
            ? TEXT("ORDER BY o.issued_world_tick ASC,o.order_entity_id DESC LIMIT ?6;")
            : TEXT("ORDER BY o.issued_world_tick DESC,o.order_entity_id ASC LIMIT ?6;");
        sqlite3_stmt* S=nullptr;
        ON_SCOPE_EXIT { if (S) sqlite3_finalize(S); };
        if (sqlite3_prepare_v2(Database,TCHAR_TO_UTF8(*Query),-1,&S,nullptr)!=SQLITE_OK ||
            !BindExpansionText(S,1,War.ToString()) || !BindExpansionText(S,2,Issuer.ToString()) ||
            sqlite3_bind_int64(S,3,At)!=SQLITE_OK ||
            (From.OrderId.IsValid() && sqlite3_bind_int64(S,4,From.IssuedWorldTick)!=SQLITE_OK) ||
            (SameTick && !BindExpansionText(S,5,From.OrderId.ToString())) ||
            sqlite3_bind_int64(S,6,static_cast<int64>(Limit)-Page.Rows.Num()+1)!=SQLITE_OK)
        { Error=LastError(TEXT("Prepare issued command history")); return false; }
        for (;;)
        {
            const int Step=sqlite3_step(S);
            if (Step==SQLITE_DONE) return true;
            if (Step!=SQLITE_ROW) { Error=LastError(TEXT("Read issued command history")); return false; }
            if (Page.Rows.Num()==Limit) { More=true; return true; }
            FOGIssuedOrderSummary Row;
            const auto StoredId=ExpansionColumnText(S,0);
            Row.OrderId=ParseExpansionEntityId(StoredId);
            Row.IssuedWorldTick=sqlite3_column_int64(S,1);
            Row.IntentId=FOGContentId(ExpansionColumnText(S,2));
            Row.OutcomeState=FName(*ExpansionColumnText(S,3));
            if (!Row.OrderId.IsValid() || !StoredId.Equals(Row.OrderId.ToString(),ESearchCase::CaseSensitive) ||
                Row.IssuedWorldTick>At || !Row.IntentId.IsValid() || Row.OutcomeState.IsNone() ||
                !ParseExpansionEntityId(ExpansionColumnText(S,4)).IsValid() ||
                (sqlite3_column_type(S,5)!=SQLITE_NULL &&
                    (!ParseExpansionEntityId(ExpansionColumnText(S,5)).IsValid() || !sqlite3_column_int(S,6))))
            { Error=TEXT("Command history no longer matches an issued order and its campaign."); return false; }
            Page.Rows.Add(MoveTemp(Row));
        }
    };
    if (From.OrderId.IsValid() && !Seek(true)) return false;
    if (!More && !Seek(false)) return false;
    Page.Finish(From,More);
    Out=MoveTemp(Page); return true;
}

bool FOGSQLiteWorldStore::UpsertWarParticipantHistory(
    const FOGWarParticipantHistoryRecord& History,
    FString& OutError)
{
    OutError.Reset();

    if (!History.WarId.IsValid() ||
        !History.FactionId.IsValid() ||
        History.SideIndex < 0 ||
        History.JoinedWorldTick < 0 ||
        (History.bHasLeftWorldTick &&
         History.LeftWorldTick <
             History.JoinedWorldTick))
    {
        OutError =
            TEXT("War participant history is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO war_participant_history("
        "war_entity_id, faction_entity_id, side_index, joined_world_tick, left_world_tick, reason"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6 "
        "WHERE EXISTS (SELECT 1 FROM wars w WHERE w.war_entity_id = ?1 "
        "AND ?4 >= w.start_world_tick AND (w.status = 0 OR EXISTS ("
        "SELECT 1 FROM war_participant_history saved WHERE saved.war_entity_id = ?1 "
        "AND saved.faction_entity_id = ?2 AND saved.joined_world_tick = ?4 "
        "AND saved.side_index = ?3 AND saved.left_world_tick IS ?5 AND saved.reason IS ?6))) "
        "AND (EXISTS (SELECT 1 FROM war_participant_history retained WHERE retained.war_entity_id = ?1 "
        "AND retained.faction_entity_id = ?2 AND retained.joined_world_tick = ?4) "
        "OR EXISTS (SELECT 1 FROM factions f JOIN entities participant ON participant.id = f.faction_entity_id "
        "WHERE f.faction_entity_id = ?2 AND typeof(participant.created_world_tick) = 'integer' "
        "AND participant.created_world_tick BETWEEN 0 AND ?4)) "
        "AND NOT EXISTS (SELECT 1 FROM war_participant_history h "
        "WHERE h.war_entity_id = ?1 AND h.faction_entity_id = ?2 AND h.joined_world_tick <> ?4 "
        "AND (h.left_world_tick IS NULL OR h.left_world_tick > ?4) "
        "AND (?5 IS NULL OR ?5 > h.joined_world_tick)) "
        "ON CONFLICT(war_entity_id, faction_entity_id, joined_world_tick) DO UPDATE SET "
        "left_world_tick = excluded.left_world_tick, reason = excluded.reason "
        "WHERE war_participant_history.side_index = excluded.side_index "
        "AND (war_participant_history.left_world_tick IS NULL OR "
        "(war_participant_history.left_world_tick IS excluded.left_world_tick "
        "AND war_participant_history.reason IS excluded.reason));";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare War participant history upsert"));
        return false;
    }

    const bool bExecuted =
        BindExpansionText(
            Statement,
            1,
            History.WarId.ToString()) &&
        BindExpansionText(
            Statement,
            2,
            History.FactionId.ToString()) &&
        sqlite3_bind_int(
            Statement,
            3,
            History.SideIndex) == SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            4,
            History.JoinedWorldTick) == SQLITE_OK &&
        BindOptionalExpansionTick(
            Statement,
            5,
            History.bHasLeftWorldTick,
            History.LeftWorldTick) &&
        (History.Reason.IsNone()
            ? sqlite3_bind_null(
                Statement,
                6) == SQLITE_OK
            : BindExpansionText(
                Statement,
                6,
                History.Reason.ToString())) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    const bool bSucceeded = bExecuted && sqlite3_changes(Database) == 1;
    if (!bSucceeded)
    {
        OutError = bExecuted
            ? TEXT("War participation conflicts with its existing chronology or recorded history.")
            : LastError(TEXT("Upsert War participant history"));
    }

    sqlite3_finalize(Statement);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::ListWarParticipantHistory(
    const FOGEntityId& WarId,
    TArray<FOGWarParticipantHistoryRecord>& OutHistory,
    FString& OutError) const
{
    OutHistory.Reset();
    OutError.Reset();

    if (!WarId.IsValid())
    {
        OutError =
            TEXT("War participant history list requires a valid War ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT faction_entity_id, side_index, joined_world_tick, left_world_tick, reason "
        "FROM war_participant_history WHERE war_entity_id = ? "
        "ORDER BY joined_world_tick, faction_entity_id;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare War participant history list"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            WarId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind War participant history list"));
        sqlite3_finalize(Statement);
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
                LastError(TEXT("Read War participant history list"));
            sqlite3_finalize(Statement);
            OutHistory.Reset();
            return false;
        }

        using OGSQLiteExactInteger::InRange;
        if (!InRange(Statement, 1, 0, MAX_int32) || !InRange(Statement, 2, 0, MAX_int64))
        {
            OutError = TEXT("Stored War participation side or join tick is not an exact integer.");
            sqlite3_finalize(Statement);
            OutHistory.Reset();
            return false;
        }
        const int64 Joined = sqlite3_column_int64(Statement, 2);
        if (sqlite3_column_type(Statement, 3) != SQLITE_NULL && !InRange(Statement, 3, Joined, MAX_int64))
        {
            OutError = TEXT("Stored War participation exit is not exact or precedes its join.");
            sqlite3_finalize(Statement);
            OutHistory.Reset();
            return false;
        }

        FOGWarParticipantHistoryRecord History;
        History.WarId =
            WarId;
        History.FactionId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    0));
        History.SideIndex =
            sqlite3_column_int(
                Statement,
                1);
        History.JoinedWorldTick = Joined;

        if (sqlite3_column_type(
                Statement,
                3) != SQLITE_NULL)
        {
            History.bHasLeftWorldTick =
                true;
            History.LeftWorldTick =
                sqlite3_column_int64(
                    Statement,
                    3);
        }

        const FString Reason =
            ExpansionColumnText(
                Statement,
                4);
        if (!Reason.IsEmpty())
        {
            History.Reason =
                FName(*Reason);
        }

        if (!History.FactionId.IsValid())
        {
            OutError =
                TEXT("Stored War participant history has invalid faction.");
            sqlite3_finalize(Statement);
            OutHistory.Reset();
            return false;
        }

        OutHistory.Add(
            MoveTemp(History));
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::RequiresOwnedProjectExecution(const FOGProjectRecord& Parent,
    bool& bRequired, FString& OutError) const
{
    bRequired = false;
    OutError.Reset();
    // Classify the immutable direct issue, not mutable header JSON or a
    // new guess about older fixture/import rows. Hold this proof through
    // the upsert so another connection cannot insert an issue in between.
    const FName Started(TEXT("foundation.strategy.project_started"));
    FOGWorldEventCursor Before;
    do
    {
        TArray<FOGWorldEvent> Events;
        FOGWorldEventCursor Next;
        if (!ListWorldEventsPage(Parent.ProjectId, Started, true, 64, Before, Events, Next, OutError)) return false;
        for (const FOGWorldEvent& Event : Events)
        {
            if (Event.EventType != Started || Event.PrimaryEntity != Parent.OwnerEntityId ||
                Event.RelatedEntities.Num() != 1 || Event.RelatedEntities[0] != Parent.ProjectId) continue;
            TSharedPtr<FJsonObject> Proof;
            FString Action, Subject;
            if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson), Proof) && Proof &&
                Proof->TryGetStringField(TEXT("action"), Action) && Action == Started.ToString() &&
                Proof->TryGetStringField(TEXT("subject_id"), Subject) && Subject == Parent.ProjectId.ToString() &&
                Proof->HasField(TEXT("project_due_tick_exact")))
            {
                bRequired = true;
                return true;
            }
        }
        Before = Next;
    } while (Before.EventId.IsValid());
    return true;
}

bool FOGSQLiteWorldStore::UpsertProjectPhase(
    const FOGProjectPhaseRecord& Phase,
    FString& OutError,
    const FOGProjectWriteAuthority* Authority)
{
    OutError.Reset();

    if (!Phase.ProjectId.IsValid() ||
        !Phase.PhaseId.IsValid() ||
        Phase.Sequence < 0 ||
        Phase.Status.IsNone() ||
        Phase.StartWorldTick < 0 ||
        Phase.ResolveWorldTick <
            Phase.StartWorldTick ||
        Phase.ProgressBps < 0 ||
        Phase.ProgressBps > 10000)
    {
        OutError =
            TEXT("Project phase is invalid.");
        return false;
    }

    if (Authority && !IsWriteTransactionActive())
    { OutError = TEXT("Authored Project phase writes require the owning World transaction."); return false; }
    if (!BeginTransaction(OutError)) return false;
    bool bCommitted = false;
    ON_SCOPE_EXIT
    {
        if (!bCommitted)
        {
            FString RollbackError;
            if (!RollbackTransaction(RollbackError)) OutError += TEXT(" | Rollback: ") + RollbackError;
        }
    };
    if (!Authority)
    {
        FOGProjectPhasePlan Plan;
        FString PlanError;
        if (FOGProjectPhasePlan::ReadFrom(Phase.PayloadJson, Plan, PlanError) && Plan.HasFacilityAuthority())
        { OutError = TEXT("Generic phase storage cannot introduce operational facility authority."); return false; }
        FOGProjectRecord Parent;
        bool bFound = false;
        if (!TryReadProject(Phase.ProjectId, bFound, Parent, OutError)) return false;
        if (!bFound)
        { OutError = TEXT("Project phase requires its canonical parent."); return false; }
        bool bRequired = false;
        if (!RequiresOwnedProjectExecution(Parent, bRequired, OutError)) return false;
        if (bRequired)
        { OutError = TEXT("An installed Project's phase plan cannot be edited by a generic World writer."); return false; }
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO project_phases("
        "project_entity_id, phase_content_id, sequence, status, start_world_tick, "
        "resolve_world_tick, progress_bps, payload_json"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8 "
        "WHERE EXISTS (SELECT 1 FROM projects p WHERE p.project_entity_id = ?1 "
        "AND ?5 >= p.start_world_tick AND ?6 <= p.resolve_world_tick) "
        "ON CONFLICT(project_entity_id, phase_content_id) DO UPDATE SET "
        "sequence = excluded.sequence, status = excluded.status, "
        "start_world_tick = excluded.start_world_tick, resolve_world_tick = excluded.resolve_world_tick, "
        "progress_bps = excluded.progress_bps, payload_json = excluded.payload_json "
        "WHERE lower(project_phases.status) NOT IN ('completed','failed','skipped','cancelled') "
        "OR (lower(project_phases.status) = lower(excluded.status) "
        "AND project_phases.sequence = excluded.sequence "
        "AND project_phases.start_world_tick = excluded.start_world_tick "
        "AND project_phases.resolve_world_tick = excluded.resolve_world_tick "
        "AND project_phases.progress_bps = excluded.progress_bps "
        "AND project_phases.payload_json = excluded.payload_json);";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Project phase upsert"));
        return false;
    }

    const bool bSucceeded =
        BindExpansionText(
            Statement,
            1,
            Phase.ProjectId.ToString()) &&
        BindExpansionText(
            Statement,
            2,
            Phase.PhaseId.ToString()) &&
        sqlite3_bind_int(
            Statement,
            3,
            Phase.Sequence) == SQLITE_OK &&
        BindExpansionText(
            Statement,
            4,
            Phase.Status.ToString()) &&
        sqlite3_bind_int64(
            Statement,
            5,
            Phase.StartWorldTick) == SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            6,
            Phase.ResolveWorldTick) == SQLITE_OK &&
        sqlite3_bind_int(
            Statement,
            7,
            Phase.ProgressBps) == SQLITE_OK &&
        BindExpansionText(
            Statement,
            8,
            Phase.PayloadJson.IsEmpty()
                ? TEXT("{}")
                : Phase.PayloadJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError =
            LastError(TEXT("Upsert Project phase"));
    }

    const bool bApplied = bSucceeded && sqlite3_changes(Database) == 1;
    sqlite3_finalize(Statement);
    if (bSucceeded && !bApplied)
        OutError = TEXT("Project phase conflicts with the issued parent window or retained terminal outcome.");
    if (!bApplied || !CommitTransaction(OutError)) return false;
    bCommitted = true;
    return true;
}

bool FOGSQLiteWorldStore::ListProjectPhases(
    const FOGEntityId& ProjectId,
    TArray<FOGProjectPhaseRecord>& OutPhases,
    FString& OutError) const
{
    OutPhases.Reset();
    OutError.Reset();

    if (!ProjectId.IsValid())
    {
        OutError =
            TEXT("Project phase list requires a valid Project ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT phase_content_id, sequence, status, start_world_tick, "
        "resolve_world_tick, progress_bps, payload_json "
        "FROM project_phases WHERE project_entity_id = ? "
        "ORDER BY sequence, phase_content_id;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Project phase list"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            ProjectId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Project phase list"));
        sqlite3_finalize(Statement);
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
                LastError(TEXT("Read Project phase list"));
            sqlite3_finalize(Statement);
            OutPhases.Reset();
            return false;
        }

        // A stored fractional deadline must not become an earlier integral
        // deadline when the strategic service settles this phase.
        if (!OGSQLiteExactInteger::InRange(Statement, 1, 0, MAX_int32) ||
            !OGSQLiteExactInteger::InRange(Statement, 3, 0, MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement, 4, 0, MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement, 5, 0, 10000) ||
            sqlite3_column_int64(Statement, 4) < sqlite3_column_int64(Statement, 3))
        {
            OutError = TEXT("Stored Project phase has noncanonical order, deadline or progress.");
            sqlite3_finalize(Statement);
            OutPhases.Reset();
            return false;
        }
        FOGProjectPhaseRecord Phase;
        Phase.ProjectId =
            ProjectId;
        Phase.PhaseId =
            FOGContentId(
                ExpansionColumnText(
                    Statement,
                    0));
        Phase.Sequence =
            sqlite3_column_int(
                Statement,
                1);
        Phase.Status =
            FName(*ExpansionColumnText(
                Statement,
                2));
        Phase.StartWorldTick =
            sqlite3_column_int64(
                Statement,
                3);
        Phase.ResolveWorldTick =
            sqlite3_column_int64(
                Statement,
                4);
        Phase.ProgressBps =
            sqlite3_column_int(
                Statement,
                5);
        Phase.PayloadJson =
            ExpansionColumnText(
                Statement,
                6);

        if (!Phase.PhaseId.IsValid() ||
            Phase.Status.IsNone())
        {
            OutError =
                TEXT("Stored Project phase is invalid.");
            sqlite3_finalize(Statement);
            OutPhases.Reset();
            return false;
        }

        OutPhases.Add(
            MoveTemp(Phase));
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertProjectAssignment(
    const FOGProjectAssignmentRecord& Assignment,
    FString& OutError,
    const FOGProjectWriteAuthority* Authority)
{
    OutError.Reset();

    if (!Assignment.ProjectId.IsValid() ||
        !Assignment.AssigneeEntityId.IsValid() ||
        !Assignment.RoleId.IsValid())
    {
        OutError =
            TEXT("Project assignment is invalid.");
        return false;
    }

    if (Authority && !IsWriteTransactionActive())
    { OutError = TEXT("Owned Project assignment needs its originating World transaction."); return false; }
    if (!BeginTransaction(OutError)) return false;
    bool bCommitted = false;
    ON_SCOPE_EXIT
    {
        if (!bCommitted)
        {
            FString RollbackError;
            if (!RollbackTransaction(RollbackError)) OutError += TEXT(" | Rollback: ") + RollbackError;
        }
    };
    FOGProjectRecord Parent;
    bool bFound = false, bRequiresOwner = false;
    if (!TryReadProject(Assignment.ProjectId, bFound, Parent, OutError)) return false;
    if (!bFound)
    { OutError = TEXT("Project assignment requires its canonical parent."); return false; }
    if (!RequiresOwnedProjectExecution(Parent, bRequiresOwner, OutError)) return false;
    if (bRequiresOwner && !Authority)
    { OutError = TEXT("Installed Project assignments require the owning holding and authored role."); return false; }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO project_assignments("
        "project_entity_id, assignee_entity_id, role_content_id, state_json"
        ") VALUES(?, ?, ?, ?) "
        "ON CONFLICT(project_entity_id, assignee_entity_id, role_content_id) DO UPDATE SET "
        "state_json = excluded.state_json;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Project assignment upsert"));
        return false;
    }

    const bool bSucceeded =
        BindExpansionText(
            Statement,
            1,
            Assignment.ProjectId.ToString()) &&
        BindExpansionText(
            Statement,
            2,
            Assignment.AssigneeEntityId.ToString()) &&
        BindExpansionText(
            Statement,
            3,
            Assignment.RoleId.ToString()) &&
        BindExpansionText(
            Statement,
            4,
            Assignment.StateJson.IsEmpty()
                ? TEXT("{}")
                : Assignment.StateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError =
            LastError(TEXT("Upsert Project assignment"));
    }

    sqlite3_finalize(Statement);
    if (!bSucceeded || !CommitTransaction(OutError)) return false;
    bCommitted = true;
    return true;
}

bool FOGSQLiteWorldStore::ListProjectAssignments(
    const FOGEntityId& ProjectId,
    TArray<FOGProjectAssignmentRecord>& OutAssignments,
    FString& OutError) const
{
    OutAssignments.Reset();
    OutError.Reset();

    if (!ProjectId.IsValid())
    {
        OutError =
            TEXT("Project assignment list requires a valid Project ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT assignee_entity_id, role_content_id, state_json "
        "FROM project_assignments WHERE project_entity_id = ? "
        "ORDER BY role_content_id, assignee_entity_id;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Project assignment list"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            ProjectId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Project assignment list"));
        sqlite3_finalize(Statement);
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
                LastError(TEXT("Read Project assignment list"));
            sqlite3_finalize(Statement);
            OutAssignments.Reset();
            return false;
        }

        FOGProjectAssignmentRecord Assignment;
        Assignment.ProjectId =
            ProjectId;
        Assignment.AssigneeEntityId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    0));
        Assignment.RoleId =
            FOGContentId(
                ExpansionColumnText(
                    Statement,
                    1));
        Assignment.StateJson =
            ExpansionColumnText(
                Statement,
                2);

        if (!Assignment.AssigneeEntityId.IsValid() ||
            !Assignment.RoleId.IsValid())
        {
            OutError =
                TEXT("Stored Project assignment is invalid.");
            sqlite3_finalize(Statement);
            OutAssignments.Reset();
            return false;
        }

        OutAssignments.Add(
            MoveTemp(Assignment));
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertCivilizationState(
    const FOGCivilizationStateRecord& Civilization,
    FString& OutError)
{
    OutError.Reset();

    if (!Civilization.CivilizationEntityId.IsValid() ||
        !Civilization.GenreProfileId.IsValid())
    {
        OutError =
            TEXT("Civilization state is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO civilization_state("
        "civilization_entity_id, genre_profile_content_id, state_json"
        ") VALUES(?, ?, ?) "
        "ON CONFLICT(civilization_entity_id) DO UPDATE SET "
        "genre_profile_content_id = excluded.genre_profile_content_id, "
        "state_json = excluded.state_json;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Civilization state upsert"));
        return false;
    }

    const bool bSucceeded =
        BindExpansionText(
            Statement,
            1,
            Civilization.CivilizationEntityId.ToString()) &&
        BindExpansionText(
            Statement,
            2,
            Civilization.GenreProfileId.ToString()) &&
        BindExpansionText(
            Statement,
            3,
            Civilization.StateJson.IsEmpty()
                ? TEXT("{}")
                : Civilization.StateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError =
            LastError(TEXT("Upsert Civilization state"));
    }

    sqlite3_finalize(Statement);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::TryReadCivilizationState(
    const FOGEntityId& CivilizationEntityId,
    bool& bOutFound,
    FOGCivilizationStateRecord& OutCivilization,
    FString& OutError) const
{
    bOutFound = false;
    OutCivilization =
        FOGCivilizationStateRecord();
    OutError.Reset();

    if (!CivilizationEntityId.IsValid())
    {
        OutError =
            TEXT("Civilization lookup requires a valid entity ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT genre_profile_content_id, state_json "
        "FROM civilization_state WHERE civilization_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Civilization state read"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            CivilizationEntityId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Civilization state read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        bOutFound = true;
        OutCivilization.CivilizationEntityId =
            CivilizationEntityId;
        OutCivilization.GenreProfileId =
            FOGContentId(
                ExpansionColumnText(
                    Statement,
                    0));
        OutCivilization.StateJson =
            ExpansionColumnText(
                Statement,
                1);

        if (!OutCivilization.GenreProfileId.IsValid())
        {
            OutError =
                TEXT("Stored Civilization state has invalid genre profile.");
            sqlite3_finalize(Statement);
            return false;
        }
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(TEXT("Read Civilization state"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertCivilizationDimension(
    const FOGCivilizationDimensionRecord& Dimension,
    FString& OutError)
{
    OutError.Reset();

    if (!Dimension.CivilizationEntityId.IsValid() ||
        !Dimension.DimensionId.IsValid() ||
        Dimension.Grade.IsNone())
    {
        OutError =
            TEXT("Civilization dimension is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO civilization_dimensions("
        "civilization_entity_id, dimension_content_id, grade, state_json"
        ") VALUES(?, ?, ?, ?) "
        "ON CONFLICT(civilization_entity_id, dimension_content_id) DO UPDATE SET "
        "grade = excluded.grade, state_json = excluded.state_json;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Civilization dimension upsert"));
        return false;
    }

    const bool bSucceeded =
        BindExpansionText(
            Statement,
            1,
            Dimension.CivilizationEntityId.ToString()) &&
        BindExpansionText(
            Statement,
            2,
            Dimension.DimensionId.ToString()) &&
        BindExpansionText(
            Statement,
            3,
            Dimension.Grade.ToString()) &&
        BindExpansionText(
            Statement,
            4,
            Dimension.StateJson.IsEmpty()
                ? TEXT("{}")
                : Dimension.StateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError =
            LastError(TEXT("Upsert Civilization dimension"));
    }

    sqlite3_finalize(Statement);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::ListCivilizationDimensions(
    const FOGEntityId& CivilizationEntityId,
    TArray<FOGCivilizationDimensionRecord>& OutDimensions,
    FString& OutError) const
{
    OutDimensions.Reset();
    OutError.Reset();

    if (!CivilizationEntityId.IsValid())
    {
        OutError =
            TEXT("Civilization dimension list requires a valid entity ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT dimension_content_id, grade, state_json "
        "FROM civilization_dimensions WHERE civilization_entity_id = ? "
        "ORDER BY dimension_content_id ASC;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Civilization dimension list"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            CivilizationEntityId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Civilization dimension list"));
        sqlite3_finalize(Statement);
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
                LastError(TEXT("Read Civilization dimension list"));
            sqlite3_finalize(Statement);
            OutDimensions.Reset();
            return false;
        }

        FOGCivilizationDimensionRecord Dimension;
        Dimension.CivilizationEntityId =
            CivilizationEntityId;
        Dimension.DimensionId =
            FOGContentId(
                ExpansionColumnText(
                    Statement,
                    0));
        Dimension.Grade =
            FName(*ExpansionColumnText(
                Statement,
                1));
        Dimension.StateJson =
            ExpansionColumnText(
                Statement,
                2);

        if (!Dimension.DimensionId.IsValid() ||
            Dimension.Grade.IsNone())
        {
            OutError =
                TEXT("Stored Civilization dimension is invalid.");
            sqlite3_finalize(Statement);
            OutDimensions.Reset();
            return false;
        }

        OutDimensions.Add(
            MoveTemp(Dimension));
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertLogisticsRoute(
    const FOGLogisticsRouteRecord& Route,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (CreatedWorldTick < 0 || !Route.RouteId.IsValid() ||
        !Route.OwnerEntityId.IsValid() ||
        (!Route.OriginLocationId.IsValid() &&
         !Route.OriginRealityId.IsValid()) ||
        (!Route.DestinationLocationId.IsValid() &&
         !Route.DestinationRealityId.IsValid()) ||
        !Route.TransportCapabilityId.IsValid() ||
        !Route.Capacity.HasValidExactEncoding() ||
        Route.RiskBps < 0 ||
        Route.RiskBps > 10000 ||
        Route.Status.IsNone())
    {
        OutError =
            TEXT("Logistics route is invalid.");
        return false;
    }

    // A bad route must not publish the entity mutation through a caller's
    // transaction even if that caller handles the rejection and commits.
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

    FString Error, State;
    FName EntityKind;
    bool bEntityFound = false, bPriorRoute = false;
    int64 EntityRevision = 0;
    FOGLogisticsRouteRecord ExistingRoute;
    if (!TryReadEntity(Route.RouteId, bEntityFound, EntityKind, State, EntityRevision, Error) ||
        !TryReadLogisticsRoute(Route.RouteId, bPriorRoute, ExistingRoute, Error))
        return Fail(Error);
    if (bEntityFound && EntityKind != TEXT("logistics_route"))
        return Fail(TEXT("A Logistics route cannot replace an unrelated canonical entity."));
    if (bPriorRoute && CreatedWorldTick < ExistingRoute.LatestKnownWorldTick)
        return Fail(TEXT("A Logistics route write cannot predate its last canonical observation."));
    TSharedPtr<FJsonObject> EntityPayload = MakeShared<FJsonObject>();
    if (bEntityFound &&
        (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(State), EntityPayload) || !EntityPayload))
        return Fail(TEXT("Cannot safely update the saved Logistics route entity."));
    const FOGLargeNumber Capacity=Route.Capacity.HasExactAccumulation()?Route.Capacity:
        FOGLargeNumber(Route.Capacity.Significand,Route.Capacity.Exponent10);
    EntityPayload->SetStringField(TEXT("route_written_world_tick_exact"), LexToString(CreatedWorldTick));
    EntityPayload->SetStringField(TEXT("route_capacity_exact"),Capacity.ToExactString());
    if (!FJsonSerializer::Serialize(EntityPayload.ToSharedRef(), TJsonWriterFactory<>::Create(&State)))
        return Fail(TEXT("Cannot persist the exact Logistics route write tick."));
    if (!UpsertEntity(
            Route.RouteId,
            FName(TEXT("logistics_route")),
            CreatedWorldTick,
            State,
            Error))
    {
        return Fail(Error);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO logistics_routes("
        "route_entity_id, owner_entity_id, origin_location_entity_id, origin_reality_entity_id, "
        "destination_location_entity_id, destination_reality_entity_id, "
        "transport_capability_content_id, capacity_sig, capacity_exp, risk_bps, status, state_json"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12 "
        "WHERE NOT EXISTS (SELECT 1 FROM entities anchor "
        "WHERE anchor.id IN (?2, ?3, ?4, ?5, ?6) AND anchor.created_world_tick > ?13) "
        "ON CONFLICT(route_entity_id) DO UPDATE SET "

        "origin_location_entity_id = excluded.origin_location_entity_id, "
        "origin_reality_entity_id = excluded.origin_reality_entity_id, "
        "destination_location_entity_id = excluded.destination_location_entity_id, "
        "destination_reality_entity_id = excluded.destination_reality_entity_id, "
        "transport_capability_content_id = excluded.transport_capability_content_id, "
        "capacity_sig = excluded.capacity_sig, capacity_exp = excluded.capacity_exp, "
        "risk_bps = excluded.risk_bps, status = excluded.status, state_json = excluded.state_json "
        "WHERE logistics_routes.owner_entity_id = excluded.owner_entity_id;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(TEXT("Prepare Logistics route upsert")));
    }

    const bool bSucceeded =
        BindExpansionText(
            Statement,
            1,
            Route.RouteId.ToString()) &&
        BindExpansionText(
            Statement,
            2,
            Route.OwnerEntityId.ToString()) &&
        BindOptionalExpansionEntityId(
            Statement,
            3,
            Route.OriginLocationId) &&
        BindOptionalExpansionEntityId(
            Statement,
            4,
            Route.OriginRealityId) &&
        BindOptionalExpansionEntityId(
            Statement,
            5,
            Route.DestinationLocationId) &&
        BindOptionalExpansionEntityId(
            Statement,
            6,
            Route.DestinationRealityId) &&
        BindExpansionText(
            Statement,
            7,
            Route.TransportCapabilityId.ToString()) &&
        sqlite3_bind_int64(
            Statement,
            8,
            Capacity.Significand) == SQLITE_OK &&
        sqlite3_bind_int(
            Statement,
            9,
            Capacity.Exponent10) == SQLITE_OK &&
        sqlite3_bind_int(
            Statement,
            10,
            Route.RiskBps) == SQLITE_OK &&
        BindExpansionText(
            Statement,
            11,
            Route.Status.ToString()) &&
        BindExpansionText(
            Statement,
            12,
            Route.StateJson.IsEmpty()
                ? TEXT("{}")
                : Route.StateJson) &&
        sqlite3_bind_int64(Statement, 13, CreatedWorldTick) == SQLITE_OK &&
        sqlite3_step(Statement) == SQLITE_DONE;

    const FString SqlError =
        bSucceeded
            ? FString()
            : LastError(TEXT("Upsert Logistics route"));
    const bool bApplied = bSucceeded && sqlite3_changes(Database) == 1;
    sqlite3_finalize(Statement);

    if (!bSucceeded)
    {
        return Fail(SqlError);
    }

    if (!bApplied)
        return Fail(TEXT("A Logistics route cannot change owners or predate its owning entity or an endpoint."));
    if (!CommitTransaction(OutError))
    {
        return Fail(FString(OutError));
    }

    return true;
}

bool FOGSQLiteWorldStore::TryReadLogisticsRoute(
    const FOGEntityId& RouteId,
    bool& bOutFound,
    FOGLogisticsRouteRecord& OutRoute,
    FString& OutError) const
{
    bOutFound = false;
    OutRoute =
        FOGLogisticsRouteRecord();
    OutError.Reset();

    if (!RouteId.IsValid())
    {
        OutError =
            TEXT("Logistics route lookup requires a valid ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT owner_entity_id, origin_location_entity_id, origin_reality_entity_id, "
        "destination_location_entity_id, destination_reality_entity_id, "
        "transport_capability_content_id, capacity_sig, capacity_exp, risk_bps, status, l.state_json, "
        "e.created_world_tick, e.state_json "
        "FROM logistics_routes l JOIN entities e ON e.id=l.route_entity_id WHERE route_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Logistics route read"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            RouteId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Logistics route read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        if (!OGSQLiteExactInteger::InRange(Statement, 6, -FOGLargeNumber::MaxSignificand, FOGLargeNumber::MaxSignificand) ||
            !OGSQLiteExactInteger::InRange(Statement, 7, MIN_int32, MAX_int32) ||
            !OGSQLiteExactInteger::InRange(Statement, 8, 0, 10000))
        {
            OutError=TEXT("Stored Logistics route capacity or risk has an inexact physical representation.");
            sqlite3_finalize(Statement);
            return false;
        }
        const int64 CapacitySig=sqlite3_column_int64(Statement, 6);
        const int32 CapacityExp=sqlite3_column_int(Statement, 7);
        OutRoute.RouteId =
            RouteId;
        OutRoute.OwnerEntityId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    0));
        OutRoute.OriginLocationId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    1));
        OutRoute.OriginRealityId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    2));
        OutRoute.DestinationLocationId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    3));
        OutRoute.DestinationRealityId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    4));
        OutRoute.TransportCapabilityId =
            FOGContentId(
                ExpansionColumnText(
                    Statement,
                    5));
        OutRoute.RiskBps =
            sqlite3_column_int(
                Statement,
                8);
        OutRoute.Status =
            FName(*ExpansionColumnText(
                Statement,
                9));
        OutRoute.StateJson =
            ExpansionColumnText(
                Statement,
                10);

        OutRoute.LatestKnownWorldTick = sqlite3_column_int64(Statement, 11);
        const FString State = ExpansionColumnText(Statement, 12);
        TSharedPtr<FJsonObject> EntityPayload;
        if (sqlite3_column_type(Statement, 11) != SQLITE_INTEGER || OutRoute.LatestKnownWorldTick < 0 ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(State), EntityPayload) || !EntityPayload)
        {
            OutError = TEXT("Stored Logistics route creation/timing evidence is invalid.");
            sqlite3_finalize(Statement);
            return false;
        }
        // A legacy route's only retained quantity is its numeric projection.
        // New routes additionally carry the exact physical capacity in their
        // existing canonical envelope, published with the corresponding row.
        FOGLargeNumber ExactCapacity(CapacitySig,CapacityExp);
        if (EntityPayload->HasField(TEXT("route_capacity_exact")))
        {
            FString Exact;
            if (!EntityPayload->TryGetStringField(TEXT("route_capacity_exact"),Exact) ||
                !FOGLargeNumber::TryParseExactString(Exact,ExactCapacity) ||
                ExactCapacity.Significand!=CapacitySig || ExactCapacity.Exponent10!=CapacityExp)
            {
                OutError=TEXT("Stored Logistics route capacity disagrees with its exact authority.");
                OutRoute={};
                sqlite3_finalize(Statement);
                return false;
            }
        }
        OutRoute.Capacity=MoveTemp(ExactCapacity);
        if (EntityPayload->HasField(TEXT("route_written_world_tick_exact")))
        {
            FString Exact;
            int64 Written = 0;
            if (!EntityPayload->TryGetStringField(TEXT("route_written_world_tick_exact"), Exact) ||
                !LexTryParseString(Written, *Exact) || Exact != LexToString(Written) ||
                Written < OutRoute.LatestKnownWorldTick)
            {
                OutError = TEXT("Stored Logistics route write tick is not causal and exact.");
                sqlite3_finalize(Statement);
                return false;
            }
            OutRoute.LatestKnownWorldTick = Written;
        }

        if (!OutRoute.OwnerEntityId.IsValid() ||
            !OutRoute.TransportCapabilityId.IsValid() ||
            OutRoute.Status.IsNone())
        {
            OutError =
                TEXT("Stored Logistics route is invalid.");
            sqlite3_finalize(Statement);
            return false;
        }
        bOutFound=true;
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(TEXT("Read Logistics route"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListLogisticsRoutesByOwner(
    const FOGEntityId& OwnerEntityId,
    TArray<FOGLogisticsRouteRecord>& OutRoutes,
    FString& OutError) const
{
    OutRoutes.Reset();
    OutError.Reset();

    if (!OwnerEntityId.IsValid())
    {
        OutError =
            TEXT("Logistics route list requires a valid owner.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT route_entity_id FROM logistics_routes "
        "WHERE owner_entity_id = ? ORDER BY route_entity_id;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Logistics route list"));
        return false;
    }

    if (!BindExpansionText(
            Statement,
            1,
            OwnerEntityId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Logistics route list"));
        sqlite3_finalize(Statement);
        return false;
    }

    TArray<FOGEntityId> RouteIds;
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
                LastError(TEXT("Read Logistics route list"));
            sqlite3_finalize(Statement);
            return false;
        }

        const FOGEntityId RouteId =
            ParseExpansionEntityId(
                ExpansionColumnText(
                    Statement,
                    0));
        if (!RouteId.IsValid())
        {
            OutError =
                TEXT("Stored Logistics route list contains invalid ID.");
            sqlite3_finalize(Statement);
            return false;
        }

        RouteIds.Add(RouteId);
    }

    sqlite3_finalize(Statement);

    for (const FOGEntityId& RouteId :
         RouteIds)
    {
        bool bFound = false;
        FOGLogisticsRouteRecord Route;
        if (!TryReadLogisticsRoute(
                RouteId,
                bFound,
                Route,
                OutError) ||
            !bFound)
        {
            if (OutError.IsEmpty())
            {
                OutError =
                    TEXT("Logistics route disappeared during list read.");
            }
            OutRoutes.Reset();
            return false;
        }

        OutRoutes.Add(
            MoveTemp(Route));
    }

    return true;
}

bool FOGSQLiteWorldStore::MigrateStrategy0012(
    FString& OutError)
{
    OutError.Reset();

    // Existing dispatch final states are explicit enough to project a legacy
    // outcome label. Objectives/constraints are not inferred from older fields.
    if (!ExecuteSql(
            TEXT(
                "UPDATE dispatches SET outcome_state = "
                "CASE status "
                "WHEN 2 THEN 'success' "
                "WHEN 3 THEN 'failure' "
                "WHEN 4 THEN 'cancelled' "
                "ELSE '' END "
                "WHERE outcome_state = '';"),
            OutError))
    {
        return false;
    }

    // The existing participant row and parent War start tick are authoritative
    // historical facts. Project them into the new history table without
    // inventing later leave reasons/times.
    return ExecuteSql(
        TEXT(
            "INSERT OR IGNORE INTO war_participant_history("
            "war_entity_id, faction_entity_id, side_index, joined_world_tick, left_world_tick, reason"
            ") SELECT wp.war_entity_id, wp.faction_entity_id, wp.side_index, "
            "w.start_world_tick, NULL, 'legacy_projected' "
            "FROM war_participants wp "
            "JOIN wars w ON w.war_entity_id = wp.war_entity_id;"),
        OutError);
}

bool FOGSQLiteWorldStore::ValidateStrategyMigration0012(
    FString& OutError) const
{
    OutError.Reset();

    int32 InvalidDispatches = 0;
    if (!ReadExpansionCount(
            Database,
            "SELECT COUNT(*) FROM dispatches "
            "WHERE risk_tolerance_bps < 0 OR risk_tolerance_bps > 10000 "
            "OR (delay_until_world_tick IS NOT NULL AND delay_until_world_tick < start_world_tick);",
            InvalidDispatches,
            OutError))
    {
        return false;
    }

    if (InvalidDispatches != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0012 produced %d invalid Dispatch policy rows."),
            InvalidDispatches);
        return false;
    }

    int32 MissingWarHistory = 0;
    if (!ReadExpansionCount(
            Database,
            "SELECT COUNT(*) FROM war_participants wp "
            "WHERE NOT EXISTS ("
            "SELECT 1 FROM war_participant_history h "
            "WHERE h.war_entity_id = wp.war_entity_id "
            "AND h.faction_entity_id = wp.faction_entity_id);",
            MissingWarHistory,
            OutError))
    {
        return false;
    }

    if (MissingWarHistory != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0012 failed to preserve %d War participant histories."),
            MissingWarHistory);
        return false;
    }

    int32 InvalidPhases = 0;
    if (!ReadExpansionCount(
            Database,
            "SELECT COUNT(*) FROM project_phases "
            "WHERE sequence < 0 OR resolve_world_tick < start_world_tick "
            "OR progress_bps < 0 OR progress_bps > 10000;",
            InvalidPhases,
            OutError))
    {
        return false;
    }

    if (InvalidPhases != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0012 produced %d invalid Project phases."),
            InvalidPhases);
        return false;
    }

    int32 InvalidRoutes = 0;
    if (!ReadExpansionCount(
            Database,
            "SELECT COUNT(*) FROM logistics_routes "
            "WHERE risk_bps < 0 OR risk_bps > 10000 "
            "OR (origin_location_entity_id IS NULL AND origin_reality_entity_id IS NULL) "
            "OR (destination_location_entity_id IS NULL AND destination_reality_entity_id IS NULL);",
            InvalidRoutes,
            OutError))
    {
        return false;
    }

    if (InvalidRoutes != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0012 produced %d invalid Logistics routes."),
            InvalidRoutes);
        return false;
    }

    return true;
}
