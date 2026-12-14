#include "Persistence/OGSQLiteWorldStore.h"
#include "sqlite/sqlite3.h"

bool FOGSQLiteWorldStore::ListPresentEntityIdsPage(const FOGEntityId& Location,FName Kind,
    const FOGEntityId& After,int32 Limit,TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
{
    Out.Reset(); Next={}; Error.Reset();
    if (!Database || !Location.IsValid() || Kind.IsNone() || Limit<=0)
    { Error=TEXT("Local presence discovery needs a valid location, entity kind and page size."); return false; }
    // Seek the occupied location first, then join each candidate's actual
    // kind. Do not require the optional composite index on older read-only
    // images. This retrieves addresses only, never sight or eligibility.
    const char* Sql=
        "SELECT p.entity_id FROM world_presence AS p CROSS JOIN entities AS e "
        "WHERE p.location_entity_id=?1 AND p.entity_id>?2 COLLATE BINARY "
        "AND e.id=p.entity_id AND e.kind=?3 COLLATE NOCASE "
        "ORDER BY p.entity_id COLLATE BINARY LIMIT ?4;";
    sqlite3_stmt* Statement=nullptr;
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare local presence seek")); return false; }
    const auto Fail=[&]()
    {
        Error=LastError(TEXT("Read local presence seek"));
        sqlite3_finalize(Statement); Out.Reset(); return false;
    };
    const auto Bind=[&](int32 Index,const FString& Text)
    {
        FTCHARToUTF8 Bytes(*Text);
        return sqlite3_bind_text(Statement,Index,Bytes.Get(),Bytes.Length(),SQLITE_TRANSIENT)==SQLITE_OK;
    };
    if (!Bind(1,Location.ToString()) || !Bind(2,After.IsValid()?After.ToString():FString()) ||
        !Bind(3,Kind.ToString()) || sqlite3_bind_int(Statement,4,Limit)!=SQLITE_OK) return Fail();
    for (;;)
    {
        const int32 Result=sqlite3_step(Statement);
        if (Result==SQLITE_DONE) break;
        if (Result!=SQLITE_ROW) return Fail();
        const auto* Text=sqlite3_column_text(Statement,0);
        const FString Key=Text?FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Text))):FString();
        FGuid Id;
        if (!Text || sqlite3_column_bytes(Statement,0)!=36 ||
            !FGuid::ParseExact(Key,EGuidFormats::DigitsWithHyphensLower,Id) || !Id.IsValid() ||
            !FOGEntityId(Id).ToString().Equals(Key,ESearchCase::CaseSensitive))
        {
            sqlite3_finalize(Statement); Out.Reset();
            Error=TEXT("A local presence carries a noncanonical entity identity."); return false;
        }
        Out.Emplace(Id);
    }
    sqlite3_finalize(Statement);
    if (Out.Num()==Limit) Next=Out.Last();
    return true;
}
