#include "Persistence/OGSQLiteWorldStore.h"
#include "Persistence/OGSQLiteExactInteger.h"
#include "World/OGWorldBodyKinematics.h"

#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "sqlite/sqlite3.h"

namespace
{
bool BindWorldText(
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

FString WorldColumnText(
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

FOGEntityId ParseWorldEntityId(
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

bool BindOptionalEntityId(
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

    return BindWorldText(
        Statement,
        Index,
        EntityId.ToString());
}
}

bool FOGSQLiteWorldStore::UpsertLocation(
    const FOGLocationRecord& Location,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (CreatedWorldTick < 0 || !Location.LocationId.IsValid() ||
        Location.Kind.IsNone())
    {
        OutError =
            TEXT("Location requires a valid ID and kind.");
        return false;
    }

    // Entity and geometry must agree even if an enclosing World operation
    // handles a rejected location edit and goes on to commit.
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

    FString EntityError, EntityState;
    FName EntityKind;
    bool bEntityFound = false, bPriorFound = false;
    int64 EntityRevision = 0;
    FOGLocationRecord Prior;
    if (!TryReadEntity(Location.LocationId, bEntityFound, EntityKind, EntityState, EntityRevision, EntityError) ||
        !TryReadLocation(Location.LocationId, bPriorFound, Prior, EntityError)) return Fail(EntityError);
    if (bEntityFound && EntityKind != TEXT("location"))
        return Fail(TEXT("Location geometry cannot replace another canonical entity kind."));
    if (bPriorFound && CreatedWorldTick < Prior.LatestGeometryWorldTick)
        return Fail(TEXT("Location geometry cannot overwrite a later canonical revision."));
    TSharedPtr<FJsonObject> Geometry = MakeShared<FJsonObject>();
    if (bEntityFound &&
        (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(EntityState), Geometry) || !Geometry))
        return Fail(TEXT("Saved Location entity metadata cannot be updated."));
    Geometry->SetStringField(TEXT("geometry_written_world_tick_exact"), LexToString(CreatedWorldTick));
    if (!FJsonSerializer::Serialize(Geometry.ToSharedRef(), TJsonWriterFactory<>::Create(&EntityState)))
        return Fail(TEXT("Cannot persist the exact Location geometry write tick."));
    if (!UpsertEntity(
            Location.LocationId,
            TEXT("location"),
            CreatedWorldTick,
            EntityState,
            EntityError))
    {
        return Fail(EntityError);
    }

    sqlite3_stmt* Statement = nullptr;
    // ParentLocationId is containment, not a travel edge. UNION (not
    // UNION ALL) also terminates if a legacy ancestry already cycles.
    const char* Sql =
        "WITH RECURSIVE parent_chain(id,parent_id) AS ("
        "SELECT location_entity_id,parent_location_entity_id FROM locations WHERE location_entity_id=?2 "
        "UNION SELECT p.location_entity_id,p.parent_location_entity_id FROM locations p "
        "JOIN parent_chain a ON p.location_entity_id=a.parent_id"
        ") INSERT INTO locations("
        "location_entity_id, parent_location_entity_id, kind, "
        "territory_entity_id, physically_accessible"
        ") SELECT ?1,?2,?3,?4,?5 WHERE ?2 IS NULL OR ("
        "EXISTS (SELECT 1 FROM parent_chain WHERE parent_id IS NULL) "
        "AND NOT EXISTS (SELECT 1 FROM parent_chain WHERE id=?1)) "
        "ON CONFLICT(location_entity_id) DO UPDATE SET "
        "parent_location_entity_id = excluded.parent_location_entity_id, "
        "kind = excluded.kind, "
        "territory_entity_id = excluded.territory_entity_id, "
        "physically_accessible = excluded.physically_accessible;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(
                TEXT("Prepare location upsert")));
    }

    const bool bBound =
        BindWorldText(
            Statement,
            1,
            Location.LocationId.ToString()) &&
        BindOptionalEntityId(
            Statement,
            2,
            Location.ParentLocationId) &&
        BindWorldText(
            Statement,
            3,
            Location.Kind.ToString()) &&
        BindOptionalEntityId(
            Statement,
            4,
            Location.TerritoryId) &&
        sqlite3_bind_int(
            Statement,
            5,
            Location.bPhysicallyAccessible
                ? 1
                : 0) == SQLITE_OK;

    const bool bExecuted = bBound && sqlite3_step(Statement) == SQLITE_DONE;
    const bool bSucceeded = bExecuted && sqlite3_changes(Database) == 1;
    const FString SqlError = bSucceeded
        ? FString()
        : bExecuted
            ? TEXT("Location containment requires an existing rooted parent and cannot create a cycle.")
            : LastError(TEXT("Upsert location"));

    sqlite3_finalize(Statement);

    if (!bSucceeded)
    {
        return Fail(SqlError);
    }

    if (!CommitTransaction(OutError))
    {
        return Fail(FString(OutError));
    }

    return true;
}

