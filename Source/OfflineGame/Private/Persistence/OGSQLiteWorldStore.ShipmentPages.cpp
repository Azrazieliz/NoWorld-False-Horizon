#include "Persistence/OGSQLiteWorldStore.h"
#include "sqlite/sqlite3.h"

namespace
{
// Only static field identifiers enter SQL. Values and keysets are bound.
// The same expressions are used by both the partial index and each seek.
FString ShipmentDependencyKey(const TCHAR* Field)
{
    return FString::Printf(TEXT("CASE WHEN json_valid(state_json) THEN json_extract(state_json,'$.%s') END"),Field);
}
bool BindShipmentText(sqlite3_stmt* Statement,int Index,const FString& Value)
{
    FTCHARToUTF8 Bytes(*Value);
    return sqlite3_bind_text(Statement,Index,Bytes.Get(),Bytes.Length(),SQLITE_TRANSIENT)==SQLITE_OK;
}
}

bool FOGSQLiteWorldStore::EnsureShipmentDependencyIndexes(FString& Error) const
{
    // Writable, migrated Worlds only. These are derived indexes over existing
    // canonical state, not a second reservation ledger or save format.
    const auto Status=ShipmentDependencyKey(TEXT("status"));
    for (const TCHAR* Field:{TEXT("current_route_id"),TEXT("provider_id"),TEXT("location_id"),TEXT("leg_destination_id")})
    {
        const auto Key=ShipmentDependencyKey(Field);
        if (!ExecuteSql(FString::Printf(
            TEXT("CREATE INDEX IF NOT EXISTS idx_shipment_%s ON entities(%s COLLATE NOCASE,%s,id) ")
            TEXT("WHERE kind COLLATE NOCASE='logistics_shipment';"),Field,*Key,*Status),Error)) return false;
    }
    // A corrupt record must neither poison World opening nor silently
    // disappear from capacity accounting just because its JSON cannot parse.
    return ExecuteSql(TEXT("CREATE INDEX IF NOT EXISTS idx_shipment_invalid ON entities(id) ")
        TEXT("WHERE kind COLLATE NOCASE='logistics_shipment' AND NOT json_valid(state_json);"),Error);
}

bool FOGSQLiteWorldStore::ListShipmentDependencyIdsPage(const FOGEntityId& Route,const FOGEntityId& Provider,
    const FOGEntityId& Site,bool bWaiting,const FOGEntityId& After,int32 Limit,
    TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
{
    Out.Reset(); Next={}; Error.Reset();
    if (!Database || Limit<=0 || Site.IsValid()==(Provider.IsValid() || Route.IsValid()) || (Site.IsValid() && !bWaiting))
    { Error=TEXT("Shipment dependencies require an exact capacity or waiting site scope."); return false; }
    sqlite3_stmt* Invalid=nullptr;
    if (sqlite3_prepare_v2(Database,"SELECT 1 FROM entities WHERE kind COLLATE NOCASE='logistics_shipment' "
        "AND NOT json_valid(state_json) LIMIT 1;",-1,&Invalid,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare shipment integrity lookup")); return false; }
    const int32 Integrity=sqlite3_step(Invalid);
    sqlite3_finalize(Invalid);
    if (Integrity!=SQLITE_DONE)
    { Error=Integrity==SQLITE_ROW?FString(TEXT("Unparseable shipment state prevents exact custody accounting.")):LastError(TEXT("Read shipment integrity")); return false; }

    // One bounded range per concrete status and binding. An OR or unbounded
    // UNION over the two indexes can still sort every matching journey.
    TSet<FOGEntityId> Unique;
    const auto Status=ShipmentDependencyKey(TEXT("status"));
    const auto Seek=[&](const TCHAR* Field,const FOGEntityId& Binding,const TCHAR* Value)
    {
        if (!Binding.IsValid()) return true;
        const auto Key=ShipmentDependencyKey(Field);
        const FString Sql=FString::Printf(
            TEXT("SELECT id FROM entities WHERE kind COLLATE NOCASE='logistics_shipment' AND %s COLLATE NOCASE=?1 ")
            TEXT("AND %s=?2 AND id>?3 ORDER BY id LIMIT ?4;"),*Key,*Status);
        sqlite3_stmt* Query=nullptr;
        if (sqlite3_prepare_v2(Database,TCHAR_TO_UTF8(*Sql),-1,&Query,nullptr)!=SQLITE_OK)
        { Error=LastError(TEXT("Prepare shipment dependency seek")); return false; }
        const auto Fail=[&](){Error=LastError(TEXT("Read shipment dependency seek")); sqlite3_finalize(Query); return false;};
        if (!BindShipmentText(Query,1,Binding.ToString()) || !BindShipmentText(Query,2,Value) ||
            !BindShipmentText(Query,3,After.IsValid()?After.ToString():FString()) ||
            sqlite3_bind_int(Query,4,Limit)!=SQLITE_OK) return Fail();
        for (;;)
        {
            const int32 Step=sqlite3_step(Query);
            if (Step==SQLITE_DONE) break;
            if (Step!=SQLITE_ROW) return Fail();
            const auto* Bytes=sqlite3_column_text(Query,0);
            const FString Text=Bytes?FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes))):FString();
            FGuid Guid;
            if (!FGuid::ParseExact(Text,EGuidFormats::DigitsWithHyphensLower,Guid) || !Guid.IsValid() ||
                FOGEntityId(Guid).ToString()!=Text)
            { sqlite3_finalize(Query); Error=TEXT("Invalid shipment identity in dependency range."); return false; }
            Unique.Add(FOGEntityId(Guid));
        }
        sqlite3_finalize(Query);
        return true;
    };
    const auto Scope=[&](const TCHAR* Value)
    {
        if (Site.IsValid()) return Seek(TEXT("location_id"),Site,Value) && Seek(TEXT("leg_destination_id"),Site,Value);
        return Seek(TEXT("current_route_id"),Route,Value) && Seek(TEXT("provider_id"),Provider,Value);
    };
    // awaiting_outcome holds its reservation AND may need a geometry wake.
    if (!Scope(TEXT("awaiting_outcome")) ||
        (bWaiting?!Scope(TEXT("awaiting_route")):(!Scope(TEXT("active")) || !Scope(TEXT("interrupted"))))) return false;
    Out=Unique.Array();
    Out.Sort([](const FOGEntityId& A,const FOGEntityId& B){return A.ToString()<B.ToString();});
    if (Out.Num()>=Limit) { Out.SetNum(Limit); Next=Out.Last(); }
    return true;
}
