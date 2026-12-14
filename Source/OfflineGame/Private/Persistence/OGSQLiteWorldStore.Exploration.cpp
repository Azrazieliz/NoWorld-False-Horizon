#include "Persistence/OGSQLiteWorldStore.h"
#include "sqlite/sqlite3.h"

namespace
{
FString ContactField(const TCHAR* Key)
{
    return FString::Printf(TEXT("CASE WHEN json_valid(state_json) THEN json_extract(state_json,'$.%s') END"),Key);
}
FString ContactGuid(const TCHAR* Key)
{
    // Historical valid FGuid spellings need not be the current hyphenated
    // lower-case format. The empty bucket is rechecked by the same C++ parser
    // rather than being silently dropped by an approximate SQL comparison.
    const auto Value=ContactField(Key);
    return FString::Printf(TEXT("CASE WHEN length(%s)=36 AND substr(%s,9,1)='-' THEN lower(%s) ELSE '' END"),
        *Value,*Value,*Value);
}
FString ContactWhere(bool Handoff)
{
    const FString Status=ContactField(Handoff?TEXT("native_handoff_status"):TEXT("status"));
    return FString::Printf(TEXT("kind COLLATE NOCASE='exploration_operation' AND %s COLLATE NOCASE IN (%s)"),
        *Status,Handoff?TEXT("'pending','blocked'"):TEXT("'active','waiting'"));
}
FString ContactBinding(bool Handoff)
{ return Handoff?ContactGuid(TEXT("native_handoff_location_id")):ContactField(TEXT("definition_id"))+TEXT(" COLLATE NOCASE"); }

FString ActivePassageWhere()
{ return ContactWhere(false)+TEXT(" AND ")+ContactField(TEXT("dispatch_id"))+TEXT(" IS NOT NULL"); }

FString ConstructionWhere(bool Deferred)
{
    return FString::Printf(TEXT("kind COLLATE NOCASE='world_construction_work' AND %s IN (%s)"),
        *ContactField(TEXT("status")),Deferred?TEXT("'deferred'"):TEXT("'pending','planning'"));
}

const TCHAR* ActivityWhere()
{
    // The existing Unreal reader also accepts legacy scalar encodings.
    // Leave interpretation to TryGetBoolField on the real entity.
    return TEXT("kind COLLATE NOCASE IN ('individual_autonomy','exploration_operation') AND ")
        TEXT("CASE WHEN json_valid(state_json) THEN json_type(state_json,'$.reserves_actor') END ")
        TEXT("IN ('true','integer','real','text')");
}

bool SeekExplorationIds(sqlite3* Database,const FString& Sql,const FString& Actor,const FString& Binding,
    const FOGEntityId& After,int32 Limit,TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error)
{
    Out.Reset(); Next={}; Error.Reset();
    sqlite3_stmt* Query=nullptr;
    if (!Database || Limit<=0 || sqlite3_prepare_v2(Database,TCHAR_TO_UTF8(*Sql),-1,&Query,nullptr)!=SQLITE_OK)
    { Error=TEXT("Cannot prepare the World operation seek."); return false; }
    const auto Fail=[&]()
    { sqlite3_finalize(Query); Out.Reset(); Next={}; Error=TEXT("Cannot read the exact World operation page."); return false; };
    const auto Bind=[&](int Index,const FString& Text)
    {
        FTCHARToUTF8 Bytes(*Text);
        return sqlite3_bind_text(Query,Index,Bytes.Get(),Bytes.Length(),SQLITE_TRANSIENT)==SQLITE_OK;
    };
    if (!Bind(1,After.IsValid()?After.ToString():FString()) ||
        sqlite3_bind_int64(Query,2,int64(Limit)+1)!=SQLITE_OK ||
        (!Actor.IsEmpty() && !Bind(3,Actor)) || (!Binding.IsEmpty() && !Bind(4,Binding))) return Fail();
    for (;;)
    {
        const int Result=sqlite3_step(Query);
        if (Result==SQLITE_DONE) break;
        if (Result!=SQLITE_ROW) return Fail();
        if (Out.Num()==Limit) { Next=Out.Last(); break; }
        const auto* Bytes=sqlite3_column_text(Query,0);
        if (!Bytes) return Fail();
        const FString Key=UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes));
        FGuid Guid;
        if (!FGuid::Parse(Key,Guid) || !Guid.IsValid() || FOGEntityId(Guid).ToString()!=Key) return Fail();
        Out.Emplace(Guid);
    }
    sqlite3_finalize(Query);
    return true;
}
}

