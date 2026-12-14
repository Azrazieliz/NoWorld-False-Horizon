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
FString HabitatField(const TCHAR* Key)
{
    return FString::Printf(TEXT("CASE WHEN json_valid(state_json) THEN json_extract(state_json,'$.%s') END"),Key);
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

bool FOGSQLiteWorldStore::EnsurePopulationDependencyIndexes(FString& Error) const
{
    // Both indexes are projections of existing source rows. No membership
    // side table, new World version or write to a read-only import is needed.
    const auto Species=HabitatField(TEXT("harvest_rule_id"));
    return ExecuteSql(FString::Printf(
        TEXT("CREATE INDEX IF NOT EXISTS idx_ecology_food ON entities(%s,%s,%s,id) ")
        TEXT("WHERE kind COLLATE NOCASE='noworld_ecology_source_v1';"),
        *HabitatField(TEXT("population_parent_id")),*Species,*HabitatField(TEXT("removed"))),Error) &&
        ExecuteSql(FString::Printf(
        TEXT("CREATE INDEX IF NOT EXISTS idx_ecology_corridor ON entities(%s,%s,%s,id) ")
        TEXT("WHERE kind COLLATE NOCASE='noworld_ecology_source_v1';"),
        *HabitatField(TEXT("population_network_root_id")),*Species,*HabitatField(TEXT("population_channel_id"))),Error);
}

bool FOGSQLiteWorldStore::ListPopulationSitesPage(const FOGEntityId& Habitat,const FOGContentId& Species,
    const FOGContentId& Channel,const FOGEntityId& Exclude,const FOGEntityId& After,int32 Limit,
    TArray<TPair<FOGEntityId,FString>>& Out,FOGEntityId& Next,FString& Error,bool bVacant) const
{
    Out.Reset(); Next={}; Error.Reset();
    const bool Network=!Channel.IsEmpty();
    if (!Database || !Habitat.IsValid() || !Species.IsValid() || (Network && (bVacant || !Channel.IsValid())) ||
        !Exclude.IsValid() || Limit<=0)
    { Error=TEXT("Ecological discovery requires an exact source, habitat, species and positive effort."); return false; }
    const FString Sql=FString::Printf(
        TEXT("SELECT id,%s FROM entities WHERE kind COLLATE NOCASE='noworld_ecology_source_v1' ")
        TEXT("AND %s=?1 AND %s=?2 AND %s=?3 AND id>?4 AND id<>?5 ORDER BY id LIMIT ?6;"),
        *HabitatField(TEXT("original_source_id")),
        *HabitatField(Network?TEXT("population_network_root_id"):TEXT("population_parent_id")),
        *HabitatField(TEXT("harvest_rule_id")),*HabitatField(Network?TEXT("population_channel_id"):TEXT("removed")));
    sqlite3_stmt* Query=nullptr;
    if (sqlite3_prepare_v2(Database,TCHAR_TO_UTF8(*Sql),-1,&Query,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare ecological site seek")); return false; }
    const auto Fail=[&](){Error=LastError(TEXT("Read ecological site seek")); sqlite3_finalize(Query); Out.Reset(); return false;};
    if (!BindHabitatKey(Query,1,Habitat.ToString()) || !BindHabitatKey(Query,2,Species.ToString()) ||
        (Network?!BindHabitatKey(Query,3,Channel.ToString()):sqlite3_bind_int(Query,3,bVacant?1:0)!=SQLITE_OK) ||
        !BindHabitatKey(Query,4,After.IsValid()?After.ToString():FString()) ||
        !BindHabitatKey(Query,5,Exclude.ToString()) || sqlite3_bind_int64(Query,6,int64(Limit)+1)!=SQLITE_OK) return Fail();
    for (;;)
    {
        const int32 Result=sqlite3_step(Query);
        if (Result==SQLITE_DONE) break;
        if (Result!=SQLITE_ROW) return Fail();
        // A full final page should wrap immediately. Waiting an extra
        // biological interval to learn the page is empty can starve a site.
        if (Out.Num()==Limit) { Next=Out.Last().Key; break; }
        const auto Key=HabitatColumnText(Query,0),Original=HabitatColumnText(Query,1);
        FGuid Guid;
        if (Original.IsEmpty() || !FGuid::Parse(Key,Guid) || !Guid.IsValid() || FOGEntityId(Guid).ToString()!=Key)
        { sqlite3_finalize(Query); Out.Reset(); Error=TEXT("An ecological site has lost its exact source identity."); return false; }
        Out.Emplace(FOGEntityId(Guid),Original);
    }
    sqlite3_finalize(Query);
    return true;
}