bool FOGSQLiteWorldStore::TryReadLocation(
    const FOGEntityId& LocationId,
    bool& bOutFound,
    FOGLocationRecord& OutLocation,
    FString& OutError) const
{
    bOutFound = false;
    OutLocation = FOGLocationRecord();
    OutError.Reset();

    if (!LocationId.IsValid())
    {
        OutError =
            TEXT("Location ID is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT l.parent_location_entity_id, l.kind, "
        "l.territory_entity_id, l.physically_accessible, e.created_world_tick, e.state_json "
        "FROM locations l JOIN entities e ON e.id=l.location_entity_id WHERE l.location_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare location read"));
        return false;
    }

    if (!BindWorldText(
            Statement,
            1,
            LocationId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind location read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 StepResult =
        sqlite3_step(Statement);

    if (StepResult == SQLITE_ROW)
    {
        OutLocation.CreatedWorldTick = sqlite3_column_int64(Statement, 4);
        if (sqlite3_column_type(Statement, 4) != SQLITE_INTEGER || OutLocation.CreatedWorldTick < 0)
        {
            OutError = TEXT("Stored Location creation tick is invalid.");
            sqlite3_finalize(Statement);
            return false;
        }
        OutLocation.LatestGeometryWorldTick = OutLocation.CreatedWorldTick;
        TSharedPtr<FJsonObject> Geometry;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(WorldColumnText(Statement, 5)), Geometry) || !Geometry)
        {
            OutError = TEXT("Stored Location geometry metadata is invalid.");
            sqlite3_finalize(Statement);
            return false;
        }
        if (Geometry->HasField(TEXT("geometry_written_world_tick_exact")))
        {
            FString Exact;
            int64 Written = 0;
            if (!Geometry->TryGetStringField(TEXT("geometry_written_world_tick_exact"), Exact) ||
                !LexTryParseString(Written, *Exact) || Exact != LexToString(Written) || Written < OutLocation.CreatedWorldTick)
            {
                OutError = TEXT("Stored Location geometry write tick is not causal and exact.");
                sqlite3_finalize(Statement);
                return false;
            }
            OutLocation.LatestGeometryWorldTick = Written;
        }
        bOutFound = true;
        OutLocation.LocationId =
            LocationId;
        OutLocation.ParentLocationId =
            ParseWorldEntityId(
                WorldColumnText(
                    Statement,
                    0));
        OutLocation.Kind =
            FName(
                *WorldColumnText(
                    Statement,
                    1));
        OutLocation.TerritoryId =
            ParseWorldEntityId(
                WorldColumnText(
                    Statement,
                    2));
        OutLocation.bPhysicallyAccessible =
            sqlite3_column_int(
                Statement,
                3) != 0;
    }
    else if (StepResult != SQLITE_DONE)
    {
        OutError =
            LastError(
                TEXT("Read location"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertWorldPresence(
    const FOGWorldPresenceRecord& Presence,
    FString& OutError)
{
    OutError.Reset();

    if (!Presence.EntityId.IsValid() || !Presence.LocationId.IsValid() ||
        Presence.LocalPosition.ContainsNaN() || Presence.UpdatedWorldTick < 0)
    {
        OutError = TEXT("World presence requires valid entity, location, coordinates and canonical tick.");
        return false;
    }

    if (!BeginTransaction(OutError)) return false;
    const auto Abort=[&]() { FString RollbackError; if (!RollbackTransaction(RollbackError)) OutError+=TEXT(" | ")+RollbackError; return false; };
    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO world_presence("
        "entity_id, location_entity_id, local_x, local_y, local_z, "
        "movement_context, updated_world_tick"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6, ?7 "
        "FROM entities actor JOIN locations site ON site.location_entity_id = ?2 "
        "JOIN entities place ON place.id = site.location_entity_id "
        "LEFT JOIN character_manifestations copy ON copy.manifestation_entity_id = actor.id "
        "WHERE actor.id = ?1 "
        "AND typeof(actor.created_world_tick) = 'integer' "
        "AND actor.created_world_tick BETWEEN 0 AND ?7 "
        "AND typeof(place.created_world_tick) = 'integer' "
        "AND place.created_world_tick BETWEEN 0 AND ?7 "
        "AND ((actor.kind <> 'character_manifestation' COLLATE NOCASE AND copy.manifestation_entity_id IS NULL) OR ("
        "actor.kind = 'character_manifestation' COLLATE NOCASE "
        "AND lower(copy.lifecycle_state) IN ('active', 'grand') "
        "AND typeof(copy.acquisition_world_tick) = 'integer' AND copy.acquisition_world_tick BETWEEN 0 AND ?7)) "
        "ON CONFLICT(entity_id) DO UPDATE SET "
        "location_entity_id = excluded.location_entity_id, "
        "local_x = excluded.local_x, "
        "local_y = excluded.local_y, "
        "local_z = excluded.local_z, "
        "movement_context = excluded.movement_context, "
        "updated_world_tick = excluded.updated_world_tick "
        "WHERE typeof(world_presence.updated_world_tick) = 'integer' "
        "AND world_presence.updated_world_tick BETWEEN 0 AND excluded.updated_world_tick;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare world presence upsert"));
        return Abort();
    }

    const bool bBound =
        BindWorldText(
            Statement,
            1,
            Presence.EntityId.ToString()) &&
        BindWorldText(
            Statement,
            2,
            Presence.LocationId.ToString()) &&
        sqlite3_bind_double(
            Statement,
            3,
            Presence.LocalPosition.X) ==
            SQLITE_OK &&
        sqlite3_bind_double(
            Statement,
            4,
            Presence.LocalPosition.Y) ==
            SQLITE_OK &&
        sqlite3_bind_double(
            Statement,
            5,
            Presence.LocalPosition.Z) ==
            SQLITE_OK &&
        BindWorldText(
            Statement,
            6,
            Presence.MovementContext.ToString()) &&
        sqlite3_bind_int64(
            Statement,
            7,
            Presence.UpdatedWorldTick) ==
            SQLITE_OK;

    const bool bSucceeded =
        bBound &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError =
            LastError(
                TEXT("Upsert world presence"));
    }
    const bool bPersisted = bSucceeded && sqlite3_changes(Database) == 1;
    if (bSucceeded && !bPersisted)
        OutError = TEXT("World presence requires exact actor/location chronology and a live acquired Manifestation, and cannot overwrite newer or invalid history.");

    sqlite3_finalize(Statement);
    // Every physical writer invalidates the prior measured orientation/motion,
    // even for a same-tick return to identical coordinates. A native checkpoint
    // may replace it later in this same transaction with its own real witness.
    if (!bPersisted || !FOGWorldBodyKinematicsService::Invalidate(*this,Presence.EntityId,Presence.UpdatedWorldTick,OutError) ||
        !CommitTransaction(OutError)) return Abort();
    return true;
}

