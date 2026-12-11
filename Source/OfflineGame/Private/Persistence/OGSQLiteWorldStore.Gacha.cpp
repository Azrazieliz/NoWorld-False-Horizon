#include "Persistence/OGSQLiteWorldStore.h"

#include "sqlite/sqlite3.h"
#include "Persistence/OGSQLiteExactInteger.h"

namespace
{
bool BindGachaText(sqlite3_stmt* Statement, int32 Index, const FString& Value)
{
    FTCHARToUTF8 Utf8(*Value);
    return sqlite3_bind_text(
        Statement,
        Index,
        Utf8.Get(),
        Utf8.Length(),
        SQLITE_TRANSIENT) == SQLITE_OK;
}

FString GachaColumnText(sqlite3_stmt* Statement, int32 Column)
{
    const unsigned char* Text = sqlite3_column_text(Statement, Column);
    return Text
        ? UTF8_TO_TCHAR(reinterpret_cast<const char*>(Text))
        : FString();
}
// SQLite's binary TEXT key and ASCII-only NOCASE are not Unreal FName
// identity. Preserve the actual retained spelling after native comparison.
bool ResolvePityCategoryStorageKey(sqlite3* Database,const FOGEntityId& Ruler,FName Category,
    FString& StorageKey,FString& Error)
{
    StorageKey=Category.ToString();
    sqlite3_stmt* Statement=nullptr;
    const char* Sql="SELECT pity_category FROM gacha_states WHERE ruler_entity_id=?;";
    if (!Database || sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=TEXT("Cannot inspect the stored Gacha pity category."); return false; }
    if (!BindGachaText(Statement,1,Ruler.ToString()))
    { Error=TEXT("Cannot bind the Gacha pity owner."); sqlite3_finalize(Statement); return false; }
    bool bMatched=false;
    for (;;)
    {
        const int32 Step=sqlite3_step(Statement);
        if (Step==SQLITE_DONE) break;
        if (Step!=SQLITE_ROW)
        { Error=TEXT("Cannot read the stored Gacha pity category."); sqlite3_finalize(Statement); return false; }
        const FString Stored=GachaColumnText(Statement,0);
        if (FName(*Stored)==Category)
        {
            if (bMatched)
            { Error=TEXT("Historical Gacha pity rows share one compatible category; cannot combine ambiguous progress."); sqlite3_finalize(Statement); return false; }
            bMatched=true;
            StorageKey=Stored;
        }
    }
    sqlite3_finalize(Statement);
    return true;
}

}

