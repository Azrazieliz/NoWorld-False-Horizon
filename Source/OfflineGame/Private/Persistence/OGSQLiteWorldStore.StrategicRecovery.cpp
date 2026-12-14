#include "Persistence/OGSQLiteWorldStore.h"
#include "sqlite/sqlite3.h"

namespace OGDirectorRecovery
{
// Skip only canonical completed rows whose ContentId is provably well-formed.
// Non-ASCII display, anomalous keys/status, embedded NUL and other uncertain
// cases go through the original C++ parser, not an approximate SQL validator.
constexpr const TCHAR* Candidate=
    TEXT("status IS NULL OR status<>'completed' OR typeof(content_id)<>'text' ")
    TEXT("OR instr(content_id,char(0))<>0 OR content_id NOT GLOB '?*:?*' ")
    TEXT("OR content_id GLOB '*:*:*' OR content_id GLOB '*[^a-z0-9_./:-]*'");
constexpr const TCHAR* LegacyId=
    TEXT("kind COLLATE NOCASE='world_director_schedule' AND (typeof(id)<>'text' ")
    TEXT("OR instr(id,char(0))<>0 OR length(id)<>36 OR substr(id,9,1)<>'-' OR substr(id,14,1)<>'-' ")
    TEXT("OR substr(id,19,1)<>'-' OR substr(id,24,1)<>'-' ")
    TEXT("OR length(replace(id,'-',''))<>32 OR id GLOB '*[^a-f0-9-]*' ")
    TEXT("OR id='00000000-0000-0000-0000-000000000000')");
}

bool FOGSQLiteWorldStore::EnsureDirectorRecoveryIndexes(FString& Error) const
{
    return ExecuteSql(FString::Printf(TEXT("CREATE INDEX IF NOT EXISTS idx_director_restart_candidates ")
        TEXT("ON world_director_schedule(schedule_entity_id) WHERE %s;"),OGDirectorRecovery::Candidate),Error) &&
        ExecuteSql(FString::Printf(TEXT("CREATE INDEX IF NOT EXISTS idx_director_legacy_identity ")
        TEXT("ON entities(id) WHERE %s;"),OGDirectorRecovery::LegacyId),Error);
}

bool FOGSQLiteWorldStore::ListDirectorRegistrationCandidates(TArray<FOGEntityId>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    if (!Database) { Error=TEXT("Director recovery requires an open World."); return false; }
    // Older loose Guid representations use the original lookup/order rules.
    // Do not let an atypical UUID silently disappear through an exact SQL join.
    const FString Legacy=FString::Printf(TEXT("SELECT 1 FROM entities WHERE %s LIMIT 1;"),OGDirectorRecovery::LegacyId);
    sqlite3_stmt* Check=nullptr;
    if (sqlite3_prepare_v2(Database,TCHAR_TO_UTF8(*Legacy),-1,&Check,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare Director identity recovery")); return false; }
    const int32 Result=sqlite3_step(Check);
    sqlite3_finalize(Check);
    if (Result==SQLITE_ROW) return ListEntityIdsByKind(TEXT("world_director_schedule"),Out,Error);
    if (Result!=SQLITE_DONE) { Error=LastError(TEXT("Read Director identity recovery")); return false; }

    const FString Sql=FString::Printf(TEXT("SELECT schedule_entity_id FROM world_director_schedule AS d ")
        TEXT("WHERE (%s) AND EXISTS (SELECT 1 FROM entities AS e WHERE e.id=d.schedule_entity_id ")
        TEXT("AND e.kind COLLATE NOCASE='world_director_schedule') ORDER BY schedule_entity_id;"),OGDirectorRecovery::Candidate);
    sqlite3_stmt* Query=nullptr;
    if (sqlite3_prepare_v2(Database,TCHAR_TO_UTF8(*Sql),-1,&Query,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare Director registration candidates")); return false; }
    for (;;)
    {
        const int32 Step=sqlite3_step(Query);
        if (Step==SQLITE_DONE) break;
        if (Step!=SQLITE_ROW)
        { Error=LastError(TEXT("Read Director registration candidates")); sqlite3_finalize(Query); Out.Reset(); return false; }
        const auto* Bytes=sqlite3_column_text(Query,0);
        const FString Text=Bytes?FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes))):FString();
        FGuid Guid;
        if (!FGuid::ParseExact(Text,EGuidFormats::DigitsWithHyphensLower,Guid) || !Guid.IsValid() ||
            FOGEntityId(Guid).ToString()!=Text)
        { Error=TEXT("A retained Director registration has an invalid identity."); sqlite3_finalize(Query); Out.Reset(); return false; }
        Out.Emplace(Guid);
    }
    sqlite3_finalize(Query); return true;
}