bool FOGSQLiteWorldStore::TryReadWorldPresence(
    const FOGEntityId& EntityId,
    bool& bOutFound,
    FOGWorldPresenceRecord& OutPresence,
    FString& OutError) const
{
    bOutFound = false;
    OutPresence =
        FOGWorldPresenceRecord();
    OutError.Reset();

    if (!EntityId.IsValid())
    {
        OutError =
            TEXT("World presence entity ID is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT p.location_entity_id, p.local_x, p.local_y, p.local_z, p.movement_context, p.updated_world_tick, "
        "actor.created_world_tick, place.created_world_tick, copy.manifestation_entity_id, copy.acquisition_world_tick "
        "FROM world_presence p LEFT JOIN entities actor ON actor.id=p.entity_id "
        "LEFT JOIN locations site ON site.location_entity_id=p.location_entity_id "
        "LEFT JOIN entities place ON place.id=site.location_entity_id "
        "LEFT JOIN character_manifestations copy ON copy.manifestation_entity_id=p.entity_id WHERE p.entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare world presence read"));
        return false;
    }

    if (!BindWorldText(
            Statement,
            1,
            EntityId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind world presence read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 StepResult =
        sqlite3_step(Statement);

    if (StepResult == SQLITE_ROW)
    {
        const FOGEntityId LocationId =
            ParseWorldEntityId(
                WorldColumnText(
                    Statement,
                    0));

        const int32 XType = sqlite3_column_type(Statement, 1);
        const int32 YType = sqlite3_column_type(Statement, 2);
        const int32 ZType = sqlite3_column_type(Statement, 3);
        const FVector3d Position(sqlite3_column_double(Statement, 1),
            sqlite3_column_double(Statement, 2), sqlite3_column_double(Statement, 3));
        const int64 UpdatedTick = sqlite3_column_int64(Statement, 5);
        if (!LocationId.IsValid() || Position.ContainsNaN() ||
            (XType != SQLITE_FLOAT && XType != SQLITE_INTEGER) ||
            (YType != SQLITE_FLOAT && YType != SQLITE_INTEGER) ||
            (ZType != SQLITE_FLOAT && ZType != SQLITE_INTEGER) ||
            !OGSQLiteExactInteger::InRange(Statement, 5, 0, MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement, 6, 0, UpdatedTick) ||
            !OGSQLiteExactInteger::InRange(Statement, 7, 0, UpdatedTick) ||
            (sqlite3_column_type(Statement, 8) != SQLITE_NULL &&
             !OGSQLiteExactInteger::InRange(Statement, 9, 0, UpdatedTick)))
        {
            OutError = TEXT("Stored world presence has invalid coordinates, entity/location identity or canonical chronology.");
            sqlite3_finalize(Statement);
            return false;
        }

        bOutFound = true;
        OutPresence.EntityId =
            EntityId;
        OutPresence.LocationId =
            LocationId;
        OutPresence.LocalPosition = Position;
        OutPresence.MovementContext =
            FName(
                *WorldColumnText(
                    Statement,
                    4));
        OutPresence.UpdatedWorldTick =
            sqlite3_column_int64(
                Statement,
                5);
    }
    else if (StepResult != SQLITE_DONE)
    {
        OutError =
            LastError(
                TEXT("Read world presence"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

namespace
{
bool ResolveKnowledgeFactStorageKey(sqlite3* Database,const FOGEntityId& Owner,FName FactKey,
    const FOGEntityId& Subject,FString& StorageKey,FString& Error)
{
    StorageKey=FactKey.ToString();
    sqlite3_stmt* Statement=nullptr;
    const char* Sql="SELECT fact_key FROM knowledge_facts WHERE owner_entity_id=? AND subject_entity_id=?;";
    if (!Database || sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=TEXT("Cannot inspect the stored Knowledge fact identity."); return false; }
    if (!BindWorldText(Statement,1,Owner.ToString()) ||
        !BindWorldText(Statement,2,Subject.IsValid()?Subject.ToString():FString()))
    { Error=TEXT("Cannot bind the Knowledge fact owner or subject."); sqlite3_finalize(Statement); return false; }
    bool bMatched=false;
    for (;;)
    {
        const int32 Step=sqlite3_step(Statement);
        if (Step==SQLITE_DONE) break;
        if (Step!=SQLITE_ROW)
        { Error=TEXT("Cannot read the stored Knowledge fact identity."); sqlite3_finalize(Statement); return false; }
        const FString Stored=WorldColumnText(Statement,0);
        if (FName(*Stored)==FactKey)
        {
            if (bMatched)
            { Error=TEXT("One witness and subject have ambiguous historical aliases for the same Knowledge fact."); sqlite3_finalize(Statement); return false; }
            bMatched=true;
            StorageKey=Stored;
        }
    }
    sqlite3_finalize(Statement);
    return true;
}
}

bool FOGSQLiteWorldStore::UpsertKnowledgeFact(
    const FOGKnowledgeFactRecord& Fact,
    FString& OutError)
{
    OutError.Reset();

    if (!Fact.OwnerEntityId.IsValid() ||
        Fact.FactKey.IsNone() ||
        Fact.BeliefState.IsNone() ||
        Fact.ConfidenceBps < 0 ||
        Fact.ConfidenceBps > 10000 ||
        Fact.LearnedWorldTick < 0 ||
        Fact.UpdatedWorldTick < Fact.LearnedWorldTick ||
        (Fact.bHasEvidenceWorldTick &&
         (Fact.EvidenceWorldTick < 0 || Fact.EvidenceWorldTick > Fact.UpdatedWorldTick)) ||
        (!Fact.LanguageContextId.IsEmpty() &&
         !Fact.LanguageContextId.IsValid()))
    {
        OutError =
            TEXT("Knowledge fact requires valid owner/key/belief/confidence/provenance data.");
        return false;
    }

    // Resolve the native key and write its exact retained spelling under one
    // savepoint. Never manufacture a parallel fact from FName display case.
    if (!BeginTransaction(OutError)) return false;
    auto Fail=[&]()
    {
        FString RollbackError;
        if (!RollbackTransaction(RollbackError)) OutError+=TEXT(" | Knowledge rollback: ")+RollbackError;
        return false;
    };
    FString StorageKey;
    if (!ResolveKnowledgeFactStorageKey(Database,Fact.OwnerEntityId,Fact.FactKey,Fact.SubjectEntityId,StorageKey,OutError))
        return Fail();

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO knowledge_facts("
        "owner_entity_id, fact_key, subject_entity_id, value_json, "
        "learned_world_tick, updated_world_tick, belief_state, confidence_bps, "
        "source_entity_id, source_event_id, evidence_world_tick, language_context_content_id"
        ") VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(owner_entity_id, fact_key, subject_entity_id) "
        "DO UPDATE SET "
        "value_json = excluded.value_json, "
        "learned_world_tick = MIN(knowledge_facts.learned_world_tick, excluded.learned_world_tick), "
        "updated_world_tick = excluded.updated_world_tick, "
        "belief_state = excluded.belief_state, "
        "confidence_bps = excluded.confidence_bps, "
        "source_entity_id = excluded.source_entity_id, "
        "source_event_id = excluded.source_event_id, "
        "evidence_world_tick = excluded.evidence_world_tick, "
        "language_context_content_id = excluded.language_context_content_id "
        "WHERE typeof(knowledge_facts.updated_world_tick) = 'integer' "
        "AND knowledge_facts.updated_world_tick BETWEEN 0 AND excluded.updated_world_tick "
        "AND typeof(knowledge_facts.learned_world_tick) = 'integer' "
        "AND knowledge_facts.learned_world_tick BETWEEN 0 AND knowledge_facts.updated_world_tick;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare knowledge fact upsert"));
        return Fail();
    }

    const FString SubjectId =
        Fact.SubjectEntityId.IsValid()
            ? Fact.SubjectEntityId.ToString()
            : FString();

    const bool bBound =
        BindWorldText(
            Statement,
            1,
            Fact.OwnerEntityId.ToString()) &&
        BindWorldText(
            Statement,
            2,
            StorageKey) &&
        BindWorldText(
            Statement,
            3,
            SubjectId) &&
        BindWorldText(
            Statement,
            4,
            Fact.ValueJson.IsEmpty()
                ? TEXT("{}")
                : Fact.ValueJson) &&
        sqlite3_bind_int64(
            Statement,
            5,
            Fact.LearnedWorldTick) ==
            SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            6,
            Fact.UpdatedWorldTick) ==
            SQLITE_OK &&
        BindWorldText(
            Statement,
            7,
            Fact.BeliefState.ToString()) &&
        sqlite3_bind_int(
            Statement,
            8,
            Fact.ConfidenceBps) ==
            SQLITE_OK &&
        BindOptionalEntityId(
            Statement,
            9,
            Fact.SourceEntityId) &&
        BindOptionalEntityId(
            Statement,
            10,
            Fact.SourceEventId) &&
        (Fact.bHasEvidenceWorldTick
            ? sqlite3_bind_int64(
                Statement,
                11,
                Fact.EvidenceWorldTick) == SQLITE_OK
            : sqlite3_bind_null(
                Statement,
                11) == SQLITE_OK) &&
        (Fact.LanguageContextId.IsEmpty()
            ? sqlite3_bind_null(
                Statement,
                12) == SQLITE_OK
            : BindWorldText(
                Statement,
                12,
                Fact.LanguageContextId.ToString()));

    const bool bSucceeded =
        bBound &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError =
            LastError(
                TEXT("Upsert knowledge fact"));
    }

    const bool bPersisted = bSucceeded && sqlite3_changes(Database) == 1;
    if (bSucceeded && !bPersisted)
        OutError = TEXT("Knowledge fact cannot replace more recent or invalid canonical history.");
    sqlite3_finalize(Statement);
    if (!bPersisted || !CommitTransaction(OutError)) return Fail();
    return true;
}

bool FOGSQLiteWorldStore::TryReadKnowledgeFact(
    const FOGEntityId& OwnerEntityId,
    FName FactKey,
    const FOGEntityId& SubjectEntityId,
    bool& bOutFound,
    FOGKnowledgeFactRecord& OutFact,
    FString& OutError) const
{
    bOutFound = false;
    OutFact =
        FOGKnowledgeFactRecord();
    OutError.Reset();

    if (!OwnerEntityId.IsValid() ||
        FactKey.IsNone())
    {
        OutError =
            TEXT("Knowledge fact lookup requires a valid owner and fact key.");
        return false;
    }

    FString StorageKey;
    if (!ResolveKnowledgeFactStorageKey(Database,OwnerEntityId,FactKey,SubjectEntityId,StorageKey,OutError)) return false;
    return ReadKnowledgeFactByStorageKey(OwnerEntityId,FactKey,SubjectEntityId,StorageKey,bOutFound,OutFact,OutError);
}

bool FOGSQLiteWorldStore::ReadKnowledgeFactByStorageKey(const FOGEntityId& OwnerEntityId,FName FactKey,
    const FOGEntityId& SubjectEntityId,const FString& StorageKey,bool& bOutFound,FOGKnowledgeFactRecord& OutFact,
    FString& OutError) const
{
    bOutFound=false; OutFact={}; OutError.Reset();
    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT value_json, learned_world_tick, updated_world_tick, "
        "belief_state, confidence_bps, source_entity_id, source_event_id, "
        "evidence_world_tick, language_context_content_id "
        "FROM knowledge_facts "
        "WHERE owner_entity_id = ? AND fact_key = ? AND subject_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare knowledge fact read"));
        return false;
    }

    const FString SubjectId =
        SubjectEntityId.IsValid()
            ? SubjectEntityId.ToString()
            : FString();

    const bool bBound =
        BindWorldText(
            Statement,
            1,
            OwnerEntityId.ToString()) &&
        BindWorldText(
            Statement,
            2,
            StorageKey) &&
        BindWorldText(
            Statement,
            3,
            SubjectId);

    if (!bBound)
    {
        OutError =
            LastError(
                TEXT("Bind knowledge fact read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 StepResult =
        sqlite3_step(Statement);

    if (StepResult == SQLITE_ROW)
    {
        const int64 UpdatedTick = sqlite3_column_int64(Statement, 2);
        if (!OGSQLiteExactInteger::InRange(Statement, 2, 0, MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement, 1, 0, UpdatedTick) ||
            !OGSQLiteExactInteger::InRange(Statement, 4, 0, 10000) ||
            (sqlite3_column_type(Statement, 7) != SQLITE_NULL &&
             !OGSQLiteExactInteger::InRange(Statement, 7, 0, UpdatedTick)))
        {
            OutError = TEXT("Stored knowledge fact contains inexact confidence or chronology.");
            sqlite3_finalize(Statement);
            return false;
        }
        bOutFound = true;
        OutFact.OwnerEntityId =
            OwnerEntityId;
        OutFact.FactKey =
            FactKey;
        OutFact.SubjectEntityId =
            SubjectEntityId;
        OutFact.ValueJson =
            WorldColumnText(
                Statement,
                0);
        OutFact.LearnedWorldTick =
            sqlite3_column_int64(
                Statement,
                1);
        OutFact.UpdatedWorldTick =
            sqlite3_column_int64(
                Statement,
                2);
        OutFact.BeliefState =
            FName(*WorldColumnText(
                Statement,
                3));
        OutFact.ConfidenceBps =
            sqlite3_column_int(
                Statement,
                4);
        OutFact.SourceEntityId =
            ParseWorldEntityId(
                WorldColumnText(
                    Statement,
                    5));
        OutFact.SourceEventId =
            ParseWorldEntityId(
                WorldColumnText(
                    Statement,
                    6));
        if (sqlite3_column_type(
                Statement,
                7) != SQLITE_NULL)
        {
            OutFact.bHasEvidenceWorldTick =
                true;
            OutFact.EvidenceWorldTick =
                sqlite3_column_int64(
                    Statement,
                    7);
        }
        OutFact.LanguageContextId =
            FOGContentId(
                WorldColumnText(
                    Statement,
                    8));
    }
    else if (StepResult != SQLITE_DONE)
    {
        OutError =
            LastError(
                TEXT("Read knowledge fact"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ProjectOwnerKnowledge(const FOGEntityId& Owner,int64 Tick,const TArray<FName>& Keys,
    const FOGEntityId& Cause,int32 Limit,TArray<FOGKnowledgeFactRecord>& Out,bool& More,bool& Witness,FString& Error) const
{
    Out.Reset(); More=false; Witness=false; Error.Reset();
    if (!Database || !Owner.IsValid() || Tick<0 || Limit<=0)
    { Error=TEXT("Knowledge projection requires a current owner, clock and work allowance."); return false; }
    if (Keys.IsEmpty() && !Cause.IsValid()) return true;
    // Read only identity/chronology until the exact projected prefix is known.
    // Order by subject so FName spelling collisions are checked across the
    // whole saved subject, including records beyond the worker's grant.
    const char* Sql="SELECT fact_key,subject_entity_id,learned_world_tick,updated_world_tick,source_event_id,"
        "confidence_bps,evidence_world_tick FROM knowledge_facts WHERE owner_entity_id=? "
        "ORDER BY subject_entity_id COLLATE BINARY,fact_key COLLATE BINARY;";
    sqlite3_stmt* Statement=nullptr;
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare owner Knowledge projection")); return false; }
    const auto Fail=[&](const FString& Reason)
    { sqlite3_finalize(Statement); Out.Reset(); Witness=false; More=false; Error=Reason; return false; };
    if (!BindWorldText(Statement,1,Owner.ToString())) return Fail(LastError(TEXT("Bind owner Knowledge projection")));
    struct FRow { FString Order,Spelling; FName Key; FOGEntityId Subject; int64 Updated; };
    const auto Later=[](const FRow& A,const FRow& B){return B.Order<A.Order;};
    TSet<FName> Allowed,Seen; for (const FName Key:Keys) Allowed.Add(Key);
    FString PreviousSubject;
    TArray<FRow> Rows;
    for (;;)
    {
        const int32 Step=sqlite3_step(Statement);
        if (Step==SQLITE_DONE) break;
        if (Step!=SQLITE_ROW) return Fail(LastError(TEXT("Read owner Knowledge projection")));
        const FString Spelling=WorldColumnText(Statement,0),SubjectText=WorldColumnText(Statement,1);
        const FOGEntityId Subject=ParseWorldEntityId(SubjectText);
        const FName Key(*Spelling);
        if (!PreviousSubject.Equals(SubjectText,ESearchCase::CaseSensitive))
        { PreviousSubject=SubjectText; Seen.Reset(); }
        if (Key.IsNone() || Seen.Contains(Key) || (!SubjectText.IsEmpty() &&
            (!Subject.IsValid() || !SubjectText.Equals(Subject.ToString(),ESearchCase::CaseSensitive))))
            return Fail(TEXT("Stored Knowledge facts contain invalid or ambiguous witness/subject identity."));
        Seen.Add(Key);
        const int64 Updated=sqlite3_column_int64(Statement,3);
        if (!OGSQLiteExactInteger::InRange(Statement,3,0,MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement,2,0,Updated) ||
            !OGSQLiteExactInteger::InRange(Statement,5,0,10000) ||
            (sqlite3_column_type(Statement,6)!=SQLITE_NULL && !OGSQLiteExactInteger::InRange(Statement,6,0,Updated)))
            return Fail(TEXT("Stored knowledge fact contains inexact confidence or chronology."));
        if (Updated>Tick) continue;
        if (Cause.IsValid() && !Witness && ParseWorldEntityId(WorldColumnText(Statement,4))==Cause) Witness=true;
        if (!Allowed.Contains(Key)) continue;
        FRow Row{Key.ToString()+Subject.ToString(),Spelling,Key,Subject,Updated};
        if (Rows.Num()==Limit)
        {
            More=true;
            if (!Later(Rows.HeapTop(),Row)) continue;
            Rows.HeapPopDiscard(Later,EAllowShrinking::No);
        }
        Rows.HeapPush(MoveTemp(Row),Later);
    }
    sqlite3_finalize(Statement);
    Rows.Sort([](const FRow& A,const FRow& B){return A.Order<B.Order;});
    for (const auto& Row:Rows)
    {
        bool Found=false; FOGKnowledgeFactRecord Fact;
        if (!ReadKnowledgeFactByStorageKey(Owner,Row.Key,Row.Subject,Row.Spelling,Found,Fact,Error) ||
            !Found || Fact.UpdatedWorldTick!=Row.Updated)
        {
            Out.Reset(); Witness=false; More=false;
            if (Error.IsEmpty()) Error=TEXT("An owner Knowledge projection changed during its read.");
            return false;
        }
        Out.Add(MoveTemp(Fact));
    }
    return true;
}

bool FOGSQLiteWorldStore::ListKnowledgeFactsPage(const FOGEntityId& Owner,int64 Tick,int32 Limit,
    const FOGKnowledgeFactCursor& Before,TArray<FOGKnowledgeFactPageEntry>& Out,
    FOGKnowledgeFactCursor& Next,FString& Error) const
{
    Out.Reset(); Next={}; Error.Reset();
    if (!Database || !Owner.IsValid() || Tick<0 || Limit<=0 || Limit>1000 ||
        (Before.IsValid() && Before.UpdatedWorldTick<0))
    { Error=TEXT("Knowledge continuation requires a current owner, exact chronology and a finite read batch."); return false; }
    FString Sql=TEXT("SELECT fact_key,subject_entity_id,updated_world_tick FROM knowledge_facts ")
        TEXT("WHERE owner_entity_id=? AND updated_world_tick<=? AND learned_world_tick<=? ");
    if (Before.IsValid()) Sql+=TEXT("AND (updated_world_tick<? OR (updated_world_tick=? AND ")
        TEXT("(fact_key>? COLLATE BINARY OR (fact_key=? COLLATE BINARY AND subject_entity_id>? COLLATE BINARY)))) ");
    Sql+=TEXT("ORDER BY updated_world_tick DESC,fact_key COLLATE BINARY ASC,subject_entity_id COLLATE BINARY ASC LIMIT ?;");
    sqlite3_stmt* Statement=nullptr; FTCHARToUTF8 Query(*Sql);
    if (sqlite3_prepare_v2(Database,Query.Get(),-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare Knowledge continuation")); return false; }
    const auto Fail=[&](const FString& Reason)
    { Error=Reason; sqlite3_finalize(Statement); Out.Reset(); Next={}; return false; };
    const int64 NewestAllowed=Before.IsValid()?FMath::Min(Tick,Before.UpdatedWorldTick):Tick;
    int32 Parameter=1;
    if (!BindWorldText(Statement,Parameter++,Owner.ToString()) ||
        sqlite3_bind_int64(Statement,Parameter++,NewestAllowed)!=SQLITE_OK ||
        sqlite3_bind_int64(Statement,Parameter++,Tick)!=SQLITE_OK)
        return Fail(LastError(TEXT("Bind Knowledge continuation owner")));
    if (Before.IsValid())
    {
        if (sqlite3_bind_int64(Statement,Parameter++,Before.UpdatedWorldTick)!=SQLITE_OK ||
            sqlite3_bind_int64(Statement,Parameter++,Before.UpdatedWorldTick)!=SQLITE_OK ||
            !BindWorldText(Statement,Parameter++,Before.StorageFactKey) ||
            !BindWorldText(Statement,Parameter++,Before.StorageFactKey) ||
            !BindWorldText(Statement,Parameter++,Before.SubjectEntityId.IsValid()?Before.SubjectEntityId.ToString():FString()))
            return Fail(LastError(TEXT("Bind exact Knowledge continuation key")));
    }
    if (sqlite3_bind_int(Statement,Parameter,Limit+1)!=SQLITE_OK)
        return Fail(LastError(TEXT("Bind Knowledge read batch")));
    for (;;)
    {
        const int32 Step=sqlite3_step(Statement);
        if (Step==SQLITE_DONE) break;
        if (Step!=SQLITE_ROW) return Fail(LastError(TEXT("Read Knowledge continuation")));
        if (Out.Num()==Limit) { Next=Out.Last().Cursor; break; }
        FOGKnowledgeFactPageEntry Entry;
        Entry.Cursor.StorageFactKey=WorldColumnText(Statement,0);
        const FString Subject=WorldColumnText(Statement,1);
        Entry.Cursor.SubjectEntityId=ParseWorldEntityId(Subject);
        const FString CanonicalSubject=Entry.Cursor.SubjectEntityId.IsValid()?Entry.Cursor.SubjectEntityId.ToString():FString();
        if (Entry.Cursor.StorageFactKey.IsEmpty() ||
            !Subject.Equals(CanonicalSubject,ESearchCase::CaseSensitive) ||
            !OGSQLiteExactInteger::InRange(Statement,2,0,Tick))
            return Fail(TEXT("The stored Knowledge continuation has invalid identity or chronology."));
        const FName Key(*Entry.Cursor.StorageFactKey);
        if (Key.IsNone()) return Fail(TEXT("The stored Knowledge continuation has an invalid fact key."));
        Entry.Cursor.UpdatedWorldTick=sqlite3_column_int64(Statement,2);
        const auto& Previous=Out.IsEmpty()?Before:Out.Last().Cursor;
        if (!Entry.Cursor.Follows(Previous)) return Fail(TEXT("The stored Knowledge continuation did not advance."));
        // Check FName aliases even when another spelling lies in a different
        // page. Reuse the exact historical identity rule, never SQL NOCASE.
        FString ExactKey;
        if (!ResolveKnowledgeFactStorageKey(Database,Owner,Key,Entry.Cursor.SubjectEntityId,ExactKey,Error))
            return Fail(Error);
        if (!ExactKey.Equals(Entry.Cursor.StorageFactKey,ESearchCase::CaseSensitive))
            return Fail(TEXT("The paged Knowledge spelling no longer identifies its exact saved fact."));
        bool Found=false;
        // Keep this SELECT open while decoding the actual original row, so
        // ordering, identity and payload share the SQLite read snapshot.
        if (!ReadKnowledgeFactByStorageKey(Owner,Key,Entry.Cursor.SubjectEntityId,ExactKey,Found,Entry.Fact,Error))
            return Fail(Error);
        if (!Found || Entry.Fact.UpdatedWorldTick!=Entry.Cursor.UpdatedWorldTick || Entry.Fact.LearnedWorldTick>Tick)
            return Fail(TEXT("A Knowledge fact changed while its continuation was being read."));
        Out.Add(MoveTemp(Entry));
    }
    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListKnowledgeFactsByOwner(
    const FOGEntityId& OwnerEntityId,
    TArray<FOGKnowledgeFactRecord>& OutFacts,
    FString& OutError) const
{
    OutFacts.Reset();
    OutError.Reset();

    if (!OwnerEntityId.IsValid())
    {
        OutError =
            TEXT("Knowledge fact list requires a valid owner.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT fact_key, subject_entity_id "
        "FROM knowledge_facts "
        "WHERE owner_entity_id = ? "
        "ORDER BY updated_world_tick DESC, fact_key, subject_entity_id;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare knowledge fact owner list"));
        return false;
    }

    if (!BindWorldText(
            Statement,
            1,
            OwnerEntityId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind knowledge fact owner list"));
        sqlite3_finalize(
            Statement);
        return false;
    }

    struct FStoredKey { FString Spelling; FName Key; FOGEntityId Subject; };
    TArray<FStoredKey> Keys;
    TMap<FOGEntityId,TSet<FName>> Seen;
    while (true)
    {
        const int32 Step =
            sqlite3_step(
                Statement);
        if (Step == SQLITE_DONE)
        {
            break;
        }
        if (Step != SQLITE_ROW)
        {
            OutError =
                LastError(
                    TEXT("Read knowledge fact owner list"));
            sqlite3_finalize(
                Statement);
            return false;
        }

        FString Spelling=WorldColumnText(Statement,0);
        const FName FactKey(*Spelling);
        const FString SubjectText=WorldColumnText(Statement,1);
        const FOGEntityId SubjectId=ParseWorldEntityId(SubjectText);
        auto& SubjectKeys=Seen.FindOrAdd(SubjectId);
        if (FactKey.IsNone() || (!SubjectText.IsEmpty() && !SubjectId.IsValid()) || SubjectKeys.Contains(FactKey))
        {
            OutError=TEXT("Stored Knowledge facts contain invalid or ambiguous witness/subject identity.");
            sqlite3_finalize(Statement);
            return false;
        }
        SubjectKeys.Add(FactKey);
        Keys.Add(FStoredKey{MoveTemp(Spelling),FactKey,SubjectId});
    }
    sqlite3_finalize(
        Statement);

    for (const auto& Key:Keys)
    {
        bool bFound = false;
        FOGKnowledgeFactRecord Fact;
        if (!ReadKnowledgeFactByStorageKey(
                OwnerEntityId,Key.Key,Key.Subject,Key.Spelling,
                bFound,
                Fact,
                OutError) ||
            !bFound)
        {
            if (OutError.IsEmpty())
            {
                OutError =
                    TEXT("Knowledge fact disappeared during owner-list read.");
            }
            OutFacts.Reset();
            return false;
        }
        OutFacts.Add(
            MoveTemp(
                Fact));
    }

    return true;
}