bool FOGSQLiteWorldStore::UpsertGachaState(
    const FOGGachaStateRecord& State,
    FString& OutError)
{
    OutError.Reset();

    if (!State.RulerId.IsValid() ||
        State.PityCategory.IsNone() ||
        State.PullsSinceTopRarity < 0 ||
        State.TotalPulls < 0 || State.UpdatedWorldTick < 0)
    {
        OutError = TEXT("Gacha state contains invalid owner, category, counters or tick.");
        return false;
    }

    if (!BeginTransaction(OutError)) return false;
    auto Fail=[&]()
    {
        FString RollbackError;
        if (!RollbackTransaction(RollbackError)) OutError+=TEXT(" | Pity rollback: ")+RollbackError;
        return false;
    };
    FString StorageKey;
    if (!ResolvePityCategoryStorageKey(Database,State.RulerId,State.PityCategory,StorageKey,OutError)) return Fail();

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO gacha_states("
        "ruler_entity_id, pity_category, pulls_since_top_rarity, "
        "featured_guaranteed, total_pulls, updated_world_tick"
        ") VALUES(?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(ruler_entity_id, pity_category) DO UPDATE SET "
        "pulls_since_top_rarity = excluded.pulls_since_top_rarity, "
        "featured_guaranteed = excluded.featured_guaranteed, "
        "total_pulls = excluded.total_pulls, "
        "updated_world_tick = excluded.updated_world_tick "
        "WHERE typeof(gacha_states.total_pulls)='integer' AND gacha_states.total_pulls>=0 "
        "AND typeof(gacha_states.updated_world_tick)='integer' AND gacha_states.updated_world_tick>=0 "
        "AND typeof(gacha_states.pulls_since_top_rarity)='integer' "
        "AND gacha_states.pulls_since_top_rarity BETWEEN 0 AND 2147483647 "
        "AND typeof(gacha_states.featured_guaranteed)='integer' AND gacha_states.featured_guaranteed IN (0,1) "
        "AND excluded.updated_world_tick>=gacha_states.updated_world_tick "
        "AND (excluded.total_pulls>gacha_states.total_pulls OR "
        "(excluded.total_pulls=gacha_states.total_pulls "
        "AND excluded.pulls_since_top_rarity=gacha_states.pulls_since_top_rarity "
        "AND excluded.featured_guaranteed=gacha_states.featured_guaranteed "
        "AND excluded.updated_world_tick=gacha_states.updated_world_tick));";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare gacha-state upsert"));
        return Fail();
    }

    const bool bBound =
        BindGachaText(Statement, 1, State.RulerId.ToString()) &&
        BindGachaText(Statement, 2, StorageKey) &&
        sqlite3_bind_int(Statement, 3, State.PullsSinceTopRarity) == SQLITE_OK &&
        sqlite3_bind_int(Statement, 4, State.bFeaturedGuarantee ? 1 : 0) == SQLITE_OK &&
        sqlite3_bind_int64(Statement, 5, State.TotalPulls) == SQLITE_OK &&
        sqlite3_bind_int64(Statement, 6, State.UpdatedWorldTick) == SQLITE_OK;

    const bool bSucceeded =
        bBound &&
        sqlite3_step(Statement) == SQLITE_DONE;

    const bool bSaved=bSucceeded && sqlite3_changes(Database)==1;
    if (!bSaved)
        OutError=bSucceeded ? TEXT("Gacha pity chronology cannot rewind or rewrite a settled pull ordinal.") :
            LastError(TEXT("Upsert gacha state"));
    sqlite3_finalize(Statement);
    if (!bSaved || !CommitTransaction(OutError)) return Fail();
    return true;
}

bool FOGSQLiteWorldStore::TryReadGachaState(
    const FOGEntityId& RulerId,
    FName PityCategory,
    bool& bOutFound,
    FOGGachaStateRecord& OutState,
    FString& OutError) const
{
    bOutFound = false;
    OutState = FOGGachaStateRecord();
    OutError.Reset();

    if (!RulerId.IsValid() || PityCategory.IsNone())
    {
        OutError = TEXT("Gacha-state lookup requires a valid owner and pity category.");
        return false;
    }

    FString StorageKey;
    if (!ResolvePityCategoryStorageKey(Database,RulerId,PityCategory,StorageKey,OutError)) return false;

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT pulls_since_top_rarity, featured_guaranteed, "
        "total_pulls, updated_world_tick "
        "FROM gacha_states "
        "WHERE ruler_entity_id = ? AND pity_category = ?;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare gacha-state read"));
        return false;
    }

    const bool bBound =
        BindGachaText(Statement, 1, RulerId.ToString()) &&
        BindGachaText(Statement, 2, StorageKey);

    if (!bBound)
    {
        OutError = LastError(TEXT("Bind gacha-state read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 StepResult = sqlite3_step(Statement);
    if (StepResult == SQLITE_ROW)
    {
        if (!OGSQLiteExactInteger::InRange(Statement, 0, 0, MAX_int32) ||
            !OGSQLiteExactInteger::InRange(Statement, 1, 0, 1) ||
            !OGSQLiteExactInteger::InRange(Statement, 2, 0, MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement, 3, 0, MAX_int64))
        {
            OutError = TEXT("Stored gacha state contains an invalid counter, guarantee or clock.");
            sqlite3_finalize(Statement);
            return false;
        }

        bOutFound = true;
        OutState.RulerId = RulerId;
        OutState.PityCategory = PityCategory;
        OutState.PullsSinceTopRarity = sqlite3_column_int(Statement, 0);
        OutState.bFeaturedGuarantee = sqlite3_column_int(Statement, 1) != 0;
        OutState.TotalPulls = sqlite3_column_int64(Statement, 2);
        OutState.UpdatedWorldTick = sqlite3_column_int64(Statement, 3);
    }
    else if (StepResult != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read gacha state"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}
