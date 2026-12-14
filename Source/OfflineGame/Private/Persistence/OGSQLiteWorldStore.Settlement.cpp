#include "Persistence/OGSQLiteWorldStore.h"
#include "sqlite/sqlite3.h"

namespace
{
// The starting receipt always carries the actual Territory as its first
// related entity. Index that narrow address, never the full program JSON.
constexpr const TCHAR* ProgramStartAddress =
    TEXT("CASE WHEN json_valid(related_entities_json) THEN json_extract(related_entities_json,'$[0]') END COLLATE NOCASE");
constexpr const TCHAR* ProgramStartFilter =
    TEXT("event_type COLLATE NOCASE='civilization.development_started'");

bool BindProgramStart(sqlite3_stmt* Row,int Index,const FString& Text)
{
    FTCHARToUTF8 Bytes(*Text);
    return sqlite3_bind_text(Row,Index,Bytes.Get(),Bytes.Length(),SQLITE_TRANSIENT)==SQLITE_OK;
}

bool ProgramStartIdentity(sqlite3_stmt* Row,int Index,FOGEntityId& Out)
{
    const auto* Data=sqlite3_column_text(Row,Index);
    if (!Data) return false;
    const FString Text=UTF8_TO_TCHAR(reinterpret_cast<const char*>(Data));
    return FGuid::Parse(Text,Out.Value) && Out.IsValid() && Text==Out.ToString();
}
}

bool FOGSQLiteWorldStore::EnsureSettlementProgramIndex(FString& Error) const
{
    return ExecuteSql(FString::Printf(
        TEXT("CREATE INDEX IF NOT EXISTS idx_settlement_program_starts ON world_events(%s,primary_entity_id,event_id) WHERE %s;"),
        ProgramStartAddress,ProgramStartFilter),Error);
}

bool FOGSQLiteWorldStore::ListSettlementProgramStartsPage(const FOGEntityId& Territory,const FOGEntityId& After,
    int32 Limit,TArray<TPair<FOGEntityId,FOGEntityId>>& Out,FOGEntityId& Next,FString& Error) const
{
    Out.Reset(); Next={}; Error.Reset();
    if (!Database || !Territory.IsValid() || Limit<=0)
    { Error=TEXT("Prior settlements require a named Territory and positive page size."); return false; }
    const auto Sql=FString::Printf(
        TEXT("SELECT primary_entity_id,MIN(event_id),COUNT(*) FROM world_events WHERE %s AND %s=?1 AND primary_entity_id>?2 ")
        TEXT("GROUP BY primary_entity_id ORDER BY primary_entity_id LIMIT ?3;"),ProgramStartFilter,ProgramStartAddress);
    sqlite3_stmt* Query=nullptr;
    if (sqlite3_prepare_v2(Database,TCHAR_TO_UTF8(*Sql),-1,&Query,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare Territory settlement discovery")); return false; }
    const auto Fail=[&](){Error=LastError(TEXT("Read Territory settlement discovery")); sqlite3_finalize(Query); Out.Reset(); return false;};
    if (!BindProgramStart(Query,1,Territory.ToString()) ||
        !BindProgramStart(Query,2,After.IsValid()?After.ToString():FString()) ||
        sqlite3_bind_int64(Query,3,int64(Limit)+1)!=SQLITE_OK) return Fail();
    for (;;)
    {
        const int Status=sqlite3_step(Query);
        if (Status==SQLITE_DONE) break;
        if (Status!=SQLITE_ROW) return Fail();
        if (Out.Num()==Limit) { Next=Out.Last().Key; break; }
        FOGEntityId Society,Receipt;
        if (!ProgramStartIdentity(Query,0,Society) || !ProgramStartIdentity(Query,1,Receipt) ||
            sqlite3_column_int64(Query,2)!=1)
        {
            sqlite3_finalize(Query); Out.Reset();
            Error=TEXT("An existing territorial development program has ambiguous opening receipts."); return false;
        }
        Out.Emplace(Society,Receipt);
    }
    sqlite3_finalize(Query);
    return true;
}