bool FOGSQLiteWorldStore::EnsureExplorationContactIndexes(FString& Error) const
{
    const auto Actor=ContactGuid(TEXT("actor_id"));
    if (!ExecuteSql(FString::Printf(
        TEXT("CREATE INDEX IF NOT EXISTS idx_dispatch_passages ON entities(%s,id) WHERE %s;"),
        *Actor,*ActivePassageWhere()),Error)) return false;
    for (const bool Handoff:{false,true})
        if (!ExecuteSql(FString::Printf(
            TEXT("CREATE INDEX IF NOT EXISTS idx_exploration_%s ON entities(%s,%s,id) WHERE %s;"),
            Handoff?TEXT("handoff"):TEXT("contact"),*Actor,*ContactBinding(Handoff),*ContactWhere(Handoff)),Error))
            return false;
    return ExecuteSql(FString::Printf(
        TEXT("CREATE INDEX IF NOT EXISTS idx_activity_reservations ON entities(id) WHERE %s;"),ActivityWhere()),Error);
}

bool FOGSQLiteWorldStore::EnsureConstructionWorkIndexes(FString& Error) const
{
    for (const bool Deferred:{false,true})
        if (!ExecuteSql(FString::Printf(
            TEXT("CREATE INDEX IF NOT EXISTS idx_construction_%s ON entities(id) WHERE %s;"),
            Deferred?TEXT("deferred"):TEXT("runnable"),*ConstructionWhere(Deferred)),Error)) return false;
    return true;
}

bool FOGSQLiteWorldStore::ListConstructionWorkPage(bool Deferred,const FOGEntityId& After,int32 Limit,
    TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
{
    const auto Sql=FString::Printf(TEXT("SELECT id FROM entities WHERE %s AND id>?1 ORDER BY id LIMIT ?2;"),
        *ConstructionWhere(Deferred));
    return SeekExplorationIds(Database,Sql,FString(),FString(),After,Limit,Out,Next,Error);
}

bool FOGSQLiteWorldStore::ListExplorationContactsPage(const FOGEntityId& Actor,const FOGContentId& Definition,
    const FOGEntityId& HandoffLocation,const FOGEntityId& After,int32 Limit,
    TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
{
    const bool Handoff=HandoffLocation.IsValid();
    if (!Actor.IsValid() || (Handoff?!Definition.IsEmpty():!Definition.IsValid()))
    { Out.Reset(); Next={}; Error=TEXT("An actor and one exploration contact scope are required."); return false; }
    const auto Sql=FString::Printf(TEXT("SELECT id FROM entities WHERE %s AND %s IN (?3,'') AND %s %s ")
        TEXT("AND id>?1 ORDER BY id LIMIT ?2;"),*ContactWhere(Handoff),*ContactGuid(TEXT("actor_id")),
        *ContactBinding(Handoff),Handoff?TEXT("IN (?4,'')"):TEXT("=?4"));
    return SeekExplorationIds(Database,Sql,Actor.ToString(),Handoff?HandoffLocation.ToString():Definition.ToString(),
        After,Limit,Out,Next,Error);
}

bool FOGSQLiteWorldStore::ListActivityReservationIdsPage(const FOGEntityId& After,int32 Limit,
    TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
{
    const auto Sql=FString::Printf(TEXT("SELECT id FROM entities WHERE %s AND id>?1 ORDER BY id LIMIT ?2;"),ActivityWhere());
    return SeekExplorationIds(Database,Sql,FString(),FString(),After,Limit,Out,Next,Error);
}

bool FOGSQLiteWorldStore::ListActiveDispatchPassages(const FOGEntityId& Actor,const FOGEntityId& After,int32 Limit,
    TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
{
    if (!Actor.IsValid())
    { Out.Reset(); Next={}; Error=TEXT("An actual participant is required to find a Dispatch crossing."); return false; }
    const auto Sql=FString::Printf(TEXT("SELECT id FROM entities WHERE %s AND %s IN (?3,'') AND id>?1 ORDER BY id LIMIT ?2;"),
        *ActivePassageWhere(),*ContactGuid(TEXT("actor_id")));
    return SeekExplorationIds(Database,Sql,Actor.ToString(),FString(),After,Limit,Out,Next,Error);
}
