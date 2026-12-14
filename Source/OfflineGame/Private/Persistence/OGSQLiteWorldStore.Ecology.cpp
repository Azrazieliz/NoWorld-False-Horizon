#include "Persistence/OGSQLiteWorldStore.h"
#include "sqlite/sqlite3.h"

namespace
{
bool BindHabitatKey(sqlite3_stmt* Statement,int Index,const FString& Text)
{
    FTCHARToUTF8 Bytes(*Text);
    return sqlite3_bind_text(Statement,Index,Bytes.Get(),Bytes.Length(),SQLITE_TRANSIENT)==SQLITE_OK;
}
FString HabitatColumnText(sqlite3_stmt* Statement,int Index)
{
    const auto* Bytes=sqlite3_column_text(Statement,Index);
    return Bytes?FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes))):FString();
}
}

bool FOGSQLiteWorldStore::TryReadWorldEventIdentity(const FOGEntityId& Id,bool& Found,FName& Type,
    FOGEntityId& Primary,int64& Tick,FString& Error) const
{
    Found=false; Type=NAME_None; Primary={}; Tick=-1; Error.Reset();
    if (!Database || !Id.IsValid()) { Error=TEXT("A receipt identity and its World are required."); return false; }
    sqlite3_stmt* Query=nullptr;
    if (sqlite3_prepare_v2(Database,"SELECT event_type,primary_entity_id,world_tick,chronicle_eligible "
        "FROM world_events WHERE event_id=?1;",-1,&Query,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare canonical event identity")); return false; }
    const auto Fail=[&](){Error=LastError(TEXT("Read canonical event identity")); sqlite3_finalize(Query); return false;};
    if (!BindHabitatKey(Query,1,Id.ToString())) return Fail();
    const int32 Result=sqlite3_step(Query);
    if (Result==SQLITE_DONE) { sqlite3_finalize(Query); return true; }
    if (Result!=SQLITE_ROW) return Fail();
    FGuid Guid;
    const auto Subject=HabitatColumnText(Query,1);
    const auto Name=HabitatColumnText(Query,0);
    if (Name.IsEmpty() || (!Subject.IsEmpty() && !FGuid::Parse(Subject,Guid)) ||
        sqlite3_column_type(Query,2)!=SQLITE_INTEGER || sqlite3_column_type(Query,3)!=SQLITE_INTEGER ||
        sqlite3_column_int64(Query,3)<0 || sqlite3_column_int64(Query,3)>1)
    { sqlite3_finalize(Query); Error=TEXT("The saved canonical event identity is malformed."); return false; }
    const int64 Observed=sqlite3_column_int64(Query,2);
    if (sqlite3_step(Query)!=SQLITE_DONE) return Fail();
    sqlite3_finalize(Query);
    Type=FName(*Name); Primary=Subject.IsEmpty()?FOGEntityId():FOGEntityId(Guid); Tick=Observed; Found=true;
    return true;
}
