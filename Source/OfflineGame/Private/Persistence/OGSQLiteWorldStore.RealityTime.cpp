#include "Persistence/OGSQLiteWorldStore.h"

#include "sqlite/sqlite3.h"
#include "Persistence/OGSQLiteExactInteger.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool BindRealityText(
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

FString RealityColumnText(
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

FOGEntityId ParseRealityEntityId(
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

bool BindOptionalRealityEntityId(
    sqlite3_stmt* Statement,
    int32 Index,
    const FOGEntityId& EntityId)
{
    return EntityId.IsValid()
        ? BindRealityText(
            Statement,
            Index,
            EntityId.ToString())
        : sqlite3_bind_null(
            Statement,
            Index) == SQLITE_OK;
}

bool BindOptionalRealityContentId(
    sqlite3_stmt* Statement,
    int32 Index,
    const FOGContentId& ContentId)
{
    return ContentId.IsValid()
        ? BindRealityText(
            Statement,
            Index,
            ContentId.ToString())
        : sqlite3_bind_null(
            Statement,
            Index) == SQLITE_OK;
}

bool BindOptionalRealityTick(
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
}

bool FOGSQLiteWorldStore::UpsertTimeDomain(
    const FOGTimeDomainRecord& Domain,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (CreatedWorldTick < 0 || !Domain.TimeDomainId.IsValid() ||
        Domain.RateNumerator <= 0 ||
        Domain.RateDenominator <= 0 ||
        (Domain.ParentTimeDomainId.IsValid() &&
         Domain.ParentTimeDomainId ==
             Domain.TimeDomainId))
    {
        OutError =
            TEXT("Time Domain record is invalid.");
        return false;
    }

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

    FString Error,ExistingJson;
    bool Found=false;
    FName ExistingKind;
    int64 ExistingRevision=0;
    if (!TryReadEntity(Domain.TimeDomainId,Found,ExistingKind,ExistingJson,ExistingRevision,Error))
        return Fail(Error);
    if (Found && ExistingKind!=TEXT("time_domain"))
        return Fail(TEXT("Time Domain identity belongs to another canonical entity kind."));
    if (!UpsertEntity(
            Domain.TimeDomainId,
            TEXT("time_domain"),
            CreatedWorldTick,
            TEXT("{}"),
            Error))
    {
        return Fail(Error);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        // Containment must reach a root. UNION also terminates on retained legacy cycles.
        "WITH RECURSIVE parent_chain(id,parent_id) AS ("
        "SELECT time_domain_entity_id,parent_time_domain_entity_id FROM time_domains WHERE time_domain_entity_id=?2 "
        "UNION SELECT p.time_domain_entity_id,p.parent_time_domain_entity_id FROM time_domains p "
        "JOIN parent_chain a ON p.time_domain_entity_id=a.parent_id"
        ") INSERT INTO time_domains("
        "time_domain_entity_id, parent_time_domain_entity_id, "
        "rate_numerator, rate_denominator, parent_epoch_tick, "
        "local_epoch_tick, calendar_content_id, state_json"
        ") SELECT ?1,?2,?3,?4,?5,?6,?7,?8 "
        "WHERE NOT EXISTS (SELECT 1 FROM time_domain_mapping_history "
        "WHERE time_domain_entity_id=?1 AND effective_world_tick>?9) "
        "AND EXISTS (SELECT 1 FROM entities WHERE id=?1 AND typeof(created_world_tick)='integer' "
        "AND created_world_tick BETWEEN 0 AND ?9) AND (?2 IS NULL OR ("
        "EXISTS (SELECT 1 FROM parent_chain WHERE parent_id IS NULL) "
        "AND NOT EXISTS (SELECT 1 FROM parent_chain WHERE id=?1) "
        "AND NOT EXISTS (SELECT 1 FROM parent_chain a LEFT JOIN entities e ON e.id=a.id "
        "WHERE typeof(e.created_world_tick)<>'integer' OR e.created_world_tick NOT BETWEEN 0 AND ?9))) "
        "ON CONFLICT(time_domain_entity_id) DO UPDATE SET "
        "parent_time_domain_entity_id = excluded.parent_time_domain_entity_id, "
        "rate_numerator = excluded.rate_numerator, "
        "rate_denominator = excluded.rate_denominator, "
        "parent_epoch_tick = excluded.parent_epoch_tick, "
        "local_epoch_tick = excluded.local_epoch_tick, "
        "calendar_content_id = excluded.calendar_content_id, "
        "state_json = excluded.state_json;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(TEXT("Prepare Time Domain upsert")));
    }

    const bool bSucceeded =
        BindRealityText(
            Statement,
            1,
            Domain.TimeDomainId.ToString()) &&
        BindOptionalRealityEntityId(
            Statement,
            2,
            Domain.ParentTimeDomainId) &&
        sqlite3_bind_int64(
            Statement,
            3,
            Domain.RateNumerator) == SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            4,
            Domain.RateDenominator) == SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            5,
            Domain.ParentEpochTick) == SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            6,
            Domain.LocalEpochTick) == SQLITE_OK &&
        BindOptionalRealityContentId(
            Statement,
            7,
            Domain.CalendarId) &&
        BindRealityText(
            Statement,
            8,
            Domain.StateJson.IsEmpty()
                ? TEXT("{}")
                : Domain.StateJson) &&
        sqlite3_bind_int64(Statement, 9, CreatedWorldTick) == SQLITE_OK &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    const FString SqlError =
        bSucceeded
            ? FString()
            : LastError(TEXT("Upsert Time Domain"));
    const bool bApplied = bSucceeded && sqlite3_changes(Database) == 1;
    sqlite3_finalize(Statement);

    if (!bSucceeded)
    {
        return Fail(SqlError);
    }

    if (!bApplied)
    {
        return Fail(TEXT("Time Domain and its acyclic parent hierarchy must exist at the write tick."));
    }

    const char* MappingSql =
        "INSERT INTO time_domain_mapping_history "
        "(time_domain_entity_id,effective_world_tick,parent_time_domain_entity_id,rate_numerator,rate_denominator,"
        "parent_epoch_tick,local_epoch_tick,calendar_content_id) "
        "SELECT d.time_domain_entity_id,?2,d.parent_time_domain_entity_id,d.rate_numerator,d.rate_denominator,"
        "d.parent_epoch_tick,d.local_epoch_tick,d.calendar_content_id FROM time_domains d "
        "WHERE d.time_domain_entity_id=?1 AND NOT EXISTS (SELECT 1 FROM time_domain_mapping_history h "
        "WHERE h.time_domain_entity_id=?1 AND h.effective_world_tick=(SELECT max(effective_world_tick) "
        "FROM time_domain_mapping_history WHERE time_domain_entity_id=?1) "
        "AND h.parent_time_domain_entity_id IS d.parent_time_domain_entity_id "
        "AND h.rate_numerator=d.rate_numerator AND h.rate_denominator=d.rate_denominator "
        "AND h.parent_epoch_tick=d.parent_epoch_tick AND h.local_epoch_tick=d.local_epoch_tick "
        "AND h.calendar_content_id IS d.calendar_content_id) "
        "ON CONFLICT(time_domain_entity_id,effective_world_tick) DO UPDATE SET "
        "parent_time_domain_entity_id=excluded.parent_time_domain_entity_id,rate_numerator=excluded.rate_numerator,"
        "rate_denominator=excluded.rate_denominator,parent_epoch_tick=excluded.parent_epoch_tick,"
        "local_epoch_tick=excluded.local_epoch_tick,calendar_content_id=excluded.calendar_content_id;";
    if (sqlite3_prepare_v2(Database,MappingSql,-1,&Statement,nullptr)!=SQLITE_OK)
        return Fail(LastError(TEXT("Prepare exact Time Domain mapping write")));
    const bool bMappingSaved=BindRealityText(Statement,1,Domain.TimeDomainId.ToString()) &&
        sqlite3_bind_int64(Statement,2,CreatedWorldTick)==SQLITE_OK && sqlite3_step(Statement)==SQLITE_DONE;
    const FString MappingError=bMappingSaved?FString():LastError(TEXT("Write exact Time Domain mapping"));
    sqlite3_finalize(Statement);
    if (!bMappingSaved) return Fail(MappingError);

    if (!CommitTransaction(OutError))
    {
        return Fail(FString(OutError));
    }

    return true;
}

