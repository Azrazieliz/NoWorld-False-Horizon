#include "Persistence/OGSQLiteWorldStore.h"
#include "sqlite/sqlite3.h"

namespace
{
bool EventPageBindText(sqlite3_stmt* Statement, int32 Index, const FString& Value)
{
    FTCHARToUTF8 Bytes(*Value);
    return sqlite3_bind_text(Statement, Index, Bytes.Get(), Bytes.Length(), SQLITE_TRANSIENT) == SQLITE_OK;
}
FString EventPageColumnText(sqlite3_stmt* Statement, int32 Column)
{
    const auto* Bytes = sqlite3_column_text(Statement, Column);
    return Bytes ? FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes))) : FString();
}
}

bool FOGSQLiteWorldStore::ListWorldEventsAfterEvent(const FOGEntityId& After,int32 Limit,
    TArray<FOGWorldEvent>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    if (!Database || Limit<=0) { Error=TEXT("Canonical receipt ingestion requires a store and a positive work batch."); return false; }
    if (After.IsValid())
    {
        bool Found=false; FOGWorldEvent Anchor;
        if (!TryReadWorldEvent(After,Found,Anchor,Error)) return false;
        if (!Found) { Error=TEXT("The retained canonical receipt cursor no longer exists."); return false; }
    }
    const FString Sql=TEXT("SELECT event_id,event_type,world_tick,primary_entity_id,related_entities_json,payload_json,chronicle_eligible FROM world_events ")+
        (After.IsValid()?FString(TEXT("WHERE rowid>(SELECT rowid FROM world_events WHERE event_id=?) ")):FString())+
        TEXT("ORDER BY rowid ASC LIMIT ?;");
    sqlite3_stmt* Statement=nullptr; FTCHARToUTF8 Query(*Sql);
    if (sqlite3_prepare_v2(Database,Query.Get(),-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare canonical receipt ingestion")); return false; }
    auto Fail=[&]() { Error=LastError(TEXT("Read canonical receipt ingestion")); sqlite3_finalize(Statement); Out.Reset(); return false; };
    int32 Parameter=1;
    if (After.IsValid() && !EventPageBindText(Statement,Parameter++,After.ToString())) return Fail();
    if (sqlite3_bind_int(Statement,Parameter,Limit)!=SQLITE_OK) return Fail();
    for (;;)
    {
        const int32 Result=sqlite3_step(Statement);
        if (Result==SQLITE_DONE) break;
        if (Result!=SQLITE_ROW) return Fail();
        FGuid Guid;
        if (!FGuid::Parse(EventPageColumnText(Statement,0),Guid) || !Guid.IsValid())
        { sqlite3_finalize(Statement); Out.Reset(); Error=TEXT("Canonical receipt history contains an invalid identity."); return false; }
        FOGWorldEvent Event;
        if (!DecodeWorldEventRow(Statement,FOGEntityId(Guid),1,Event,Error))
        { sqlite3_finalize(Statement); Out.Reset(); return false; }
        Out.Add(MoveTemp(Event));
    }
    sqlite3_finalize(Statement); return true;
}

bool FOGSQLiteWorldStore::WasEventAppendedBefore(const FOGEntityId& Earlier,const FOGEntityId& Later,
    bool& bComparable,bool& bBefore,FString& Error) const
{
    bComparable=false; bBefore=false; Error.Reset();
    if (!Database) { Error=TEXT("Receipt order requires an open World."); return false; }
    if (!Earlier.IsValid() || !Later.IsValid()) return true;
    // Same append authority as ListWorldEventsAfterEvent. Both lookups occur
    // in the same statement. No row number crosses the store boundary.
    const char* Sql="SELECT a.rowid<b.rowid FROM world_events AS a, world_events AS b "
        "WHERE a.event_id=?1 AND b.event_id=?2;";
    sqlite3_stmt* Statement=nullptr;
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare receipt precedence")); return false; }
    const auto Fail=[&](){Error=LastError(TEXT("Read receipt precedence")); sqlite3_finalize(Statement); return false;};
    if (!EventPageBindText(Statement,1,Earlier.ToString()) || !EventPageBindText(Statement,2,Later.ToString())) return Fail();
    const int32 Result=sqlite3_step(Statement);
    if (Result==SQLITE_DONE) { sqlite3_finalize(Statement); return true; }
    if (Result!=SQLITE_ROW || sqlite3_column_type(Statement,0)!=SQLITE_INTEGER) return Fail();
    const bool Before=sqlite3_column_int(Statement,0)!=0;
    if (sqlite3_step(Statement)!=SQLITE_DONE) return Fail();
    sqlite3_finalize(Statement);
    bComparable=true; bBefore=Before; return true;
}

bool FOGSQLiteWorldStore::ListWorldEventsPage(const FOGEntityId& Entity, FName Type,
    bool bChronicleOnly, int32 Limit, const FOGWorldEventCursor& Before,
    TArray<FOGWorldEvent>& Out, FOGWorldEventCursor& Next, FString& Error) const
{
    Out.Reset(); Next = FOGWorldEventCursor(); Error.Reset();
    // A keyset cursor is a stored sort key, not admission of a new event.
    // Preserve traversal of exact signed ticks in legacy rows without rewriting history.
    if (!Database || Limit <= 0 || Limit > 1000)
    { Error = TEXT("Paged event history requires an open store and a limit of 1..1000."); return false; }
    FString Sql = TEXT("SELECT event_id, event_type, world_tick, primary_entity_id, related_entities_json, payload_json, chronicle_eligible FROM world_events WHERE 1=1 ");
    if (Entity.IsValid()) Sql += TEXT("AND (primary_entity_id = ? OR related_entities_json LIKE ?) ");
    if (!Type.IsNone()) Sql += TEXT("AND event_type = ? ");
    if (bChronicleOnly) Sql += TEXT("AND chronicle_eligible = 1 ");
    if (Before.EventId.IsValid()) Sql += TEXT("AND (world_tick < ? OR (world_tick = ? AND event_id < ?)) ");
    Sql += TEXT("ORDER BY world_tick DESC, event_id DESC LIMIT ?;");
    sqlite3_stmt* Statement = nullptr;
    FTCHARToUTF8 Query(*Sql);
    if (sqlite3_prepare_v2(Database, Query.Get(), -1, &Statement, nullptr) != SQLITE_OK)
    { Error = LastError(TEXT("Prepare paged event history")); return false; }
    auto Fail = [&]() { Error = LastError(TEXT("Read paged event history")); sqlite3_finalize(Statement); Out.Reset(); return false; };
    int32 Index = 1;
    if (Entity.IsValid())
        if (!EventPageBindText(Statement, Index++, Entity.ToString()) ||
            !EventPageBindText(Statement, Index++, FString::Printf(TEXT("%%\"%s\"%%"), *Entity.ToString()))) return Fail();
    if (!Type.IsNone() && !EventPageBindText(Statement, Index++, Type.ToString())) return Fail();
    if (Before.EventId.IsValid())
    {
        if (sqlite3_bind_int64(Statement, Index++, Before.WorldTick) != SQLITE_OK ||
            sqlite3_bind_int64(Statement, Index++, Before.WorldTick) != SQLITE_OK ||
            !EventPageBindText(Statement, Index++, Before.EventId.ToString())) return Fail();
    }
    if (sqlite3_bind_int(Statement, Index, Limit) != SQLITE_OK) return Fail();
    // Decode receipts before releasing this SQLite statement's read snapshot.
    // The filter/sort keys and returned payload must come from the same view.
    for (;;)
    {
        const int32 Step = sqlite3_step(Statement);
        if (Step == SQLITE_DONE) break;
        if (Step != SQLITE_ROW) return Fail();
        FGuid Guid;
        if (!FGuid::Parse(EventPageColumnText(Statement, 0), Guid) || !Guid.IsValid())
        { sqlite3_finalize(Statement); Out.Reset(); Error = TEXT("Invalid event UUID in paged history."); return false; }
        FOGWorldEvent Event;
        if (!DecodeWorldEventRow(Statement, FOGEntityId(Guid), 1, Event, Error))
        { sqlite3_finalize(Statement); Out.Reset(); return false; }
        Out.Add(MoveTemp(Event));
    }
    sqlite3_finalize(Statement);
    if (Out.Num() == Limit) { Next.WorldTick = Out.Last().WorldTick; Next.EventId = Out.Last().EventId; }
    return true;
}


bool FOGSQLiteWorldStore::ListEntityIdsByKindPage(FName Kind,const FOGEntityId& After,int32 Limit,
    TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
{
    Out.Reset(); Next={}; Error.Reset();
    if (!Database || Kind.IsNone() || Limit<=0)
    { Error=TEXT("Entity paging requires an open World, an exact kind and a positive work budget."); return false; }
    sqlite3_stmt* Statement=nullptr;
    const char* Sql="SELECT id FROM entities WHERE kind=? COLLATE NOCASE AND id>? COLLATE BINARY ORDER BY id COLLATE BINARY LIMIT ?;";
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare entity-kind page")); return false; }
    const auto Fail=[&]() { Error=LastError(TEXT("Read entity-kind page")); sqlite3_finalize(Statement); Out.Reset(); return false; };
    if (!EventPageBindText(Statement,1,Kind.ToString()) ||
        !EventPageBindText(Statement,2,After.IsValid()?After.ToString():FString()) ||
        sqlite3_bind_int(Statement,3,Limit)!=SQLITE_OK) return Fail();
    for (;;)
    {
        const int32 Result=sqlite3_step(Statement);
        if (Result==SQLITE_DONE) break;
        if (Result!=SQLITE_ROW) return Fail();
        const FString Text=EventPageColumnText(Statement,0); FGuid Id;
        if (!FGuid::ParseExact(Text,EGuidFormats::DigitsWithHyphensLower,Id) || !Id.IsValid() ||
            FOGEntityId(Id).ToString()!=Text)
        { sqlite3_finalize(Statement); Out.Reset(); Error=TEXT("Entity page contains a noncanonical retained identity."); return false; }
        Out.Emplace(Id);
    }
    sqlite3_finalize(Statement);
    if (Out.Num()==Limit) Next=Out.Last();
    return true;
}
