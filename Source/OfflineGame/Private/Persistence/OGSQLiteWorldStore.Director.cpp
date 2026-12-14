#include "Persistence/OGSQLiteWorldStore.h"
#include "Persistence/OGSQLiteExactInteger.h"

#include "Dom/JsonObject.h"
#include "Events/OGWorldEvent.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "sqlite/sqlite3.h"

namespace
{
bool BindDirectorText(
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

FString DirectorColumnText(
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

FOGEntityId ParseDirectorEntityId(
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

bool BindOptionalDirectorContentId(
    sqlite3_stmt* Statement,
    int32 Index,
    const FOGContentId& ContentId)
{
    return ContentId.IsValid()
        ? BindDirectorText(
            Statement,
            Index,
            ContentId.ToString())
        : sqlite3_bind_null(
            Statement,
            Index) == SQLITE_OK;
}

bool BindOptionalDirectorTick(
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

bool ReadDirectorCount(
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
            TEXT("Failed to prepare migration 0011 validation query.");
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step != SQLITE_ROW)
    {
        OutError =
            TEXT("Failed to execute migration 0011 validation query.");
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
}

bool FOGSQLiteWorldStore::UpsertWorldDirectorSchedule(
    const FOGWorldDirectorScheduleRecord& Schedule,
    int64 CreatedWorldTick,
    FString& OutError,
    const FOGEntityId& DelayReceiptId,
    const FOGDirectorLifecycleWriteAuthority* LifecycleAuthority)
{
    OutError.Reset();

    if (!Schedule.ScheduleId.IsValid() ||
        !Schedule.ContentId.IsValid() ||
        Schedule.Status.IsNone() || CreatedWorldTick < 0 ||
        (!Schedule.TemplateId.IsEmpty() && !Schedule.TemplateId.IsValid()) ||
        (Schedule.bHasEligibleSinceWorldTick && Schedule.bHasScheduledStartWorldTick &&
         Schedule.EligibleSinceWorldTick > Schedule.ScheduledStartWorldTick) ||
        (Schedule.bHasEligibleSinceWorldTick && Schedule.bHasLatestStartWorldTick &&
         Schedule.EligibleSinceWorldTick > Schedule.LatestStartWorldTick) ||
        (Schedule.bHasEligibleSinceWorldTick &&
         Schedule.EligibleSinceWorldTick < 0) ||
        (Schedule.bHasScheduledStartWorldTick &&
         Schedule.ScheduledStartWorldTick < 0) ||
        (Schedule.bHasLatestStartWorldTick &&
         Schedule.LatestStartWorldTick < 0) ||
        (Schedule.bHasScheduledStartWorldTick &&
         Schedule.bHasLatestStartWorldTick &&
         Schedule.ScheduledStartWorldTick >
             Schedule.LatestStartWorldTick))
    {
        OutError =
            TEXT("World Director schedule is invalid.");
        return false;
    }

    const bool bCanPublishLifecycle = LifecycleAuthority && IsWriteTransactionActive();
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
            if (!RollbackTransaction(RollbackError)) OutError += TEXT(" | Rollback: ") + RollbackError;
            return false;
        };

    FString Error;
    bool bPriorFound = false, bHasRetimingProof = false;
    FOGWorldDirectorScheduleRecord Prior;
    if (!TryReadWorldDirectorSchedule(Schedule.ScheduleId, bPriorFound, Prior, Error)) return Fail(Error);
    const bool bRetiming = bPriorFound &&
        (Prior.bHasScheduledStartWorldTick != Schedule.bHasScheduledStartWorldTick ||
         (Prior.bHasScheduledStartWorldTick && Prior.ScheduledStartWorldTick != Schedule.ScheduledStartWorldTick));
    if (bRetiming)
    {
        bool bReceiptFound = false;
        FOGWorldEvent Receipt;
        TSharedPtr<FJsonObject> Audit;
        if (!DelayReceiptId.IsValid())
            return Fail(TEXT("Retiming requires its exact World Director delay receipt."));
        if (!TryReadWorldEvent(DelayReceiptId, bReceiptFound, Receipt, Error)) return Fail(Error);
        if (!bReceiptFound || Receipt.EventId != DelayReceiptId ||
            Receipt.EventType != TEXT("world_director.delayed") ||
            Receipt.PrimaryEntity != Schedule.ScheduleId || Receipt.WorldTick != CreatedWorldTick ||
            !Prior.bHasScheduledStartWorldTick || !Prior.bHasLatestStartWorldTick ||
            !Schedule.bHasScheduledStartWorldTick || CreatedWorldTick >= Prior.ScheduledStartWorldTick ||
            (Prior.bHasEligibleSinceWorldTick && CreatedWorldTick < Prior.EligibleSinceWorldTick) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson), Audit) || !Audit)
            return Fail(TEXT("Director retiming does not match the canonical timing decision."));
        const auto Matches = [&Audit](const TCHAR* Field, int64 Tick)
        {
            FString Exact;
            return Audit->TryGetStringField(Field, Exact) && Exact == LexToString(Tick);
        };
        bHasRetimingProof = Matches(TEXT("decision_tick_i64"), CreatedWorldTick) &&
            Matches(TEXT("previous_start_i64"), Prior.ScheduledStartWorldTick) &&
            Matches(TEXT("new_start_i64"), Schedule.ScheduledStartWorldTick) &&
            Matches(TEXT("latest_start_i64"), Prior.LatestStartWorldTick);
        if (!bHasRetimingProof) return Fail(TEXT("Director timing receipt has different exact authored bounds."));
    }

    if (!UpsertEntity(
            Schedule.ScheduleId,
            TEXT("world_director_schedule"),
            CreatedWorldTick,
            TEXT("{}"),
            Error))
    {
        return Fail(Error);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO world_director_schedule("
        "schedule_entity_id, content_id, template_content_id, status, "
        "eligible_since_world_tick, scheduled_start_world_tick, latest_start_world_tick, "
        "resolution_seed, decision_provenance_json"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9 "
        "WHERE (?4 = 'scheduled' AND ?11 = 1) "
        "OR EXISTS (SELECT 1 FROM world_director_schedule WHERE schedule_entity_id = ?1) "
        "ON CONFLICT(schedule_entity_id) DO UPDATE SET "
        "status = excluded.status, "
        "scheduled_start_world_tick = excluded.scheduled_start_world_tick "
        "WHERE world_director_schedule.content_id = excluded.content_id "
        "AND world_director_schedule.template_content_id IS excluded.template_content_id "
        "AND world_director_schedule.eligible_since_world_tick IS excluded.eligible_since_world_tick "
        "AND world_director_schedule.latest_start_world_tick IS excluded.latest_start_world_tick "
        "AND world_director_schedule.resolution_seed = excluded.resolution_seed "
        "AND excluded.decision_provenance_json = world_director_schedule.decision_provenance_json "
        "AND ((world_director_schedule.status = 'scheduled' AND excluded.status = 'scheduled' "
        "AND (excluded.scheduled_start_world_tick IS world_director_schedule.scheduled_start_world_tick "
        "OR (?10 = 1 AND excluded.scheduled_start_world_tick > world_director_schedule.scheduled_start_world_tick))) "
        "OR (excluded.scheduled_start_world_tick IS world_director_schedule.scheduled_start_world_tick "
        "AND (excluded.status = world_director_schedule.status "
        "OR (?11 = 1 AND ((world_director_schedule.status = 'scheduled' AND excluded.status = 'active') "
        "OR (world_director_schedule.status = 'active' AND excluded.status = 'completed'))))))";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(TEXT("Prepare World Director schedule upsert")));
    }

    const bool bSucceeded =
        BindDirectorText(
            Statement,
            1,
            Schedule.ScheduleId.ToString()) &&
        BindDirectorText(
            Statement,
            2,
            Schedule.ContentId.ToString()) &&
        BindOptionalDirectorContentId(
            Statement,
            3,
            Schedule.TemplateId) &&
        BindDirectorText(
            Statement,
            4,
            Schedule.Status.ToString()) &&
        BindOptionalDirectorTick(
            Statement,
            5,
            Schedule.bHasEligibleSinceWorldTick,
            Schedule.EligibleSinceWorldTick) &&
        BindOptionalDirectorTick(
            Statement,
            6,
            Schedule.bHasScheduledStartWorldTick,
            Schedule.ScheduledStartWorldTick) &&
        BindOptionalDirectorTick(
            Statement,
            7,
            Schedule.bHasLatestStartWorldTick,
            Schedule.LatestStartWorldTick) &&
        sqlite3_bind_int64(
            Statement,
            8,
            Schedule.ResolutionSeed) == SQLITE_OK &&
        BindDirectorText(
            Statement,
            9,
            Schedule.DecisionProvenanceJson.IsEmpty()
                ? TEXT("{}")
                : Schedule.DecisionProvenanceJson) &&
        sqlite3_bind_int(Statement, 10, bHasRetimingProof ? 1 : 0) == SQLITE_OK &&
        sqlite3_bind_int(Statement, 11, bCanPublishLifecycle ? 1 : 0) == SQLITE_OK &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    const bool bUpdated = bSucceeded && sqlite3_changes(Database) == 1;
    const FString SqlError = bUpdated ? FString() :
        (bSucceeded ? TEXT("Director schedule origin, authored bounds and committed lifecycle cannot be rewritten.") :
            LastError(TEXT("Upsert World Director schedule")));
    sqlite3_finalize(Statement);

    if (!bUpdated)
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

bool FOGSQLiteWorldStore::VisitDirectorQueueKeys(const TArray<FOGEntityId>& Order,
    TFunctionRef<bool(int32,const FOGDirectorQueueKey&)> Visit,bool& bSupported,FString& Error) const
{
    bSupported=true;
    if (Order.IsEmpty()) return true;
    sqlite3_stmt* Statement=nullptr;
    // One prepared ID seek, reused without copying even an overdue order's
    // potentially large decision history into the scheduling working set.
    if (sqlite3_prepare_v2(Database,
        "SELECT content_id,status,scheduled_start_world_tick,resolution_seed "
        "FROM world_director_schedule WHERE schedule_entity_id=?;",-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare registered Director schedule keys")); return false; }
    ON_SCOPE_EXIT { sqlite3_finalize(Statement); };
    for (int32 Index=0;Index<Order.Num();++Index)
    {
        FOGDirectorQueueKey Key;
        Key.ScheduleId=Order[Index];
        if (!Key.ScheduleId.IsValid())
        { Error=TEXT("World Director schedule lookup requires a valid ID."); return false; }
        if (!BindDirectorText(Statement,1,Key.ScheduleId.ToString()))
        { Error=LastError(TEXT("Bind registered Director schedule key")); return false; }
        const int32 Step=sqlite3_step(Statement);
        if (Step==SQLITE_DONE)
        { Error=TEXT("Persisted due action references a missing Director schedule."); return false; }
        if (Step!=SQLITE_ROW)
        { Error=LastError(TEXT("Read registered Director schedule key")); return false; }
        Key.ContentId=FOGContentId(DirectorColumnText(Statement,0));
        Key.Status=FName(*DirectorColumnText(Statement,1));
        Key.bHasStart=sqlite3_column_type(Statement,2)!=SQLITE_NULL;
        if (Key.bHasStart) Key.Start=sqlite3_column_int64(Statement,2);
        Key.Seed=sqlite3_column_int64(Statement,3);
        if (!Key.ContentId.IsValid() || Key.Status.IsNone())
        { Error=TEXT("Stored World Director schedule is invalid."); return false; }
        if (sqlite3_reset(Statement)!=SQLITE_OK)
        { Error=LastError(TEXT("Release registered Director schedule key")); return false; }
        if (!Visit(Index,Key)) return false;
    }
    return true;
}

bool FOGSQLiteWorldStore::TryReadWorldDirectorSchedule(
    const FOGEntityId& ScheduleId,
    bool& bOutFound,
    FOGWorldDirectorScheduleRecord& OutSchedule,
    FString& OutError) const
{
    bOutFound = false;
    OutSchedule =
        FOGWorldDirectorScheduleRecord();
    OutError.Reset();

    if (!ScheduleId.IsValid())
    {
        OutError =
            TEXT("World Director schedule lookup requires a valid ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT content_id, template_content_id, status, eligible_since_world_tick, "
        "scheduled_start_world_tick, latest_start_world_tick, resolution_seed, "
        "decision_provenance_json "
        "FROM world_director_schedule WHERE schedule_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare World Director schedule read"));
        return false;
    }

    if (!BindDirectorText(
            Statement,
            1,
            ScheduleId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind World Director schedule read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        bOutFound = true;
        OutSchedule.ScheduleId =
            ScheduleId;
        OutSchedule.ContentId =
            FOGContentId(
                DirectorColumnText(
                    Statement,
                    0));

        const FString TemplateId =
            DirectorColumnText(
                Statement,
                1);
        if (!TemplateId.IsEmpty())
        {
            OutSchedule.TemplateId =
                FOGContentId(TemplateId);
        }

        OutSchedule.Status =
            FName(*DirectorColumnText(
                Statement,
                2));

        if (sqlite3_column_type(
                Statement,
                3) != SQLITE_NULL)
        {
            OutSchedule.bHasEligibleSinceWorldTick =
                true;
            OutSchedule.EligibleSinceWorldTick =
                sqlite3_column_int64(
                    Statement,
                    3);
        }

        if (sqlite3_column_type(
                Statement,
                4) != SQLITE_NULL)
        {
            OutSchedule.bHasScheduledStartWorldTick =
                true;
            OutSchedule.ScheduledStartWorldTick =
                sqlite3_column_int64(
                    Statement,
                    4);
        }

        if (sqlite3_column_type(
                Statement,
                5) != SQLITE_NULL)
        {
            OutSchedule.bHasLatestStartWorldTick =
                true;
            OutSchedule.LatestStartWorldTick =
                sqlite3_column_int64(
                    Statement,
                    5);
        }

        OutSchedule.ResolutionSeed =
            sqlite3_column_int64(
                Statement,
                6);
        OutSchedule.DecisionProvenanceJson =
            DirectorColumnText(
                Statement,
                7);

        if (!OutSchedule.ContentId.IsValid() ||
            OutSchedule.Status.IsNone())
        {
            OutError =
                TEXT("Stored World Director schedule is invalid.");
            sqlite3_finalize(Statement);
            return false;
        }
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(TEXT("Read World Director schedule"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListWorldDirectorSchedulesByContent(
    const FOGContentId& ContentId,
    TArray<FOGWorldDirectorScheduleRecord>& OutSchedules,
    FString& OutError) const
{
    OutSchedules.Reset();
    OutError.Reset();

    if (!ContentId.IsValid())
    {
        OutError =
            TEXT("World Director schedule list requires a valid content ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT schedule_entity_id FROM world_director_schedule "
        "WHERE content_id = ? "
        "ORDER BY scheduled_start_world_tick ASC, schedule_entity_id ASC;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare World Director schedule list"));
        return false;
    }

    if (!BindDirectorText(
            Statement,
            1,
            ContentId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind World Director schedule list"));
        sqlite3_finalize(Statement);
        return false;
    }

    TArray<FOGEntityId> Ids;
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
                LastError(TEXT("Read World Director schedule list"));
            sqlite3_finalize(Statement);
            return false;
        }

        const FOGEntityId Id =
            ParseDirectorEntityId(
                DirectorColumnText(
                    Statement,
                    0));
        if (!Id.IsValid())
        {
            OutError =
                TEXT("Stored Director schedule list contains an invalid ID.");
            sqlite3_finalize(Statement);
            return false;
        }
        Ids.Add(Id);
    }

    sqlite3_finalize(Statement);

    for (const FOGEntityId& Id : Ids)
    {
        bool bFound = false;
        FOGWorldDirectorScheduleRecord Schedule;
        if (!TryReadWorldDirectorSchedule(
                Id,
                bFound,
                Schedule,
                OutError) ||
            !bFound)
        {
            if (OutError.IsEmpty())
            {
                OutError =
                    TEXT("Director schedule disappeared during list read.");
            }
            OutSchedules.Reset();
            return false;
        }

        OutSchedules.Add(MoveTemp(Schedule));
    }

    return true;
}

bool FOGSQLiteWorldStore::UpsertContentUnlockState(
    const FOGContentUnlockStateRecord& Unlock,
    FString& OutError,
    const FOGDirectorLifecycleWriteAuthority* ReleaseAuthority)
{
    OutError.Reset();

    if (!Unlock.ContentId.IsValid() ||
        Unlock.State.IsNone() ||
        (Unlock.bHasEligibleWorldTick &&
         Unlock.EligibleWorldTick < 0) ||
        (Unlock.bHasReleasedWorldTick &&
         Unlock.ReleasedWorldTick < 0) ||
        (Unlock.bHasEligibleWorldTick &&
         Unlock.bHasReleasedWorldTick &&
         Unlock.ReleasedWorldTick <
             Unlock.EligibleWorldTick))
    {
        OutError =
            TEXT("Content unlock state is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO content_unlock_state("
        "content_id, state, eligible_world_tick, released_world_tick, state_json"
        ") SELECT ?1, ?2, ?3, ?4, ?5 WHERE "
        "(?2 = 'sealed' AND ?3 IS NULL AND ?4 IS NULL) OR "
        "(?2 = 'eligible' AND typeof(?3) = 'integer' AND ?3 >= 0 AND ?4 IS NULL "
        "AND (?6 = 1 OR EXISTS(SELECT 1 FROM content_unlock_state AS prior WHERE prior.content_id = ?1 "
        "AND lower(prior.state) = 'eligible' AND prior.eligible_world_tick IS ?3))) OR "
        "(?2 = 'released' AND typeof(?3) = 'integer' AND typeof(?4) = 'integer' "
        "AND ?3 >= 0 AND ?4 >= ?3 "
        "AND EXISTS(SELECT 1 FROM content_unlock_state AS prior WHERE prior.content_id = ?1 "
        "AND (lower(prior.state) = 'released' OR (?6 = 1 AND lower(prior.state) = 'eligible')))) "
        "ON CONFLICT(content_id) DO UPDATE SET "
        "state = excluded.state, "
        "eligible_world_tick = COALESCE(content_unlock_state.eligible_world_tick, excluded.eligible_world_tick), "
        "released_world_tick = COALESCE(content_unlock_state.released_world_tick, excluded.released_world_tick), "
        "state_json = excluded.state_json "
        "WHERE (lower(content_unlock_state.state) = excluded.state "
        "OR (lower(content_unlock_state.state) = 'sealed' AND excluded.state = 'eligible') "
        "OR (lower(content_unlock_state.state) = 'eligible' AND excluded.state = 'released')) "
        "AND (content_unlock_state.eligible_world_tick IS NULL "
        "OR content_unlock_state.eligible_world_tick IS excluded.eligible_world_tick) "
        "AND (lower(content_unlock_state.state) != 'released' OR content_unlock_state.released_world_tick IS NOT NULL) "
        "AND (content_unlock_state.released_world_tick IS NULL "
        "OR content_unlock_state.released_world_tick IS excluded.released_world_tick);";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare content unlock upsert"));
        return false;
    }

    const bool bSucceeded =
        BindDirectorText(
            Statement,
            1,
            Unlock.ContentId.ToString()) &&
        BindDirectorText(
            Statement,
            2,
            Unlock.State.ToString().ToLower()) &&
        BindOptionalDirectorTick(
            Statement,
            3,
            Unlock.bHasEligibleWorldTick,
            Unlock.EligibleWorldTick) &&
        BindOptionalDirectorTick(
            Statement,
            4,
            Unlock.bHasReleasedWorldTick,
            Unlock.ReleasedWorldTick) &&
        BindDirectorText(
            Statement,
            5,
            Unlock.StateJson.IsEmpty()
                ? TEXT("{}")
                : Unlock.StateJson) &&
        sqlite3_bind_int(Statement, 6, ReleaseAuthority && IsWriteTransactionActive() ? 1 : 0) == SQLITE_OK &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    const bool bUpdated = bSucceeded && sqlite3_changes(Database) == 1;
    if (!bUpdated)
    {
        OutError =
            bSucceeded ? TEXT("Content unlock transition or first eligibility/release evidence is invalid.") :
                LastError(TEXT("Upsert content unlock state"));
    }

    sqlite3_finalize(Statement);
    return bUpdated;
}

bool FOGSQLiteWorldStore::TryReadContentUnlockState(
    const FOGContentId& ContentId,
    bool& bOutFound,
    FOGContentUnlockStateRecord& OutUnlock,
    FString& OutError) const
{
    bOutFound = false;
    OutUnlock =
        FOGContentUnlockStateRecord();
    OutError.Reset();

    if (!ContentId.IsValid())
    {
        OutError =
            TEXT("Content unlock lookup requires a valid content ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT state, eligible_world_tick, released_world_tick, state_json "
        "FROM content_unlock_state WHERE content_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare content unlock read"));
        return false;
    }

    if (!BindDirectorText(
            Statement,
            1,
            ContentId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind content unlock read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        // SQLite INTEGER affinity is not strict: migrated/imported rows may
        // contain TEXT or REAL values. Never let implicit coercion manufacture
        // the first-release tick that authorizes World package discovery.
        const int EligibleType=sqlite3_column_type(Statement,1);
        const int ReleasedType=sqlite3_column_type(Statement,2);
        if ((EligibleType!=SQLITE_NULL && EligibleType!=SQLITE_INTEGER) ||
            (ReleasedType!=SQLITE_NULL && ReleasedType!=SQLITE_INTEGER))
        {
            bOutFound = false;
            OutError = TEXT("Stored Director unlock chronology does not contain exact integer ticks.");
            sqlite3_finalize(Statement);
            return false;
        }
        bOutFound = true;
        OutUnlock.ContentId =
            ContentId;
        OutUnlock.State =
            FName(*DirectorColumnText(
                Statement,
                0));

        if (EligibleType!=SQLITE_NULL)
        {
            OutUnlock.bHasEligibleWorldTick =
                true;
            OutUnlock.EligibleWorldTick =
                sqlite3_column_int64(
                    Statement,
                    1);
        }

        if (ReleasedType!=SQLITE_NULL)
        {
            OutUnlock.bHasReleasedWorldTick =
                true;
            OutUnlock.ReleasedWorldTick =
                sqlite3_column_int64(
                    Statement,
                    2);
        }

        OutUnlock.StateJson =
            DirectorColumnText(
                Statement,
                3);

        if (OutUnlock.State.IsNone())
        {
            OutError =
                TEXT("Stored content unlock state is invalid.");
            sqlite3_finalize(Statement);
            return false;
        }
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(TEXT("Read content unlock state"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertOfflineSimulationState(
    const FOGOfflineSimulationStateRecord& State,
    FString& OutError)
{
    OutError.Reset();

    if (!State.ScopeEntityId.IsValid() ||
        State.LastActiveWorldTick < 0 ||
        State.LastCatchupWorldTick < 0)
    {
        OutError =
            TEXT("Offline simulation state is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO offline_simulation_state("
        "scope_entity_id, last_active_world_tick, last_catchup_world_tick, governor_state_json"
        ") SELECT ?1, ?2, ?3, ?4 FROM entities scope "
        "WHERE scope.id = ?1 AND typeof(scope.created_world_tick) = 'integer' "
        "AND scope.created_world_tick BETWEEN 0 AND MIN(?2, ?3) "
        "ON CONFLICT(scope_entity_id) DO UPDATE SET "
        "last_active_world_tick = excluded.last_active_world_tick, "
        "last_catchup_world_tick = excluded.last_catchup_world_tick, "
        "governor_state_json = excluded.governor_state_json "
        "WHERE typeof(offline_simulation_state.last_active_world_tick) = 'integer' "
        "AND typeof(offline_simulation_state.last_catchup_world_tick) = 'integer' "
        "AND offline_simulation_state.last_active_world_tick BETWEEN 0 AND excluded.last_active_world_tick "
        "AND offline_simulation_state.last_catchup_world_tick BETWEEN 0 AND excluded.last_catchup_world_tick;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare offline simulation upsert"));
        return false;
    }

    const bool bSucceeded =
        BindDirectorText(
            Statement,
            1,
            State.ScopeEntityId.ToString()) &&
        sqlite3_bind_int64(
            Statement,
            2,
            State.LastActiveWorldTick) == SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            3,
            State.LastCatchupWorldTick) == SQLITE_OK &&
        BindDirectorText(
            Statement,
            4,
            State.GovernorStateJson.IsEmpty()
                ? TEXT("{}")
                : State.GovernorStateJson) &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    const bool bUpdated = bSucceeded && sqlite3_changes(Database) == 1;
    if (!bUpdated)
    {
        OutError =
            bSucceeded ? TEXT("Offline simulation history requires a scope that already exists and cannot move backward or overwrite a malformed boundary.") :
                LastError(TEXT("Upsert offline simulation state"));
    }

    sqlite3_finalize(Statement);
    return bUpdated;
}

bool FOGSQLiteWorldStore::TryReadOfflineSimulationState(
    const FOGEntityId& ScopeEntityId,
    bool& bOutFound,
    FOGOfflineSimulationStateRecord& OutState,
    FString& OutError) const
{
    bOutFound = false;
    OutState =
        FOGOfflineSimulationStateRecord();
    OutError.Reset();

    if (!ScopeEntityId.IsValid())
    {
        OutError =
            TEXT("Offline simulation lookup requires a valid scope entity.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT last_active_world_tick, last_catchup_world_tick, governor_state_json "
        "FROM offline_simulation_state WHERE scope_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare offline simulation read"));
        return false;
    }

    if (!BindDirectorText(
            Statement,
            1,
            ScopeEntityId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind offline simulation read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        if (!OGSQLiteExactInteger::InRange(Statement, 0, 0, MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement, 1, 0, MAX_int64))
        {
            OutError = TEXT("Stored offline simulation scope contains an invalid canonical boundary.");
            sqlite3_finalize(Statement);
            return false;
        }
        bOutFound = true;
        OutState.ScopeEntityId =
            ScopeEntityId;
        OutState.LastActiveWorldTick =
            sqlite3_column_int64(
                Statement,
                0);
        OutState.LastCatchupWorldTick =
            sqlite3_column_int64(
                Statement,
                1);
        OutState.GovernorStateJson =
            DirectorColumnText(
                Statement,
                2);
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(TEXT("Read offline simulation state"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ValidateRealityTimeDirectorMigration0011(
    FString& OutError) const
{
    OutError.Reset();

    int32 InvalidTimeDomains = 0;
    if (!ReadDirectorCount(
            Database,
            "SELECT COUNT(*) FROM time_domains "
            "WHERE rate_numerator <= 0 OR rate_denominator <= 0 "
            "OR time_domain_entity_id = parent_time_domain_entity_id;",
            InvalidTimeDomains,
            OutError))
    {
        return false;
    }

    if (InvalidTimeDomains != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0011 produced %d invalid Time Domain rows."),
            InvalidTimeDomains);
        return false;
    }

    int32 InvalidRealityParents = 0;
    if (!ReadDirectorCount(
            Database,
            "SELECT COUNT(*) FROM reality_nodes "
            "WHERE reality_entity_id = parent_reality_entity_id;",
            InvalidRealityParents,
            OutError))
    {
        return false;
    }

    if (InvalidRealityParents != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0011 produced %d self-parented Reality nodes."),
            InvalidRealityParents);
        return false;
    }

    int32 InvalidJunctions = 0;
    if (!ReadDirectorCount(
            Database,
            "SELECT COUNT(*) FROM junctions "
            "WHERE from_reality_entity_id = to_reality_entity_id "
            "OR stability_bps < 0 OR stability_bps > 10000;",
            InvalidJunctions,
            OutError))
    {
        return false;
    }

    if (InvalidJunctions != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0011 produced %d invalid Junction rows."),
            InvalidJunctions);
        return false;
    }

    int32 InvalidSchedules = 0;
    if (!ReadDirectorCount(
            Database,
            "SELECT COUNT(*) FROM world_director_schedule "
            "WHERE scheduled_start_world_tick IS NOT NULL "
            "AND latest_start_world_tick IS NOT NULL "
            "AND scheduled_start_world_tick > latest_start_world_tick;",
            InvalidSchedules,
            OutError))
    {
        return false;
    }

    if (InvalidSchedules != 0)
    {
        OutError = FString::Printf(
            TEXT("Migration 0011 produced %d schedules beyond authored latest-start bounds."),
            InvalidSchedules);
        return false;
    }

    return true;
}
