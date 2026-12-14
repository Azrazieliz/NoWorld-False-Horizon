#include "Persistence/OGSQLiteWorldStore.h"
#include "Persistence/OGSQLiteExactInteger.h"
#include "Misc/ScopeExit.h"
#include "sqlite/sqlite3.h"

bool FOGSQLiteWorldStore::VisitSemanticMemoriesByOwner(const FOGEntityId& Owner,
    TFunctionRef<bool(const FOGSemanticMemoryRecord&,bool&)> Visit,FString& Error) const
{
    Error.Reset();
    if (!Database || !Owner.IsValid()) { Error=TEXT("A semantic memory read requires an open World and real owner."); return false; }
    // Sort only keys. Keep the SELECT open for the entire visit so that the
    // canonical decoder and witness reads all see the same SQLite snapshot.
    const char* Sql="SELECT memory_entity_id,salience_bps FROM semantic_memories "
        "WHERE owner_entity_id=? ORDER BY salience_bps DESC,memory_entity_id COLLATE BINARY ASC;";
    sqlite3_stmt* Statement=nullptr;
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare bounded semantic memory read")); return false; }
    ON_SCOPE_EXIT { sqlite3_finalize(Statement); };
    const FString OwnerText=Owner.ToString();
    FTCHARToUTF8 OwnerBytes(*OwnerText);
    if (sqlite3_bind_text(Statement,1,OwnerBytes.Get(),OwnerBytes.Length(),SQLITE_TRANSIENT)!=SQLITE_OK)
    { Error=LastError(TEXT("Bind semantic memory owner")); return false; }
    for (;;)
    {
        const int32 Step=sqlite3_step(Statement);
        if (Step==SQLITE_DONE) return true;
        if (Step!=SQLITE_ROW) { Error=LastError(TEXT("Read semantic memory keys")); return false; }
        const auto* Bytes=sqlite3_column_text(Statement,0);
        const FString Key=Bytes?FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes))):FString();
        FGuid Guid;
        if (!FGuid::ParseExact(Key,EGuidFormats::DigitsWithHyphensLower,Guid) || !Guid.IsValid() ||
            FOGEntityId(Guid).ToString()!=Key || !OGSQLiteExactInteger::InRange(Statement,1,0,10000))
        { Error=TEXT("Semantic memory ordering has an invalid retained identity or salience."); return false; }
        FOGSemanticMemoryRecord Row; bool Found=false;
        if (!TryReadSemanticMemory(FOGEntityId(Guid),Found,Row,Error)) return false;
        if (!Found || Row.OwnerEntityId!=Owner || Row.SalienceBps!=sqlite3_column_int(Statement,1))
        { Error=TEXT("A semantic memory is detached from its exact owner or salience."); return false; }
        bool Continue=true;
        if (!Visit(Row,Continue)) return false;
        if (!Continue) return true;
    }
}