bool FOGSQLiteWorldStore::TryReadTimeDomain(
    const FOGEntityId& TimeDomainId,
    bool& bOutFound,
    FOGTimeDomainRecord& OutDomain,
    FString& OutError) const
{
    bOutFound = false;
    OutDomain =
        FOGTimeDomainRecord();
    OutError.Reset();

    if (!TimeDomainId.IsValid())
    {
        OutError =
            TEXT("Time Domain lookup requires a valid ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT parent_time_domain_entity_id, rate_numerator, rate_denominator, "
        "parent_epoch_tick, local_epoch_tick, calendar_content_id, d.state_json, e.created_world_tick "
        "FROM time_domains d JOIN entities e ON e.id=d.time_domain_entity_id WHERE d.time_domain_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Time Domain read"));
        return false;
    }

    if (!BindRealityText(
            Statement,
            1,
            TimeDomainId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Time Domain read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        if (!OGSQLiteExactInteger::InRange(Statement, 1, 1, MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement, 2, 1, MAX_int64) ||
            !OGSQLiteExactInteger::IsExact(Statement, 3) ||
            !OGSQLiteExactInteger::IsExact(Statement, 4) ||
            !OGSQLiteExactInteger::InRange(Statement, 7, 0, MAX_int64))
        {
            OutError = TEXT("Stored Time Domain contains an invalid rational rate, epoch or creation tick.");
            sqlite3_finalize(Statement);
            return false;
        }

        bOutFound = true;
        OutDomain.CreatedWorldTick = sqlite3_column_int64(Statement, 7);
        OutDomain.TimeDomainId =
            TimeDomainId;
        OutDomain.ParentTimeDomainId =
            ParseRealityEntityId(
                RealityColumnText(
                    Statement,
                    0));
        OutDomain.RateNumerator =
            sqlite3_column_int64(
                Statement,
                1);
        OutDomain.RateDenominator =
            sqlite3_column_int64(
                Statement,
                2);
        OutDomain.ParentEpochTick =
            sqlite3_column_int64(
                Statement,
                3);
        OutDomain.LocalEpochTick =
            sqlite3_column_int64(
                Statement,
                4);

        const FString Calendar =
            RealityColumnText(
                Statement,
                5);
        if (!Calendar.IsEmpty())
        {
            OutDomain.CalendarId =
                FOGContentId(Calendar);
        }

        OutDomain.StateJson =
            RealityColumnText(
                Statement,
                6);

        if (OutDomain.RateNumerator <= 0 ||
            OutDomain.RateDenominator <= 0)
        {
            OutError =
                TEXT("Stored Time Domain has an invalid rate.");
            sqlite3_finalize(Statement);
            return false;
        }
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(TEXT("Read Time Domain"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::TryReadTimeDomainMappingAt(const FOGEntityId& Id,int64 Tick,
    FOGTimeDomainRecord& Out,int64& KnownTick,FString& Error) const
{
    Out={}; KnownTick=INDEX_NONE; Error.Reset();
    if (!Id.IsValid() || Tick<0)
    { Error=TEXT("Historical Time Domain projection requires an exact Domain and canonical tick."); return false; }
    sqlite3_stmt* Statement=nullptr;
    const char* Sql =
        "SELECT h.parent_time_domain_entity_id,h.rate_numerator,h.rate_denominator,h.parent_epoch_tick,"
        "h.local_epoch_tick,h.calendar_content_id,h.effective_world_tick,e.created_world_tick "
        "FROM time_domain_mapping_history h JOIN entities e ON e.id=h.time_domain_entity_id "
        "WHERE h.time_domain_entity_id=?1 AND h.effective_world_tick=COALESCE("
        "(SELECT max(effective_world_tick) FROM time_domain_mapping_history WHERE time_domain_entity_id=?1 AND effective_world_tick<=?2),"
        "(SELECT min(effective_world_tick) FROM time_domain_mapping_history WHERE time_domain_entity_id=?1));";
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare historical Time Domain mapping read")); return false; }
    const int32 Step=BindRealityText(Statement,1,Id.ToString()) && sqlite3_bind_int64(Statement,2,Tick)==SQLITE_OK
        ? sqlite3_step(Statement):SQLITE_ERROR;
    if (Step==SQLITE_ROW)
    {
        const auto Parent=ParseRealityEntityId(RealityColumnText(Statement,0));
        const FOGContentId Calendar(RealityColumnText(Statement,5));
        if ((sqlite3_column_type(Statement,0)!=SQLITE_NULL && (!Parent.IsValid() || Parent==Id)) ||
            (sqlite3_column_type(Statement,5)!=SQLITE_NULL && !Calendar.IsValid()) ||
            !OGSQLiteExactInteger::InRange(Statement,1,1,MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement,2,1,MAX_int64) ||
            !OGSQLiteExactInteger::IsExact(Statement,3) || !OGSQLiteExactInteger::IsExact(Statement,4) ||
            !OGSQLiteExactInteger::InRange(Statement,6,0,MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement,7,0,sqlite3_column_int64(Statement,6)))
        { Error=TEXT("Saved historical Time Domain mapping is invalid."); sqlite3_finalize(Statement); return false; }
        KnownTick=sqlite3_column_int64(Statement,6);
        if (KnownTick<=Tick)
        {
            Out.TimeDomainId=Id; Out.ParentTimeDomainId=Parent; Out.CalendarId=Calendar;
            Out.RateNumerator=sqlite3_column_int64(Statement,1); Out.RateDenominator=sqlite3_column_int64(Statement,2);
            Out.ParentEpochTick=sqlite3_column_int64(Statement,3); Out.LocalEpochTick=sqlite3_column_int64(Statement,4);
            Out.CreatedWorldTick=sqlite3_column_int64(Statement,7);
        }
    }
    else if (Step!=SQLITE_DONE) Error=LastError(TEXT("Read historical Time Domain mapping"));
    sqlite3_finalize(Statement);
    return Error.IsEmpty();
}

bool FOGSQLiteWorldStore::TryReadNextTimeDomainMappingTick(const FOGEntityId& Id,int64 Tick,
    TOptional<int64>& Next,FString& Error) const
{
    Next.Reset(); Error.Reset();
    sqlite3_stmt* Statement=nullptr;
    const char* Sql =
        "SELECT min(effective_world_tick) FROM time_domain_mapping_history "
        "WHERE time_domain_entity_id=?1 AND effective_world_tick>?2;";
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare next Time Domain mapping tick")); return false; }
    const bool bRead=BindRealityText(Statement,1,Id.ToString()) &&
        sqlite3_bind_int64(Statement,2,Tick)==SQLITE_OK && sqlite3_step(Statement)==SQLITE_ROW;
    if (!bRead) Error=LastError(TEXT("Read next Time Domain mapping tick"));
    else if (sqlite3_column_type(Statement,0)!=SQLITE_NULL)
    {
        if (OGSQLiteExactInteger::InRange(Statement,0,0,MAX_int64) && sqlite3_column_int64(Statement,0)>Tick)
            Next=sqlite3_column_int64(Statement,0);
        else Error=TEXT("Saved Time Domain mapping tick is not causal and exact.");
    }
    sqlite3_finalize(Statement);
    return Error.IsEmpty();
}

bool FOGSQLiteWorldStore::MigrateTimeDomainMapping0018(FString& Error)
{
    // Do not infer the effective start of the mutable legacy mapping from the
    // Domain entity birth. Only the exact saved clock frontier is an observation.
    bool Found=false; FName Kind; FString Json; int64 Revision=0;
    if (!TryReadEntity(FOGCanonicalClockRuntime::ClockEntityId(),Found,Kind,Json,Revision,Error)) return false;
    if (!Found) return true;
    TSharedPtr<FJsonObject> Clock; FString Tick; int64 Frontier=0;
    if (Kind!=TEXT("runtime.canonical_clock") ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Clock) || !Clock ||
        !Clock->TryGetStringField(TEXT("world_tick"),Tick) || !LexTryParseString(Frontier,*Tick) ||
        Frontier<0 || Tick!=LexToString(Frontier)) return true;

    sqlite3_stmt* Statement=nullptr;
    const char* Sql =
        "INSERT INTO time_domain_mapping_history "
        "SELECT d.time_domain_entity_id,?1,d.parent_time_domain_entity_id,d.rate_numerator,d.rate_denominator,"
        "d.parent_epoch_tick,d.local_epoch_tick,d.calendar_content_id "
        "FROM time_domains d JOIN entities e ON e.id=d.time_domain_entity_id "
        "WHERE typeof(e.created_world_tick)='integer' AND e.created_world_tick BETWEEN 0 AND ?1;";
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare legacy Time Domain frontier capture")); return false; }
    const bool bSaved=sqlite3_bind_int64(Statement,1,Frontier)==SQLITE_OK && sqlite3_step(Statement)==SQLITE_DONE;
    if (!bSaved) Error=LastError(TEXT("Capture legacy Time Domain mapping at saved clock frontier"));
    sqlite3_finalize(Statement);
    return bSaved;
}

bool FOGSQLiteWorldStore::ValidateTimeDomainMappingMigration0018(FString& Error) const
{
    Error.Reset();
    sqlite3_stmt* Statement=nullptr;
    const char* Sql =
        "SELECT 1 FROM time_domain_mapping_history h JOIN entities e ON e.id=h.time_domain_entity_id "
        "JOIN time_domains d ON d.time_domain_entity_id=h.time_domain_entity_id "
        "WHERE typeof(e.created_world_tick)<>'integer' OR e.created_world_tick<0 OR e.created_world_tick>h.effective_world_tick "
        "OR h.parent_time_domain_entity_id=h.time_domain_entity_id OR ("
        "h.effective_world_tick=(SELECT max(effective_world_tick) FROM time_domain_mapping_history "
        "WHERE time_domain_entity_id=h.time_domain_entity_id) AND NOT ("
        "h.parent_time_domain_entity_id IS d.parent_time_domain_entity_id AND h.rate_numerator=d.rate_numerator "
        "AND h.rate_denominator=d.rate_denominator AND h.parent_epoch_tick=d.parent_epoch_tick "
        "AND h.local_epoch_tick=d.local_epoch_tick AND h.calendar_content_id IS d.calendar_content_id)) LIMIT 1;";
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare Time Domain history validation")); return false; }
    const int32 Step=sqlite3_step(Statement);
    if (Step==SQLITE_ROW) Error=TEXT("Canonical Time Domain projection history contradicts the present mapping or its birth.");
    else if (Step!=SQLITE_DONE) Error=LastError(TEXT("Validate Time Domain history"));
    sqlite3_finalize(Statement);
    return Step==SQLITE_DONE;
}

bool FOGSQLiteWorldStore::UpsertRealityNode(
    const FOGRealityNodeRecord& Reality,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!Reality.RealityId.IsValid() ||
        Reality.Kind.IsNone() ||
        (Reality.ParentRealityId.IsValid() &&
         Reality.ParentRealityId ==
             Reality.RealityId))
    {
        OutError =
            TEXT("Reality node record is invalid.");
        return false;
    }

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

    FString Error;
    if (!UpsertEntity(
            Reality.RealityId,
            TEXT("reality_node"),
            CreatedWorldTick,
            TEXT("{}"),
            Error))
    {
        return Fail(Error);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        // Containment must reach a root. UNION also terminates on retained legacy cycles.
        "WITH RECURSIVE parent_chain(id,parent_id) AS ("
        "SELECT reality_entity_id,parent_reality_entity_id FROM reality_nodes WHERE reality_entity_id=?2 "
        "UNION SELECT p.reality_entity_id,p.parent_reality_entity_id FROM reality_nodes p "
        "JOIN parent_chain a ON p.reality_entity_id=a.parent_id"
        ") INSERT INTO reality_nodes("
        "reality_entity_id, parent_reality_entity_id, kind, "
        "world_rank_content_id, time_domain_entity_id, law_profile_content_id, state_json"
        ") SELECT ?1,?2,?3,?4,?5,?6,?7 WHERE ?2 IS NULL OR ("
        "EXISTS (SELECT 1 FROM parent_chain WHERE parent_id IS NULL) "
        "AND NOT EXISTS (SELECT 1 FROM parent_chain WHERE id=?1)) "
        "ON CONFLICT(reality_entity_id) DO UPDATE SET "
        "parent_reality_entity_id = excluded.parent_reality_entity_id, "
        "kind = excluded.kind, "
        "world_rank_content_id = excluded.world_rank_content_id, "
        "time_domain_entity_id = excluded.time_domain_entity_id, "
        "law_profile_content_id = excluded.law_profile_content_id, "
        "state_json = excluded.state_json;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(TEXT("Prepare Reality node upsert")));
    }

    const bool bSucceeded =
        BindRealityText(
            Statement,
            1,
            Reality.RealityId.ToString()) &&
        BindOptionalRealityEntityId(
            Statement,
            2,
            Reality.ParentRealityId) &&
        BindRealityText(
            Statement,
            3,
            Reality.Kind.ToString()) &&
        BindOptionalRealityContentId(
            Statement,
            4,
            Reality.WorldRankId) &&
        BindOptionalRealityEntityId(
            Statement,
            5,
            Reality.TimeDomainId) &&
        BindOptionalRealityContentId(
            Statement,
            6,
            Reality.LawProfileId) &&
        BindRealityText(
            Statement,
            7,
            Reality.StateJson.IsEmpty()
                ? TEXT("{}")
                : Reality.StateJson) &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    const FString SqlError =
        bSucceeded
            ? FString()
            : LastError(TEXT("Upsert Reality node"));
    const bool bApplied = bSucceeded && sqlite3_changes(Database) == 1;
    sqlite3_finalize(Statement);

    if (!bSucceeded)
    {
        return Fail(SqlError);
    }

    if (!bApplied)
    {
        return Fail(TEXT("Reality node parent is missing or does not lead to an acyclic root."));
    }

    if (!CommitTransaction(OutError))
    {
        return Fail(FString(OutError));
    }

    return true;
}

bool FOGSQLiteWorldStore::TryReadRealityNode(
    const FOGEntityId& RealityId,
    bool& bOutFound,
    FOGRealityNodeRecord& OutReality,
    FString& OutError) const
{
    bOutFound = false;
    OutReality =
        FOGRealityNodeRecord();
    OutError.Reset();

    if (!RealityId.IsValid())
    {
        OutError =
            TEXT("Reality-node lookup requires a valid ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT parent_reality_entity_id, kind, world_rank_content_id, "
        "time_domain_entity_id, law_profile_content_id, state_json "
        "FROM reality_nodes WHERE reality_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Reality node read"));
        return false;
    }

    if (!BindRealityText(
            Statement,
            1,
            RealityId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Reality node read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        bOutFound = true;
        OutReality.RealityId =
            RealityId;
        OutReality.ParentRealityId =
            ParseRealityEntityId(
                RealityColumnText(
                    Statement,
                    0));
        OutReality.Kind =
            FName(*RealityColumnText(
                Statement,
                1));

        const FString WorldRank =
            RealityColumnText(
                Statement,
                2);
        if (!WorldRank.IsEmpty())
        {
            OutReality.WorldRankId =
                FOGContentId(WorldRank);
        }

        OutReality.TimeDomainId =
            ParseRealityEntityId(
                RealityColumnText(
                    Statement,
                    3));

        const FString LawProfile =
            RealityColumnText(
                Statement,
                4);
        if (!LawProfile.IsEmpty())
        {
            OutReality.LawProfileId =
                FOGContentId(LawProfile);
        }

        OutReality.StateJson =
            RealityColumnText(
                Statement,
                5);

        if (OutReality.Kind.IsNone())
        {
            OutError =
                TEXT("Stored Reality node has an invalid kind.");
            sqlite3_finalize(Statement);
            return false;
        }
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(TEXT("Read Reality node"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListChildRealityNodes(
    const FOGEntityId& ParentRealityId,
    TArray<FOGRealityNodeRecord>& OutChildren,
    FString& OutError) const
{
    OutChildren.Reset();
    OutError.Reset();

    if (!ParentRealityId.IsValid())
    {
        OutError =
            TEXT("Reality-child list requires a valid parent Reality.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT reality_entity_id FROM reality_nodes "
        "WHERE parent_reality_entity_id = ? "
        "ORDER BY reality_entity_id ASC;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Reality-child list"));
        return false;
    }

    if (!BindRealityText(
            Statement,
            1,
            ParentRealityId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Reality-child list"));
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
                LastError(TEXT("Read Reality-child list"));
            sqlite3_finalize(Statement);
            return false;
        }

        const FOGEntityId ChildId =
            ParseRealityEntityId(
                RealityColumnText(
                    Statement,
                    0));
        if (!ChildId.IsValid())
        {
            OutError =
                TEXT("Stored Reality-child list contains an invalid ID.");
            sqlite3_finalize(Statement);
            return false;
        }

        Ids.Add(ChildId);
    }

    sqlite3_finalize(Statement);

    for (const FOGEntityId& ChildId : Ids)
    {
        bool bFound = false;
        FOGRealityNodeRecord Child;
        if (!TryReadRealityNode(
                ChildId,
                bFound,
                Child,
                OutError) ||
            !bFound)
        {
            if (OutError.IsEmpty())
            {
                OutError =
                    TEXT("Reality child disappeared during list read.");
            }
            OutChildren.Reset();
            return false;
        }

        OutChildren.Add(MoveTemp(Child));
    }

    return true;
}

bool FOGSQLiteWorldStore::UpsertJunction(
    const FOGJunctionRecord& Junction,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!Junction.JunctionId.IsValid() ||
        !Junction.FromRealityId.IsValid() ||
        !Junction.ToRealityId.IsValid() ||
        Junction.FromRealityId ==
            Junction.ToRealityId ||
        Junction.State.IsNone() ||
        CreatedWorldTick < 0 ||
        Junction.StabilityBps < 0 ||
        Junction.StabilityBps > 10000 ||
        (Junction.bHasOpenedWorldTick &&
         Junction.OpenedWorldTick < 0) ||
        (Junction.bHasClosedWorldTick &&
         Junction.ClosedWorldTick < 0) ||
        (Junction.bHasOpenedWorldTick && Junction.bHasClosedWorldTick &&
         Junction.ClosedWorldTick < Junction.OpenedWorldTick))
    {
        OutError =
            TEXT("Junction record is invalid.");
        return false;
    }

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

    FString Error,ExistingJson;
    bool Found=false;
    FName ExistingKind;
    int64 ExistingRevision=0;
    if (!TryReadEntity(Junction.JunctionId,Found,ExistingKind,ExistingJson,ExistingRevision,Error))
        return Fail(Error);
    if (Found && ExistingKind!=TEXT("junction"))
        return Fail(TEXT("Junction identity is already owned by another canonical entity kind."));

    if (!UpsertEntity(
            Junction.JunctionId,
            TEXT("junction"),
            CreatedWorldTick,
            TEXT("{}"),
            Error))
    {
        return Fail(Error);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO junctions("
        "junction_entity_id, from_reality_entity_id, to_reality_entity_id, "
        "state, stability_bps, opened_world_tick, closed_world_tick, requirements_json"
        ") VALUES(?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(junction_entity_id) DO UPDATE SET "
        "from_reality_entity_id = excluded.from_reality_entity_id, "
        "to_reality_entity_id = excluded.to_reality_entity_id, "
        "state = excluded.state, "
        "stability_bps = excluded.stability_bps, "
        "opened_world_tick = excluded.opened_world_tick, "
        "closed_world_tick = excluded.closed_world_tick, "
        "requirements_json = excluded.requirements_json "
        "WHERE (junctions.opened_world_tick IS NULL OR "
        "(typeof(junctions.opened_world_tick)='integer' AND junctions.opened_world_tick>=0)) "
        "AND (junctions.closed_world_tick IS NULL OR "
        "(typeof(junctions.closed_world_tick)='integer' AND junctions.closed_world_tick>=0)) "
        "AND (junctions.opened_world_tick IS NULL OR junctions.closed_world_tick IS NULL "
        "OR junctions.closed_world_tick>=junctions.opened_world_tick) "
        "AND typeof(junctions.stability_bps)='integer' AND junctions.stability_bps BETWEEN 0 AND 10000 "
        "AND ((junctions.opened_world_tick IS NULL AND junctions.closed_world_tick IS NULL AND lower(junctions.state)<>'open') "
        "OR (junctions.from_reality_entity_id=excluded.from_reality_entity_id "
        "AND junctions.to_reality_entity_id=excluded.to_reality_entity_id)) "
        "AND max(coalesce(excluded.opened_world_tick,-1),coalesce(excluded.closed_world_tick,-1)) "
        ">= max(coalesce(junctions.opened_world_tick,-1),coalesce(junctions.closed_world_tick,-1));";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(TEXT("Prepare Junction upsert")));
    }

    const bool bSucceeded =
        BindRealityText(
            Statement,
            1,
            Junction.JunctionId.ToString()) &&
        BindRealityText(
            Statement,
            2,
            Junction.FromRealityId.ToString()) &&
        BindRealityText(
            Statement,
            3,
            Junction.ToRealityId.ToString()) &&
        BindRealityText(
            Statement,
            4,
            Junction.State.ToString()) &&
        sqlite3_bind_int(
            Statement,
            5,
            Junction.StabilityBps) == SQLITE_OK &&
        BindOptionalRealityTick(
            Statement,
            6,
            Junction.bHasOpenedWorldTick,
            Junction.OpenedWorldTick) &&
        BindOptionalRealityTick(
            Statement,
            7,
            Junction.bHasClosedWorldTick,
            Junction.ClosedWorldTick) &&
        BindRealityText(
            Statement,
            8,
            Junction.RequirementsJson.IsEmpty()
                ? TEXT("{}")
                : Junction.RequirementsJson) &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    const FString SqlError =
        bSucceeded
            ? FString()
            : LastError(TEXT("Upsert Junction"));
    const bool bApplied = bSucceeded && sqlite3_changes(Database) == 1;
    sqlite3_finalize(Statement);

    if (!bSucceeded)
    {
        return Fail(SqlError);
    }

    if (!bApplied)
    {
        return Fail(TEXT("Junction cannot rewrite retained endpoints, chronology or an inexact saved transition."));
    }

    if (!CommitTransaction(OutError))
    {
        return Fail(FString(OutError));
    }

    return true;
}

bool FOGSQLiteWorldStore::TryReadJunction(
    const FOGEntityId& JunctionId,
    bool& bOutFound,
    FOGJunctionRecord& OutJunction,
    FString& OutError) const
{
    bOutFound = false;
    OutJunction =
        FOGJunctionRecord();
    OutError.Reset();

    if (!JunctionId.IsValid())
    {
        OutError =
            TEXT("Junction lookup requires a valid ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT from_reality_entity_id, to_reality_entity_id, state, "
        "stability_bps, opened_world_tick, closed_world_tick, requirements_json "
        "FROM junctions WHERE junction_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Junction read"));
        return false;
    }

    if (!BindRealityText(
            Statement,
            1,
            JunctionId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Junction read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        if (!OGSQLiteExactInteger::InRange(Statement, 3, 0, 10000) ||
            (sqlite3_column_type(Statement,4)!=SQLITE_NULL && !OGSQLiteExactInteger::InRange(Statement, 4, 0, MAX_int64)) ||
            (sqlite3_column_type(Statement,5)!=SQLITE_NULL && !OGSQLiteExactInteger::InRange(Statement, 5, 0, MAX_int64)))
        {
            OutError=TEXT("Stored Junction stability or chronology is not an exact bounded integer.");
            sqlite3_finalize(Statement);
            return false;
        }
        bOutFound = true;
        OutJunction.JunctionId =
            JunctionId;
        OutJunction.FromRealityId =
            ParseRealityEntityId(
                RealityColumnText(
                    Statement,
                    0));
        OutJunction.ToRealityId =
            ParseRealityEntityId(
                RealityColumnText(
                    Statement,
                    1));
        OutJunction.State =
            FName(*RealityColumnText(
                Statement,
                2));
        OutJunction.StabilityBps =
            sqlite3_column_int(
                Statement,
                3);

        if (sqlite3_column_type(
                Statement,
                4) != SQLITE_NULL)
        {
            OutJunction.bHasOpenedWorldTick =
                true;
            OutJunction.OpenedWorldTick =
                sqlite3_column_int64(
                    Statement,
                    4);
        }

        if (sqlite3_column_type(
                Statement,
                5) != SQLITE_NULL)
        {
            OutJunction.bHasClosedWorldTick =
                true;
            OutJunction.ClosedWorldTick =
                sqlite3_column_int64(
                    Statement,
                    5);
        }

        OutJunction.RequirementsJson =
            RealityColumnText(
                Statement,
                6);

        if (!OutJunction.FromRealityId.IsValid() ||
            !OutJunction.ToRealityId.IsValid() ||
            OutJunction.FromRealityId == OutJunction.ToRealityId ||
            (OutJunction.bHasOpenedWorldTick && OutJunction.bHasClosedWorldTick &&
             OutJunction.ClosedWorldTick < OutJunction.OpenedWorldTick) ||
            OutJunction.State.IsNone() ||
            OutJunction.StabilityBps < 0 ||
            OutJunction.StabilityBps > 10000)
        {
            bOutFound=false;
            OutJunction=FOGJunctionRecord();
            OutError =
                TEXT("Stored Junction record is invalid.");
            sqlite3_finalize(Statement);
            return false;
        }
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(TEXT("Read Junction"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListJunctionsFromReality(
    const FOGEntityId& FromRealityId,
    TArray<FOGJunctionRecord>& OutJunctions,
    FString& OutError) const
{
    OutJunctions.Reset();
    OutError.Reset();

    if (!FromRealityId.IsValid())
    {
        OutError =
            TEXT("Junction list requires a valid source Reality.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT junction_entity_id FROM junctions "
        "WHERE from_reality_entity_id = ? "
        "ORDER BY junction_entity_id ASC;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(TEXT("Prepare Junction list"));
        return false;
    }

    if (!BindRealityText(
            Statement,
            1,
            FromRealityId.ToString()))
    {
        OutError =
            LastError(TEXT("Bind Junction list"));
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
                LastError(TEXT("Read Junction list"));
            sqlite3_finalize(Statement);
            return false;
        }

        const FOGEntityId Id =
            ParseRealityEntityId(
                RealityColumnText(
                    Statement,
                    0));
        if (!Id.IsValid())
        {
            OutError =
                TEXT("Stored Junction list contains an invalid ID.");
            sqlite3_finalize(Statement);
            return false;
        }
        Ids.Add(Id);
    }

    sqlite3_finalize(Statement);

    for (const FOGEntityId& Id : Ids)
    {
        bool bFound = false;
        FOGJunctionRecord Junction;
        if (!TryReadJunction(
                Id,
                bFound,
                Junction,
                OutError) ||
            !bFound)
        {
            if (OutError.IsEmpty())
            {
                OutError =
                    TEXT("Junction disappeared during list read.");
            }
            OutJunctions.Reset();
            return false;
        }
        OutJunctions.Add(MoveTemp(Junction));
    }

    return true;
}
