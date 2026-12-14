#include "Persistence/OGSQLiteWorldStore.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Misc/ScopeExit.h"

#include "sqlite/sqlite3.h"
#include "Persistence/OGSQLiteExactInteger.h"

namespace
{
bool BindItemText(sqlite3_stmt* Statement, int32 Index, const FString& Value)
{
    FTCHARToUTF8 Utf8(*Value);
    return sqlite3_bind_text(Statement, Index, Utf8.Get(), Utf8.Length(), SQLITE_TRANSIENT) == SQLITE_OK;
}

FString ItemColumnText(sqlite3_stmt* Statement, int32 Column)
{
    const unsigned char* Text = sqlite3_column_text(Statement, Column);
    return Text ? UTF8_TO_TCHAR(reinterpret_cast<const char*>(Text)) : FString();
}

FOGEntityId ParseItemEntity(const FString& Value)
{
    if (Value.IsEmpty())
    {
        return FOGEntityId();
    }

    FGuid Guid;
    return FGuid::Parse(Value, Guid) ? FOGEntityId(Guid) : FOGEntityId();
}

bool BindOptionalItemEntity(sqlite3_stmt* Statement, int32 Index, const FOGEntityId& Id)
{
    return Id.IsValid()
        ? BindItemText(Statement, Index, Id.ToString())
        : sqlite3_bind_null(Statement, Index) == SQLITE_OK;
}

bool ReadCustodyConflict(sqlite3* Database, const char* Sql,
    const FOGEntityId& Subject, const FOGEntityId& ProposedOwner, bool& bConflict)
{
    sqlite3_stmt* Statement = nullptr;
    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
        return false;
    const bool bRead = BindItemText(Statement, 1, Subject.ToString()) &&
        BindOptionalItemEntity(Statement, 2, ProposedOwner) && sqlite3_step(Statement) == SQLITE_ROW;
    bConflict = bRead && sqlite3_column_int(Statement, 0) != 0;
    sqlite3_finalize(Statement);
    return bRead;
}

bool BindOptionalItemContent(sqlite3_stmt* Statement, int32 Index, const FOGContentId& Id)
{
    return Id.IsEmpty()
        ? sqlite3_bind_null(Statement, Index) == SQLITE_OK
        : BindItemText(Statement, Index, Id.ToString());
}

bool DecodeItemInstanceRow(sqlite3_stmt* Statement, const FOGEntityId& ItemId, int32 FirstColumn,
    FOGItemInstanceRecord& OutItem, FString& OutError)
{
    FOGItemInstanceRecord Item;
    Item.ItemId = ItemId;
    Item.DefinitionId = FOGContentId(ItemColumnText(Statement, FirstColumn));
    Item.OwnerEntityId = ParseItemEntity(ItemColumnText(Statement, FirstColumn + 1));
    Item.CurrentRankId = FOGContentId(ItemColumnText(Statement, FirstColumn + 2));
    Item.QualityId = FOGContentId(ItemColumnText(Statement, FirstColumn + 3));
    Item.DurabilityStateJson = ItemColumnText(Statement, FirstColumn + 4);
    Item.EvolutionStateJson = ItemColumnText(Statement, FirstColumn + 5);
    Item.HistoryStateJson = ItemColumnText(Statement, FirstColumn + 6);
    Item.CreatedWorldTick = sqlite3_column_int64(Statement, FirstColumn + 7);
    if (FName(*ItemColumnText(Statement, FirstColumn + 8)) != TEXT("item") ||
        !Item.DefinitionId.IsValid() ||
        (sqlite3_column_type(Statement, FirstColumn + 1) != SQLITE_NULL && !Item.OwnerEntityId.IsValid()) ||
        (sqlite3_column_type(Statement, FirstColumn + 2) != SQLITE_NULL && !Item.CurrentRankId.IsValid()) ||
        (sqlite3_column_type(Statement, FirstColumn + 3) != SQLITE_NULL && !Item.QualityId.IsValid()) ||
        sqlite3_column_type(Statement, FirstColumn + 7) != SQLITE_INTEGER || Item.CreatedWorldTick < 0)
    {
        OutError = TEXT("Stored item has invalid canonical identity, owner or typed state.");
        return false;
    }
    OutItem = MoveTemp(Item);
    return true;
}


bool DecodeInventoryContainerRow(sqlite3_stmt* Statement, const FOGEntityId& ContainerId, int32 FirstColumn,
    FOGInventoryContainerRecord& OutContainer, FString& OutError)
{
    FOGInventoryContainerRecord Container;
    Container.ContainerId = ContainerId;
    Container.OwnerEntityId = ParseItemEntity(ItemColumnText(Statement, FirstColumn));
    Container.ContainerTypeId = FOGContentId(ItemColumnText(Statement, FirstColumn + 1));
    Container.CapacityStateJson = ItemColumnText(Statement, FirstColumn + 2);
    if (!Container.OwnerEntityId.IsValid() || !Container.ContainerTypeId.IsValid() ||
        FName(*ItemColumnText(Statement, FirstColumn + 3)) != TEXT("inventory_container"))
    {
        OutError = TEXT("Stored inventory compartment has invalid canonical identity or owner.");
        return false;
    }
    OutContainer = MoveTemp(Container);
    return true;
}

}

bool FOGSQLiteWorldStore::UpsertItemInstance(
    const FOGItemInstanceRecord& Item,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (CreatedWorldTick < 0 || !Item.ItemId.IsValid() ||
        !Item.DefinitionId.IsValid() ||
        (!Item.CurrentRankId.IsEmpty() && !Item.CurrentRankId.IsValid()) ||
        (!Item.QualityId.IsEmpty() && !Item.QualityId.IsValid()))
    {
        OutError = TEXT("Item instance contains invalid identity/content data.");
        return false;
    }

    // Item entity and typed item data must agree even if the caller handles
    // a rejected write inside a larger transaction and continues.
    if (!BeginTransaction(OutError))
    {
        return false;
    }

    auto Fail = [this, &OutError](const FString& Error)
    {
        OutError = Error;
        FString RollbackError;
        if (!RollbackTransaction(RollbackError))
            OutError += TEXT(" | Rollback error: ") + RollbackError;
        return false;
    };

    // Changes of ownership must use the existing transfer path to detach
    // authoritative storage and equipment before rewriting the owner.
    const char* CustodySql =
        "SELECT EXISTS(SELECT 1 FROM item_instances AS item "
        "WHERE item.item_entity_id = ?1 AND item.owner_entity_id IS NOT ?2 "
        "AND (EXISTS(SELECT 1 FROM container_contents AS stored WHERE stored.item_entity_id = ?1) "
        "OR EXISTS(SELECT 1 FROM equipment_bindings AS equipped WHERE equipped.item_entity_id = ?1)));";
    bool bCustodyConflict = false;
    if (!ReadCustodyConflict(Database, CustodySql, Item.ItemId, Item.OwnerEntityId, bCustodyConflict))
        return Fail(LastError(TEXT("Read physical item custody")));
    if (bCustodyConflict)
        return Fail(TEXT("Detach the item from storage and equipment before changing its owner."));

    FString Error, ExistingState;
    bool bExisting = false;
    FName ExistingKind;
    int64 ExistingRevision = 0;
    if (!TryReadEntity(Item.ItemId, bExisting, ExistingKind, ExistingState, ExistingRevision, Error))
        return Fail(Error);
    if (bExisting && ExistingKind != TEXT("item"))
        return Fail(TEXT("An item cannot replace an unrelated canonical entity."));
    if (!UpsertEntity(
            Item.ItemId,
            FName(TEXT("item")),
            CreatedWorldTick,
            bExisting ? ExistingState : TEXT("{}"),
            Error))
    {
        return Fail(Error);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO item_instances("
        "item_entity_id, definition_content_id, owner_entity_id, current_rank_content_id, "
        "quality_content_id, durability_state_json, evolution_state_json, history_state_json"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8 WHERE EXISTS ("
        "SELECT 1 FROM entities anchor WHERE anchor.id=?1 "
        "AND typeof(anchor.created_world_tick)='integer' AND anchor.created_world_tick BETWEEN 0 AND ?9) "
        "AND (?3 IS NULL OR EXISTS (SELECT 1 FROM entities owner WHERE owner.id=?3 "
        "AND typeof(owner.created_world_tick)='integer' AND owner.created_world_tick BETWEEN 0 AND ?9)) "
        "ON CONFLICT(item_entity_id) DO UPDATE SET "
        "definition_content_id = excluded.definition_content_id, "
        "owner_entity_id = excluded.owner_entity_id, "
        "current_rank_content_id = excluded.current_rank_content_id, "
        "quality_content_id = excluded.quality_content_id, "
        "durability_state_json = excluded.durability_state_json, "
        "evolution_state_json = excluded.evolution_state_json, "
        "history_state_json = excluded.history_state_json;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        return Fail(LastError(TEXT("Prepare item instance upsert")));
    }

    const bool bSucceeded =
        BindItemText(Statement, 1, Item.ItemId.ToString()) &&
        BindItemText(Statement, 2, Item.DefinitionId.ToString()) &&
        BindOptionalItemEntity(Statement, 3, Item.OwnerEntityId) &&
        BindOptionalItemContent(Statement, 4, Item.CurrentRankId) &&
        BindOptionalItemContent(Statement, 5, Item.QualityId) &&
        BindItemText(Statement, 6, Item.DurabilityStateJson.IsEmpty() ? TEXT("{}") : Item.DurabilityStateJson) &&
        BindItemText(Statement, 7, Item.EvolutionStateJson.IsEmpty() ? TEXT("{}") : Item.EvolutionStateJson) &&
        BindItemText(Statement, 8, Item.HistoryStateJson.IsEmpty() ? TEXT("{}") : Item.HistoryStateJson) &&
        sqlite3_bind_int64(Statement, 9, CreatedWorldTick) == SQLITE_OK &&
        sqlite3_step(Statement) == SQLITE_DONE;

    const bool bApplied = bSucceeded && sqlite3_changes(Database) == 1;
    const FString SqlError = bApplied ? FString() : bSucceeded
        ? TEXT("Item custody cannot predate its exact canonical item or owner.")
        : LastError(TEXT("Upsert item instance"));
    sqlite3_finalize(Statement);

    if (!bApplied)
    {
        return Fail(SqlError);
    }

    if (!CommitTransaction(OutError))
        return Fail(FString(OutError));

    return true;
}

bool FOGSQLiteWorldStore::TryReadItemInstance(
    const FOGEntityId& ItemId,
    bool& bOutFound,
    FOGItemInstanceRecord& OutItem,
    FString& OutError) const
{
    bOutFound = false;
    OutItem = FOGItemInstanceRecord();
    OutError.Reset();

    if (!ItemId.IsValid())
    {
        OutError = TEXT("Item lookup requires a valid ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT definition_content_id, owner_entity_id, current_rank_content_id, quality_content_id, "
        "durability_state_json, evolution_state_json, history_state_json, e.created_world_tick, e.kind "
        "FROM item_instances i LEFT JOIN entities e ON e.id=i.item_entity_id WHERE i.item_entity_id = ?;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare item instance read"));
        return false;
    }

    if (!BindItemText(Statement, 1, ItemId.ToString()))
    {
        OutError = LastError(TEXT("Bind item instance read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step = sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        bOutFound = DecodeItemInstanceRow(Statement, ItemId, 0, OutItem, OutError);
        sqlite3_finalize(Statement);
        return bOutFound;
    }
    else if (Step != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read item instance"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

namespace OGMerchantLotStorage
{
// The original list permits older UUID spellings. Sorting them as raw
// database strings could change which physical items a supplier releases.
// Also retain the full decoder for embedded nulls, atypical column types
// and IDs outside the ASCII subset where FOGContentId and binary equality
// are interchangeable. Non-ASCII definitions remain legal in the fallback.
constexpr const TCHAR* Legacy=
    TEXT("typeof(item_entity_id)<>'text' OR instr(item_entity_id,char(0))<>0 OR length(item_entity_id)<>36 ")
    TEXT("OR substr(item_entity_id,9,1)<>'-' OR substr(item_entity_id,14,1)<>'-' ")
    TEXT("OR substr(item_entity_id,19,1)<>'-' OR substr(item_entity_id,24,1)<>'-' ")
    TEXT("OR length(replace(item_entity_id,'-',''))<>32 OR item_entity_id GLOB '*[^a-f0-9-]*' ")
    TEXT("OR item_entity_id='00000000-0000-0000-0000-000000000000' ")
    TEXT("OR typeof(definition_content_id)<>'text' OR instr(definition_content_id,char(0))<>0 ")
    TEXT("OR definition_content_id GLOB '*[^a-z0-9._:/-]*' ")
    TEXT("OR (current_rank_content_id IS NOT NULL AND (typeof(current_rank_content_id)<>'text' OR ")
    TEXT("current_rank_content_id='' OR instr(current_rank_content_id,char(0))<>0 OR ")
    TEXT("current_rank_content_id GLOB '*[^a-z0-9._:/-]*')) ")
    TEXT("OR (quality_content_id IS NOT NULL AND (typeof(quality_content_id)<>'text' OR ")
    TEXT("quality_content_id='' OR instr(quality_content_id,char(0))<>0 OR ")
    TEXT("quality_content_id GLOB '*[^a-z0-9._:/-]*'))");
}

bool FOGSQLiteWorldStore::EnsureMerchantStockIndexes(FString& Error) const
{
    return ExecuteSql(TEXT("CREATE INDEX IF NOT EXISTS idx_item_merchant_lots ON item_instances(")
        TEXT("owner_entity_id,definition_content_id,current_rank_content_id,quality_content_id,item_entity_id) ")
        TEXT("WHERE owner_entity_id IS NOT NULL;"),Error) &&
        ExecuteSql(FString::Printf(TEXT("CREATE INDEX IF NOT EXISTS idx_item_merchant_legacy ON item_instances(owner_entity_id) ")
            TEXT("WHERE %s;"),OGMerchantLotStorage::Legacy),Error);
}

bool FOGSQLiteWorldStore::ListMerchantStockPage(const FOGEntityId& Owner,const FOGContentId& Object,
    const FOGContentId& Rank,const FOGContentId& Quality,const FOGEntityId& After,int32 Limit,
    TArray<FOGItemInstanceRecord>& Out,FOGEntityId& Next,bool& bIndexed,FString& Error) const
{
    Out.Reset(); Next={}; bIndexed=false; Error.Reset();
    if (!Database || !bCanonicalWritableConnection || !bTransactionActive || sqlite3_get_autocommit(Database) ||
        !Owner.IsValid() || !Object.IsValid() || (!Rank.IsEmpty() && !Rank.IsValid()) ||
        (!Quality.IsEmpty() && !Quality.IsValid()) || Limit<=0)
    { Error=TEXT("Merchant lot discovery requires its exact stock and canonical transaction."); return false; }
    if (!After.IsValid())
    {
        auto Ascii=[](const FOGContentId& Id)
        {
            for (const TCHAR Code:Id.Value) if (static_cast<uint32>(Code)>127u) return false;
            return true;
        };
        if (!Ascii(Object) || !Ascii(Rank) || !Ascii(Quality)) return true;
        const FString Probe=FString::Printf(TEXT("SELECT 1 FROM item_instances WHERE owner_entity_id=?1 AND (%s) LIMIT 1;"),
            OGMerchantLotStorage::Legacy);
        sqlite3_stmt* Check=nullptr;
        if (sqlite3_prepare_v2(Database,TCHAR_TO_UTF8(*Probe),-1,&Check,nullptr)!=SQLITE_OK)
        { Error=LastError(TEXT("Prepare merchant stock compatibility")); return false; }
        const int32 Step=BindItemText(Check,1,Owner.ToString())?sqlite3_step(Check):SQLITE_ERROR;
        sqlite3_finalize(Check);
        if (Step==SQLITE_ROW) return true;
        if (Step!=SQLITE_DONE) { Error=LastError(TEXT("Read merchant stock compatibility")); return false; }
    }
    sqlite3_stmt* Statement=nullptr;
    const char* Sql=
        "SELECT i.item_entity_id,i.definition_content_id,i.owner_entity_id,i.current_rank_content_id,i.quality_content_id,"
        "i.durability_state_json,i.evolution_state_json,i.history_state_json,e.created_world_tick,e.kind "
        "FROM item_instances i LEFT JOIN entities e ON e.id=i.item_entity_id "
        "WHERE i.owner_entity_id=?1 AND i.definition_content_id=?2 AND i.current_rank_content_id IS ?3 "
        "AND i.quality_content_id IS ?4 AND i.item_entity_id>?5 ORDER BY i.item_entity_id LIMIT ?6;";
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare merchant lot page")); return false; }
    ON_SCOPE_EXIT {sqlite3_finalize(Statement);};
    if (!BindItemText(Statement,1,Owner.ToString()) || !BindItemText(Statement,2,Object.ToString()) ||
        !BindOptionalItemContent(Statement,3,Rank) || !BindOptionalItemContent(Statement,4,Quality) ||
        !BindItemText(Statement,5,After.IsValid()?After.ToString():FString()) ||
        sqlite3_bind_int(Statement,6,Limit)!=SQLITE_OK)
    { Error=LastError(TEXT("Bind merchant lot page")); return false; }
    for (;;)
    {
        const int32 Step=sqlite3_step(Statement);
        if (Step==SQLITE_DONE) break;
        if (Step!=SQLITE_ROW) { Out.Reset(); Error=LastError(TEXT("Read merchant lot page")); return false; }
        const FString Raw=ItemColumnText(Statement,0);
        const FOGEntityId Id=ParseItemEntity(Raw); FOGItemInstanceRecord Item;
        if (!Id.IsValid() || Id.ToString()!=Raw || !DecodeItemInstanceRow(Statement,Id,1,Item,Error) ||
            Item.OwnerEntityId!=Owner || Item.DefinitionId!=Object || Item.CurrentRankId!=Rank || Item.QualityId!=Quality)
        {
            Out.Reset();
            if (Error.IsEmpty()) Error=TEXT("The physical item does not match the merchant stock page.");
            return false;
        }
        Out.Add(MoveTemp(Item));
    }
    bIndexed=true;
    if (Out.Num()==Limit) Next=Out.Last().ItemId;
    return true;
}

bool FOGSQLiteWorldStore::ListItemInstancesByOwner(
    const FOGEntityId& OwnerId,
    TArray<FOGItemInstanceRecord>& OutItems,
    FString& OutError) const
{
    OutItems.Reset();
    OutError.Reset();

    if (!OwnerId.IsValid())
    {
        OutError = TEXT("Item owner list requires a valid owner.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT i.item_entity_id, i.definition_content_id, i.owner_entity_id, "
        "i.current_rank_content_id, i.quality_content_id, i.durability_state_json, "
        "i.evolution_state_json, i.history_state_json, e.created_world_tick, e.kind "
        "FROM item_instances i LEFT JOIN entities e ON e.id=i.item_entity_id "
        "WHERE i.owner_entity_id = ? ORDER BY i.item_entity_id;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare item owner list"));
        return false;
    }

    if (!BindItemText(Statement, 1, OwnerId.ToString()))
    {
        OutError = LastError(TEXT("Bind item owner list"));
        sqlite3_finalize(Statement);
        return false;
    }

    // Keep ownership predicate, row data and canonical item identity in one
    // SQLite read view instead of re-reading each selected ID after finalization.
    for (;;)
    {
        const int32 Step = sqlite3_step(Statement);
        if (Step == SQLITE_DONE) break;
        if (Step != SQLITE_ROW)
        {
            OutError = LastError(TEXT("Read item owner list"));
            sqlite3_finalize(Statement);
            OutItems.Reset();
            return false;
        }

        const FOGEntityId Id = ParseItemEntity(ItemColumnText(Statement, 0));
        FOGItemInstanceRecord Item;
        if (!Id.IsValid() || !DecodeItemInstanceRow(Statement, Id, 1, Item, OutError) ||
            Item.OwnerEntityId != OwnerId)
        {
            if (OutError.IsEmpty()) OutError = TEXT("Stored item list does not match canonical owner identity.");
            sqlite3_finalize(Statement);
            OutItems.Reset();
            return false;
        }
        OutItems.Add(MoveTemp(Item));
    }
    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertItemModifier(
    const FOGItemModifierRecord& Modifier,
    FString& OutError)
{
    OutError.Reset();

    if (!Modifier.ItemId.IsValid() ||
        !Modifier.ModifierId.IsValid() ||
        Modifier.Ordinal < 0)
    {
        OutError = TEXT("Item modifier is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO item_modifiers(item_entity_id, modifier_content_id, ordinal, state_json) "
        "SELECT ?1, ?2, ?3, ?4 WHERE EXISTS ("
        "SELECT 1 FROM item_instances i JOIN entities e ON e.id=i.item_entity_id "
        "WHERE i.item_entity_id=?1 AND e.kind='item' COLLATE NOCASE) "
        "ON CONFLICT(item_entity_id, modifier_content_id, ordinal) DO UPDATE SET "
        "state_json = excluded.state_json;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare item modifier upsert"));
        return false;
    }

    const bool bSucceeded =
        BindItemText(Statement, 1, Modifier.ItemId.ToString()) &&
        BindItemText(Statement, 2, Modifier.ModifierId.ToString()) &&
        sqlite3_bind_int(Statement, 3, Modifier.Ordinal) == SQLITE_OK &&
        BindItemText(Statement, 4, Modifier.StateJson.IsEmpty() ? TEXT("{}") : Modifier.StateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    const bool bApplied = bSucceeded && sqlite3_changes(Database) == 1;
    if (!bApplied)
        OutError = bSucceeded ? TEXT("Item modifier requires an existing canonical item.")
                              : LastError(TEXT("Upsert item modifier"));
    sqlite3_finalize(Statement);
    return bApplied;
}

bool FOGSQLiteWorldStore::ListItemModifiers(
    const FOGEntityId& ItemId,
    TArray<FOGItemModifierRecord>& OutModifiers,
    FString& OutError) const
{
    OutModifiers.Reset();
    OutError.Reset();

    if (!ItemId.IsValid())
    {
        OutError = TEXT("Item modifier list requires a valid item.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT m.modifier_content_id, m.ordinal, m.state_json, e.kind FROM item_modifiers m "
        "LEFT JOIN entities e ON e.id=m.item_entity_id "
        "WHERE m.item_entity_id = ? ORDER BY m.ordinal, m.modifier_content_id;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare item modifier list"));
        return false;
    }

    if (!BindItemText(Statement, 1, ItemId.ToString()))
    {
        OutError = LastError(TEXT("Bind item modifier list"));
        sqlite3_finalize(Statement);
        return false;
    }

    for (;;)
    {
        const int32 Step = sqlite3_step(Statement);
        if (Step == SQLITE_DONE)
        {
            break;
        }
        if (Step != SQLITE_ROW)
        {
            OutError = LastError(TEXT("Read item modifier list"));
            sqlite3_finalize(Statement);
            OutModifiers.Reset();
            return false;
        }

        if (FName(*ItemColumnText(Statement, 3)) != TEXT("item") ||
            !OGSQLiteExactInteger::InRange(Statement, 1, 0, MAX_int32))
        {
            OutError = TEXT("Stored item modifier has invalid canonical item identity or ordinal.");
            sqlite3_finalize(Statement);
            OutModifiers.Reset();
            return false;
        }

        FOGItemModifierRecord Modifier;
        Modifier.ItemId = ItemId;
        Modifier.ModifierId = FOGContentId(ItemColumnText(Statement, 0));
        Modifier.Ordinal = sqlite3_column_int(Statement, 1);
        Modifier.StateJson = ItemColumnText(Statement, 2);

        if (!Modifier.ModifierId.IsValid())
        {
            OutError = TEXT("Stored item modifier has invalid content ID.");
            sqlite3_finalize(Statement);
            OutModifiers.Reset();
            return false;
        }
        OutModifiers.Add(MoveTemp(Modifier));
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertEquipmentBinding(
    const FOGEquipmentBindingRecord& Binding,
    FString& OutError)
{
    OutError.Reset();

    if (!Binding.WearerEntityId.IsValid() ||
        !Binding.SlotId.IsValid() ||
        !Binding.ItemId.IsValid())
    {
        OutError = TEXT("Equipment binding is invalid.");
        return false;
    }

    // Physically bind only a live Manifestation's own property or its
    // Ruler's property; other wearer types may bind their own property.
    // The reviewed storage handoff removes one owned unit before binding.
    // Do not allow this writer to bind a stowed stock stack or duplicate custody.
    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO equipment_bindings(wearer_entity_id, slot_content_id, item_entity_id, state_json) "
        "SELECT ?1, ?2, ?3, ?4 FROM item_instances i "
        "JOIN entities wearer ON wearer.id = ?1 "
        "LEFT JOIN character_manifestations m ON m.manifestation_entity_id = wearer.id "
        "WHERE i.item_entity_id = ?3 AND ("
        "(wearer.kind <> 'character_manifestation' AND m.manifestation_entity_id IS NULL AND i.owner_entity_id = ?1) OR "
        "(wearer.kind = 'character_manifestation' AND lower(m.lifecycle_state) IN ('active', 'grand') "
        "AND i.owner_entity_id IN (?1, m.owning_ruler_entity_id))) "
        "AND NOT EXISTS(SELECT 1 FROM container_contents stored WHERE stored.item_entity_id = ?3) "
        "AND NOT EXISTS(SELECT 1 FROM equipment_bindings prior WHERE prior.item_entity_id = ?3 "
        "AND (prior.wearer_entity_id <> ?1 OR prior.slot_content_id <> ?2)) "
        "ON CONFLICT(wearer_entity_id, slot_content_id) DO UPDATE SET "
        "item_entity_id = excluded.item_entity_id, state_json = excluded.state_json;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare equipment binding upsert"));
        return false;
    }

    const bool bSucceeded =
        BindItemText(Statement, 1, Binding.WearerEntityId.ToString()) &&
        BindItemText(Statement, 2, Binding.SlotId.ToString()) &&
        BindItemText(Statement, 3, Binding.ItemId.ToString()) &&
        BindItemText(Statement, 4, Binding.StateJson.IsEmpty() ? TEXT("{}") : Binding.StateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError = LastError(TEXT("Upsert equipment binding"));
    }
    const bool bAccepted = bSucceeded && sqlite3_changes(Database) == 1;
    if (bSucceeded && !bAccepted)
    {
        OutError = TEXT("Equipment requires lawful live custody, no storage placement and no other equipped slot.");
    }
    sqlite3_finalize(Statement);
    return bAccepted;
}

bool FOGSQLiteWorldStore::TryReadEquipmentBinding(
    const FOGEntityId& WearerId,
    const FOGContentId& SlotId,
    bool& bOutFound,
    FOGEquipmentBindingRecord& OutBinding,
    FString& OutError) const
{
    bOutFound = false;
    OutBinding = FOGEquipmentBindingRecord();
    OutError.Reset();

    if (!WearerId.IsValid() || !SlotId.IsValid())
    {
        OutError = TEXT("Equipment binding lookup is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT item_entity_id, state_json FROM equipment_bindings "
        "WHERE wearer_entity_id = ? AND slot_content_id = ?;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare equipment binding read"));
        return false;
    }

    if (!BindItemText(Statement, 1, WearerId.ToString()) ||
        !BindItemText(Statement, 2, SlotId.ToString()))
    {
        OutError = LastError(TEXT("Bind equipment binding read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step = sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        bOutFound = true;
        OutBinding.WearerEntityId = WearerId;
        OutBinding.SlotId = SlotId;
        OutBinding.ItemId = ParseItemEntity(ItemColumnText(Statement, 0));
        OutBinding.StateJson = ItemColumnText(Statement, 1);

        if (!OutBinding.ItemId.IsValid())
        {
            OutError = TEXT("Stored equipment binding has invalid item ID.");
            sqlite3_finalize(Statement);
            return false;
        }
    }
    else if (Step != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read equipment binding"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::TryReadEquipmentBindingByItem(
    const FOGEntityId& ItemId, bool& Found, FOGEquipmentBindingRecord& Binding, FString& Error) const
{
    Found=false; Binding=FOGEquipmentBindingRecord(); Error.Reset();
    if (!ItemId.IsValid()) { Error=TEXT("Equipment lookup requires a valid item."); return false; }
    sqlite3_stmt* Statement=nullptr;
    const char* Sql="SELECT wearer_entity_id, slot_content_id, state_json FROM equipment_bindings WHERE item_entity_id = ? LIMIT 2;";
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare reverse equipment lookup")); return false; }
    if (!BindItemText(Statement,1,ItemId.ToString()))
    { Error=LastError(TEXT("Bind reverse equipment lookup")); sqlite3_finalize(Statement); return false; }
    const int32 Step=sqlite3_step(Statement);
    if (Step==SQLITE_DONE) { sqlite3_finalize(Statement); return true; }
    if (Step!=SQLITE_ROW)
    { Error=LastError(TEXT("Read reverse equipment lookup")); sqlite3_finalize(Statement); return false; }
    FOGEquipmentBindingRecord Candidate;
    Candidate.ItemId=ItemId; Candidate.WearerEntityId=ParseItemEntity(ItemColumnText(Statement,0));
    Candidate.SlotId=FOGContentId(ItemColumnText(Statement,1)); Candidate.StateJson=ItemColumnText(Statement,2);
    const int32 Next=sqlite3_step(Statement);
    if (Next!=SQLITE_DONE || !Candidate.WearerEntityId.IsValid() || !Candidate.SlotId.IsValid())
    {
        Error=Next==SQLITE_ROW?TEXT("A physical item has multiple equipment bindings."):
            Next!=SQLITE_DONE?LastError(TEXT("Complete reverse equipment lookup")):TEXT("Invalid stored equipment identity.");
        sqlite3_finalize(Statement); return false;
    }
    sqlite3_finalize(Statement); Found=true; Binding=MoveTemp(Candidate); return true;
}

bool FOGSQLiteWorldStore::ListEquipmentBindings(
    const FOGEntityId& WearerId,
    TArray<FOGEquipmentBindingRecord>& OutBindings,
    FString& OutError) const
{
    OutBindings.Reset();
    OutError.Reset();

    if (!WearerId.IsValid())
    {
        OutError = TEXT("Equipment binding list requires a valid wearer.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT slot_content_id, item_entity_id, state_json FROM equipment_bindings "
        "WHERE wearer_entity_id = ? ORDER BY slot_content_id;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare equipment binding list"));
        return false;
    }

    if (!BindItemText(Statement, 1, WearerId.ToString()))
    {
        OutError = LastError(TEXT("Bind equipment binding list"));
        sqlite3_finalize(Statement);
        return false;
    }

    for (;;)
    {
        const int32 Step = sqlite3_step(Statement);
        if (Step == SQLITE_DONE)
        {
            break;
        }
        if (Step != SQLITE_ROW)
        {
            OutError = LastError(TEXT("Read equipment binding list"));
            sqlite3_finalize(Statement);
            OutBindings.Reset();
            return false;
        }

        FOGEquipmentBindingRecord Binding;
        Binding.WearerEntityId = WearerId;
        Binding.SlotId = FOGContentId(ItemColumnText(Statement, 0));
        Binding.ItemId = ParseItemEntity(ItemColumnText(Statement, 1));
        Binding.StateJson = ItemColumnText(Statement, 2);
        if (!Binding.SlotId.IsValid() || !Binding.ItemId.IsValid())
        {
            OutError = TEXT("Stored equipment binding list contains invalid physical identity.");
            sqlite3_finalize(Statement);
            OutBindings.Reset();
            return false;
        }
        OutBindings.Add(MoveTemp(Binding));
    }
    sqlite3_finalize(Statement);

    return true;
}

bool FOGSQLiteWorldStore::DeleteEquipmentBindingsForItem(
    const FOGEntityId& ItemId,
    FString& OutError)
{
    OutError.Reset();

    if (!ItemId.IsValid())
    {
        OutError =
            TEXT("Equipment-binding cleanup requires a valid item ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "DELETE FROM equipment_bindings WHERE item_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare equipment-binding cleanup"));
        return false;
    }

    const bool bSucceeded =
        BindItemText(
            Statement,
            1,
            ItemId.ToString()) &&
        sqlite3_step(
            Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError =
            LastError(
                TEXT("Delete equipment bindings for item"));
    }

    sqlite3_finalize(
        Statement);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::UpsertInventoryContainer(
    const FOGInventoryContainerRecord& Container,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (CreatedWorldTick < 0 || !Container.ContainerId.IsValid() ||
        !Container.OwnerEntityId.IsValid() ||
        !Container.ContainerTypeId.IsValid())
    {
        OutError = TEXT("Inventory container is invalid.");
        return false;
    }

    // Own a local savepoint even if the storage/economy caller already
    // has a wider transaction. A refused typed row cannot alter its entity.
    if (!BeginTransaction(OutError))
    {
        return false;
    }

    auto Fail = [this, &OutError](const FString& Error)
    {
        OutError = Error;
        FString RollbackError;
        if (!RollbackTransaction(RollbackError))
            OutError += TEXT(" | Rollback error: ") + RollbackError;
        return false;
    };

    const char* CustodySql =
        "SELECT EXISTS(SELECT 1 FROM inventory_containers AS storage "
        "WHERE storage.container_entity_id = ?1 AND storage.owner_entity_id IS NOT ?2 "
        "AND EXISTS(SELECT 1 FROM container_contents AS stored WHERE stored.container_entity_id = ?1));";
    bool bCustodyConflict = false;
    if (!ReadCustodyConflict(Database, CustodySql, Container.ContainerId, Container.OwnerEntityId, bCustodyConflict))
        return Fail(LastError(TEXT("Read physical compartment custody")));
    if (bCustodyConflict)
        return Fail(TEXT("Empty the physical compartment before changing its owner."));

    FString Error, ExistingState;
    bool bExisting = false;
    FName ExistingKind;
    int64 ExistingRevision = 0;
    if (!TryReadEntity(Container.ContainerId, bExisting, ExistingKind, ExistingState, ExistingRevision, Error))
        return Fail(Error);
    if (bExisting && ExistingKind != TEXT("inventory_container"))
        return Fail(TEXT("An inventory compartment cannot replace an unrelated canonical entity."));
    if (!UpsertEntity(
            Container.ContainerId,
            FName(TEXT("inventory_container")),
            CreatedWorldTick,
            bExisting ? ExistingState : TEXT("{}"),
            Error))
    {
        return Fail(Error);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO inventory_containers(container_entity_id, owner_entity_id, container_type_content_id, capacity_state_json) "
        "VALUES(?, ?, ?, ?) "
        "ON CONFLICT(container_entity_id) DO UPDATE SET "
        "owner_entity_id = excluded.owner_entity_id, "
        "container_type_content_id = excluded.container_type_content_id, "
        "capacity_state_json = excluded.capacity_state_json;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        return Fail(LastError(TEXT("Prepare inventory container upsert")));
    }

    const bool bSucceeded =
        BindItemText(Statement, 1, Container.ContainerId.ToString()) &&
        BindItemText(Statement, 2, Container.OwnerEntityId.ToString()) &&
        BindItemText(Statement, 3, Container.ContainerTypeId.ToString()) &&
        BindItemText(Statement, 4, Container.CapacityStateJson.IsEmpty() ? TEXT("{}") : Container.CapacityStateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    const FString SqlError = bSucceeded ? FString() : LastError(TEXT("Upsert inventory container"));
    sqlite3_finalize(Statement);

    if (!bSucceeded)
    {
        return Fail(SqlError);
    }

    if (!CommitTransaction(OutError))
        return Fail(FString(OutError));
    return true;
}

bool FOGSQLiteWorldStore::TryReadInventoryContainer(
    const FOGEntityId& ContainerId,
    bool& bOutFound,
    FOGInventoryContainerRecord& OutContainer,
    FString& OutError) const
{
    bOutFound = false;
    OutContainer = FOGInventoryContainerRecord();
    OutError.Reset();

    if (!ContainerId.IsValid())
    {
        OutError = TEXT("Inventory container lookup requires a valid ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT c.owner_entity_id, c.container_type_content_id, c.capacity_state_json, e.kind "
        "FROM inventory_containers c LEFT JOIN entities e ON e.id=c.container_entity_id "
        "WHERE c.container_entity_id = ?;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare inventory container read"));
        return false;
    }

    if (!BindItemText(Statement, 1, ContainerId.ToString()))
    {
        OutError = LastError(TEXT("Bind inventory container read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step = sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        bOutFound = DecodeInventoryContainerRow(Statement, ContainerId, 0, OutContainer, OutError);
        sqlite3_finalize(Statement);
        return bOutFound;
    }
    else if (Step != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read inventory container"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListInventoryContainersByOwner(
    const FOGEntityId& OwnerId,
    TArray<FOGInventoryContainerRecord>& OutContainers,
    FString& OutError) const
{
    OutContainers.Reset();
    OutError.Reset();

    if (!OwnerId.IsValid())
    {
        OutError = TEXT("Inventory container list requires a valid owner.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT c.container_entity_id, c.owner_entity_id, c.container_type_content_id, c.capacity_state_json, e.kind "
        "FROM inventory_containers c LEFT JOIN entities e ON e.id=c.container_entity_id "
        "WHERE c.owner_entity_id = ? ORDER BY c.container_entity_id;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare inventory container list"));
        return false;
    }

    if (!BindItemText(Statement, 1, OwnerId.ToString()))
    {
        OutError = LastError(TEXT("Bind inventory container list"));
        sqlite3_finalize(Statement);
        return false;
    }

    for (;;)
    {
        const int32 Step = sqlite3_step(Statement);
        if (Step == SQLITE_DONE) break;
        if (Step != SQLITE_ROW)
        {
            OutError = LastError(TEXT("Read inventory container list"));
            sqlite3_finalize(Statement);
            OutContainers.Reset();
            return false;
        }

        const FOGEntityId Id = ParseItemEntity(ItemColumnText(Statement, 0));
        FOGInventoryContainerRecord Container;
        if (!Id.IsValid() || !DecodeInventoryContainerRow(Statement, Id, 1, Container, OutError) ||
            Container.OwnerEntityId != OwnerId)
        {
            if (OutError.IsEmpty()) OutError = TEXT("Stored inventory compartment list does not match canonical owner.");
            sqlite3_finalize(Statement);
            OutContainers.Reset();
            return false;
        }
        OutContainers.Add(MoveTemp(Container));
    }
    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertContainerContent(
    const FOGContainerContentRecord& Content,
    FString& OutError)
{
    OutError.Reset();

    if (!Content.ContainerId.IsValid() ||
        !Content.ItemId.IsValid() ||
        Content.Amount <= 0)
    {
        OutError = TEXT("Container content is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO container_contents(container_entity_id, item_entity_id, amount) "
        "SELECT ?1, ?2, ?3 WHERE EXISTS ("
        "SELECT 1 FROM inventory_containers AS container "
        "JOIN item_instances AS item ON item.item_entity_id = ?2 AND item.owner_entity_id = container.owner_entity_id "
        "WHERE container.container_entity_id = ?1"
        ") AND NOT EXISTS ("
        "SELECT 1 FROM container_contents AS prior "
        "WHERE prior.item_entity_id = ?2 AND prior.container_entity_id <> ?1"
        ") AND NOT EXISTS (SELECT 1 FROM equipment_bindings bound WHERE bound.item_entity_id = ?2) "
        "ON CONFLICT(container_entity_id, item_entity_id) DO UPDATE SET amount = excluded.amount;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare container content upsert"));
        return false;
    }

    const bool bSucceeded =
        BindItemText(Statement, 1, Content.ContainerId.ToString()) &&
        BindItemText(Statement, 2, Content.ItemId.ToString()) &&
        sqlite3_bind_int64(Statement, 3, Content.Amount) == SQLITE_OK &&
        sqlite3_step(Statement) == SQLITE_DONE;

    const bool bPlaced = bSucceeded && sqlite3_changes(Database) == 1;
    if (!bPlaced)
    {
        OutError = bSucceeded
            ? TEXT("Physical placement requires the same owner, no other stored location and no equipped slot.")
            : LastError(TEXT("Upsert container content"));
    }
    sqlite3_finalize(Statement);
    return bPlaced;
}

bool FOGSQLiteWorldStore::ListContainerContents(
    const FOGEntityId& ContainerId,
    TArray<FOGContainerContentRecord>& OutContents,
    FString& OutError) const
{
    OutContents.Reset();
    OutError.Reset();

    if (!ContainerId.IsValid())
    {
        OutError = TEXT("Container content list requires a valid container.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT item_entity_id, amount FROM container_contents "
        "WHERE container_entity_id = ? ORDER BY item_entity_id;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare container content list"));
        return false;
    }

    if (!BindItemText(Statement, 1, ContainerId.ToString()))
    {
        OutError = LastError(TEXT("Bind container content list"));
        sqlite3_finalize(Statement);
        return false;
    }

    for (;;)
    {
        const int32 Step = sqlite3_step(Statement);
        if (Step == SQLITE_DONE)
        {
            break;
        }
        if (Step != SQLITE_ROW)
        {
            OutError = LastError(TEXT("Read container content list"));
            sqlite3_finalize(Statement);
            OutContents.Reset();
            return false;
        }

        if (!OGSQLiteExactInteger::InRange(Statement, 1, 1, MAX_int64))
        {
            OutError = TEXT("Stored container quantity is not a positive exact integer.");
            sqlite3_finalize(Statement);
            OutContents.Reset();
            return false;
        }

        FOGContainerContentRecord Row;
        Row.ContainerId = ContainerId;
        Row.ItemId = ParseItemEntity(ItemColumnText(Statement, 0));
        Row.Amount = sqlite3_column_int64(Statement, 1);

        if (!Row.ItemId.IsValid() || Row.Amount <= 0)
        {
            OutError = TEXT("Stored container content is invalid.");
            sqlite3_finalize(Statement);
            OutContents.Reset();
            return false;
        }
        OutContents.Add(MoveTemp(Row));
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListContainerPlacementsForItem(const FOGEntityId& ItemId,
    TArray<FOGContainerContentRecord>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    if (!ItemId.IsValid()) { Error=TEXT("Storage lookup requires a real item."); return false; }
    sqlite3_stmt* Statement=nullptr;
    if (sqlite3_prepare_v2(Database,"SELECT container_entity_id, amount FROM container_contents "
        "WHERE item_entity_id = ? ORDER BY container_entity_id;",-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare item location lookup")); return false; }
    if (!BindItemText(Statement,1,ItemId.ToString()))
    {
        Error=LastError(TEXT("Bind item location lookup"));
        sqlite3_finalize(Statement); return false;
    }
    TArray<FOGContainerContentRecord> Rows;
    int32 Step;
    while ((Step=sqlite3_step(Statement))==SQLITE_ROW)
    {
        if (!OGSQLiteExactInteger::InRange(Statement, 1, 1, MAX_int64))
        {
            Error=TEXT("Stored item placement quantity is not a positive exact integer.");
            sqlite3_finalize(Statement); return false;
        }
        FOGContainerContentRecord Row;
        Row.ItemId=ItemId; Row.ContainerId=ParseItemEntity(ItemColumnText(Statement,0));
        Row.Amount=sqlite3_column_int64(Statement,1);
        if (!Row.ContainerId.IsValid() || Row.Amount<=0)
        {
            Error=TEXT("Stored item location is invalid.");
            sqlite3_finalize(Statement); return false;
        }
        Rows.Add(MoveTemp(Row));
    }
    if (Step!=SQLITE_DONE) Error=LastError(TEXT("Read item location lookup"));
    sqlite3_finalize(Statement);
    if (Step!=SQLITE_DONE) return false;
    Out=MoveTemp(Rows);
    return true;
}

bool FOGSQLiteWorldStore::DeleteContainerContentsForItem(
    const FOGEntityId& ItemId,
    FString& OutError)
{
    OutError.Reset();

    if (!ItemId.IsValid())
    {
        OutError =
            TEXT("Container-content cleanup requires a valid item ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "DELETE FROM container_contents WHERE item_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare container-content cleanup"));
        return false;
    }

    const bool bSucceeded =
        BindItemText(
            Statement,
            1,
            ItemId.ToString()) &&
        sqlite3_step(
            Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError =
            LastError(
                TEXT("Delete container contents for item"));
    }

    sqlite3_finalize(
        Statement);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::UpsertItemOwnerAffinity(
    const FOGItemOwnerAffinityRecord& Affinity,
    FString& OutError)
{
    OutError.Reset();

    if (!Affinity.ItemId.IsValid() ||
        !Affinity.OwnerEntityId.IsValid() ||
        (!Affinity.MilestoneId.IsEmpty() && !Affinity.MilestoneId.IsValid()) ||
        Affinity.UpdatedWorldTick < 0)
    {
        OutError = TEXT("Item-owner affinity is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO item_owner_affinity("
        "item_entity_id, owner_entity_id, affinity_value, milestone_content_id, updated_world_tick, state_json"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6 WHERE EXISTS ("
        "SELECT 1 FROM entities item JOIN entities owner ON owner.id=?2 WHERE item.id=?1 "
        "AND item.kind='item' COLLATE NOCASE "
        "AND typeof(item.created_world_tick)='integer' AND item.created_world_tick BETWEEN 0 AND ?5 "
        "AND typeof(owner.created_world_tick)='integer' AND owner.created_world_tick BETWEEN 0 AND ?5) "
        "ON CONFLICT(item_entity_id, owner_entity_id) DO UPDATE SET "
        "affinity_value = excluded.affinity_value, milestone_content_id = excluded.milestone_content_id, "
        "updated_world_tick = excluded.updated_world_tick, state_json = excluded.state_json "
        "WHERE typeof(item_owner_affinity.affinity_value) = 'integer' "
        "AND typeof(item_owner_affinity.updated_world_tick) = 'integer' "
        "AND item_owner_affinity.updated_world_tick >= 0 "
        "AND excluded.updated_world_tick >= item_owner_affinity.updated_world_tick;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare item-owner affinity upsert"));
        return false;
    }

    const bool bStepped =
        BindItemText(Statement, 1, Affinity.ItemId.ToString()) &&
        BindItemText(Statement, 2, Affinity.OwnerEntityId.ToString()) &&
        sqlite3_bind_int64(Statement, 3, Affinity.AffinityValue) == SQLITE_OK &&
        BindOptionalItemContent(Statement, 4, Affinity.MilestoneId) &&
        sqlite3_bind_int64(Statement, 5, Affinity.UpdatedWorldTick) == SQLITE_OK &&
        BindItemText(Statement, 6, Affinity.StateJson.IsEmpty() ? TEXT("{}") : Affinity.StateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    const bool bSucceeded = bStepped && sqlite3_changes(Database) == 1;
    if (!bSucceeded)
    {
        OutError = bStepped
            ? TEXT("Item-owner affinity requires exact item, owner and retained chronology.")
            : LastError(TEXT("Upsert item-owner affinity"));
    }
    sqlite3_finalize(Statement);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::TryReadItemOwnerAffinity(
    const FOGEntityId& ItemId,
    const FOGEntityId& OwnerId,
    bool& bOutFound,
    FOGItemOwnerAffinityRecord& OutAffinity,
    FString& OutError) const
{
    bOutFound = false;
    OutAffinity = FOGItemOwnerAffinityRecord();
    OutError.Reset();

    if (!ItemId.IsValid() || !OwnerId.IsValid())
    {
        OutError = TEXT("Item-owner affinity lookup is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT a.affinity_value, a.milestone_content_id, a.updated_world_tick, a.state_json, "
        "item.created_world_tick, owner.created_world_tick, item.kind "
        "FROM item_owner_affinity a LEFT JOIN entities item ON item.id=a.item_entity_id "
        "LEFT JOIN entities owner ON owner.id=a.owner_entity_id WHERE a.item_entity_id = ? AND a.owner_entity_id = ?;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare item-owner affinity read"));
        return false;
    }

    if (!BindItemText(Statement, 1, ItemId.ToString()) ||
        !BindItemText(Statement, 2, OwnerId.ToString()))
    {
        OutError = LastError(TEXT("Bind item-owner affinity read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step = sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        const int64 Updated = sqlite3_column_int64(Statement, 2);
        const FOGContentId Milestone(ItemColumnText(Statement, 1));
        if (sqlite3_column_type(Statement, 0) != SQLITE_INTEGER ||
            !OGSQLiteExactInteger::InRange(Statement, 2, 0, MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement, 4, 0, Updated) ||
            !OGSQLiteExactInteger::InRange(Statement, 5, 0, Updated) ||
            FName(*ItemColumnText(Statement, 6)) != TEXT("item") ||
            (sqlite3_column_type(Statement, 1) != SQLITE_NULL && !Milestone.IsValid()))
        {
            OutError = TEXT("Stored item-owner affinity has invalid value, milestone or canonical chronology.");
            sqlite3_finalize(Statement);
            return false;
        }
        bOutFound = true;
        OutAffinity.ItemId = ItemId;
        OutAffinity.OwnerEntityId = OwnerId;
        OutAffinity.AffinityValue = sqlite3_column_int64(Statement, 0);
        OutAffinity.MilestoneId = Milestone;
        OutAffinity.UpdatedWorldTick = Updated;
        OutAffinity.StateJson = ItemColumnText(Statement, 3);
    }
    else if (Step != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read item-owner affinity"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertEquipmentProficiency(
    const FOGEquipmentProficiencyRecord& Proficiency,
    FString& OutError)
{
    OutError.Reset();

    if (!Proficiency.OwnerEntityId.IsValid() ||
        !Proficiency.ProficiencyId.IsValid() ||
        (!Proficiency.GradeId.IsEmpty() && !Proficiency.GradeId.IsValid()) ||
        Proficiency.ProficiencyValue < 0 || Proficiency.UpdatedWorldTick < 0)
    {
        OutError = TEXT("Equipment proficiency is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO entity_equipment_proficiency("
        "owner_entity_id, proficiency_content_id, proficiency_value, grade_content_id, updated_world_tick, state_json"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6 WHERE EXISTS( "
        "SELECT 1 FROM entities owner WHERE owner.id = ?1 "
        "AND typeof(owner.created_world_tick) = 'integer' "
        "AND owner.created_world_tick BETWEEN 0 AND ?5) "
        "ON CONFLICT(owner_entity_id, proficiency_content_id) DO UPDATE SET "
        "proficiency_value = excluded.proficiency_value, grade_content_id = excluded.grade_content_id, "
        "updated_world_tick = excluded.updated_world_tick, state_json = excluded.state_json "
        "WHERE typeof(entity_equipment_proficiency.proficiency_value) = 'integer' "
        "AND entity_equipment_proficiency.proficiency_value >= 0 "
        "AND typeof(entity_equipment_proficiency.updated_world_tick) = 'integer' "
        "AND entity_equipment_proficiency.updated_world_tick >= 0 "
        "AND excluded.updated_world_tick >= entity_equipment_proficiency.updated_world_tick;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare equipment proficiency upsert"));
        return false;
    }

    const bool bSucceeded =
        BindItemText(Statement, 1, Proficiency.OwnerEntityId.ToString()) &&
        BindItemText(Statement, 2, Proficiency.ProficiencyId.ToString()) &&
        sqlite3_bind_int64(Statement, 3, Proficiency.ProficiencyValue) == SQLITE_OK &&
        BindOptionalItemContent(Statement, 4, Proficiency.GradeId) &&
        sqlite3_bind_int64(Statement, 5, Proficiency.UpdatedWorldTick) == SQLITE_OK &&
        BindItemText(Statement, 6, Proficiency.StateJson.IsEmpty() ? TEXT("{}") : Proficiency.StateJson) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    const bool bPersisted = bSucceeded && sqlite3_changes(Database) == 1;
    if (!bPersisted)
    {
        OutError = bSucceeded ? TEXT("Equipment proficiency cannot predate its exact owner or replace newer or malformed history.")
            : LastError(TEXT("Upsert equipment proficiency"));
    }
    sqlite3_finalize(Statement);
    return bPersisted;
}

bool FOGSQLiteWorldStore::TryReadEquipmentProficiency(
    const FOGEntityId& OwnerId,
    const FOGContentId& ProficiencyId,
    bool& bOutFound,
    FOGEquipmentProficiencyRecord& OutProficiency,
    FString& OutError) const
{
    bOutFound = false;
    OutProficiency = FOGEquipmentProficiencyRecord();
    OutError.Reset();

    if (!OwnerId.IsValid() || !ProficiencyId.IsValid())
    {
        OutError = TEXT("Equipment proficiency lookup is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT p.proficiency_value, p.grade_content_id, p.updated_world_tick, p.state_json, owner.created_world_tick "
        "FROM entity_equipment_proficiency p LEFT JOIN entities owner ON owner.id=p.owner_entity_id "
        "WHERE p.owner_entity_id = ? AND p.proficiency_content_id = ?;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare equipment proficiency read"));
        return false;
    }

    if (!BindItemText(Statement, 1, OwnerId.ToString()) ||
        !BindItemText(Statement, 2, ProficiencyId.ToString()))
    {
        OutError = LastError(TEXT("Bind equipment proficiency read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step = sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        const FOGContentId Grade(ItemColumnText(Statement, 1));
        if (!OGSQLiteExactInteger::InRange(Statement, 0, 0, MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement, 2, 0, MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement, 4, 0, MAX_int64) ||
            sqlite3_column_int64(Statement, 2) < sqlite3_column_int64(Statement, 4) ||
            (sqlite3_column_type(Statement, 1) != SQLITE_NULL && !Grade.IsValid()))
        {
            OutError = TEXT("Stored equipment proficiency has invalid value, grade or canonical chronology.");
            sqlite3_finalize(Statement);
            return false;
        }
        OutProficiency.OwnerEntityId = OwnerId;
        OutProficiency.ProficiencyId = ProficiencyId;
        OutProficiency.ProficiencyValue = sqlite3_column_int64(Statement, 0);
        OutProficiency.GradeId = Grade;
        OutProficiency.UpdatedWorldTick = sqlite3_column_int64(Statement, 2);
        OutProficiency.StateJson = ItemColumnText(Statement, 3);
        bOutFound = true;
    }
    else if (Step != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read equipment proficiency"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListEquipmentProficienciesByOwner(
    const FOGEntityId& OwnerId,
    TArray<FOGEquipmentProficiencyRecord>& OutProficiencies,
    FString& OutError) const
{
    OutProficiencies.Reset();
    OutError.Reset();

    if (!OwnerId.IsValid())
    {
        OutError = TEXT("Equipment proficiency list requires a valid owner.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT p.proficiency_content_id, p.proficiency_value, p.grade_content_id, p.updated_world_tick, "
        "p.state_json, owner.created_world_tick "
        "FROM entity_equipment_proficiency p LEFT JOIN entities owner ON owner.id=p.owner_entity_id "
        "WHERE p.owner_entity_id = ? ORDER BY p.proficiency_content_id;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare equipment proficiency list"));
        return false;
    }

    if (!BindItemText(Statement, 1, OwnerId.ToString()))
    {
        OutError = LastError(TEXT("Bind equipment proficiency list"));
        sqlite3_finalize(Statement);
        return false;
    }

    for (;;)
    {
        const int32 Step = sqlite3_step(Statement);
        if (Step == SQLITE_DONE)
        {
            break;
        }
        if (Step != SQLITE_ROW)
        {
            OutError = LastError(TEXT("Read equipment proficiency list"));
            sqlite3_finalize(Statement);
            OutProficiencies.Reset();
            return false;
        }

        FOGEquipmentProficiencyRecord Row;
        Row.OwnerEntityId = OwnerId;
        Row.ProficiencyId =
            FOGContentId(ItemColumnText(Statement, 0));
        Row.ProficiencyValue =
            sqlite3_column_int64(Statement, 1);
        Row.GradeId =
            FOGContentId(ItemColumnText(Statement, 2));
        Row.UpdatedWorldTick =
            sqlite3_column_int64(Statement, 3);
        Row.StateJson =
            ItemColumnText(Statement, 4);

        if (!Row.ProficiencyId.IsValid() ||
            (sqlite3_column_type(Statement, 2) != SQLITE_NULL && !Row.GradeId.IsValid()) ||
            !OGSQLiteExactInteger::InRange(Statement, 1, 0, MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement, 3, 0, MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement, 5, 0, MAX_int64) ||
            Row.UpdatedWorldTick < sqlite3_column_int64(Statement, 5))
        {
            OutError = TEXT("Stored equipment proficiency list contains invalid values, content IDs or chronology.");
            sqlite3_finalize(Statement);
            OutProficiencies.Reset();
            return false;
        }

        OutProficiencies.Add(MoveTemp(Row));
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertManifestationPresentationState(
    const FOGManifestationPresentationStateRecord& State,
    FString& OutError)
{
    OutError.Reset();

    if (!State.ManifestationId.IsValid() ||
        (!State.SelectedSkinId.IsEmpty() && !State.SelectedSkinId.IsValid()) ||
        State.UpdatedWorldTick < 0)
    {
        OutError = TEXT("Manifestation presentation state is invalid.");
        return false;
    }

    // Wardrobe commands and authored interactions commit to this same
    // body row. Observe its current Version inside the writer transaction.
    if (!BeginTransaction(OutError)) return false;
    bool Committed=false;
    ON_SCOPE_EXIT { if (!Committed) { FString Ignored; RollbackTransaction(Ignored); } };
    FOGCharacterManifestationRecord Copy; bool Found=false;
    if (!TryReadCharacterManifestation(State.ManifestationId,Found,Copy,OutError)) return false;
    if (!Found || Copy.ManifestationId!=State.ManifestationId)
    { OutError=TEXT("Presentation requires the actual canonical Manifestation body."); return false; }
    if (!FOGCharacterProgressionService::ValidateCurrentVersionAt(*this,Copy,State.UpdatedWorldTick,OutError))
        return false;

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO manifestation_presentation_state("
        "manifestation_entity_id, selected_skin_content_id, outfit_state_json, presentation_variant_state_json, updated_world_tick"
        ") SELECT ?1, ?2, ?3, ?4, ?5 FROM character_manifestations m "
        "JOIN entities e ON e.id = m.manifestation_entity_id "
        "WHERE m.manifestation_entity_id = ?1 AND lower(m.lifecycle_state) IN ('active', 'grand') "
        "AND e.kind = 'character_manifestation' AND typeof(e.created_world_tick) = 'integer' "
        "AND e.created_world_tick BETWEEN 0 AND ?5 "
        "AND typeof(m.acquisition_world_tick) = 'integer' AND m.acquisition_world_tick BETWEEN 0 AND ?5 "
        "ON CONFLICT(manifestation_entity_id) DO UPDATE SET "
        "selected_skin_content_id = excluded.selected_skin_content_id, "
        "outfit_state_json = excluded.outfit_state_json, "
        "presentation_variant_state_json = excluded.presentation_variant_state_json, "
        "updated_world_tick = excluded.updated_world_tick "
        "WHERE typeof(manifestation_presentation_state.updated_world_tick) = 'integer' "
        "AND manifestation_presentation_state.updated_world_tick BETWEEN 0 AND excluded.updated_world_tick;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare Manifestation presentation upsert"));
        return false;
    }

    const bool bSucceeded =
        BindItemText(Statement, 1, State.ManifestationId.ToString()) &&
        BindOptionalItemContent(Statement, 2, State.SelectedSkinId) &&
        BindItemText(Statement, 3, State.OutfitStateJson.IsEmpty() ? TEXT("{}") : State.OutfitStateJson) &&
        BindItemText(Statement, 4, State.PresentationVariantStateJson.IsEmpty() ? TEXT("{}") : State.PresentationVariantStateJson) &&
        sqlite3_bind_int64(Statement, 5, State.UpdatedWorldTick) == SQLITE_OK &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError = LastError(TEXT("Upsert Manifestation presentation"));
    }
    const bool bPersisted = bSucceeded && sqlite3_changes(Database) == 1;
    if (bSucceeded && !bPersisted)
        OutError = TEXT("Manifestation presentation requires a live acquired copy and cannot overwrite newer or invalid canonical history.");
    sqlite3_finalize(Statement);
    if (!bPersisted || !CommitTransaction(OutError)) return false;
    Committed=true;
    return true;
}

bool FOGSQLiteWorldStore::TryReadManifestationPresentationState(
    const FOGEntityId& ManifestationId,
    bool& bOutFound,
    FOGManifestationPresentationStateRecord& OutState,
    FString& OutError) const
{
    bOutFound = false;
    OutState = FOGManifestationPresentationStateRecord();
    OutError.Reset();

    if (!ManifestationId.IsValid())
    {
        OutError = TEXT("Manifestation presentation lookup requires a valid ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT selected_skin_content_id, outfit_state_json, presentation_variant_state_json, updated_world_tick "
        "FROM manifestation_presentation_state WHERE manifestation_entity_id = ?;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare Manifestation presentation read"));
        return false;
    }

    if (!BindItemText(Statement, 1, ManifestationId.ToString()))
    {
        OutError = LastError(TEXT("Bind Manifestation presentation read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step = sqlite3_step(Statement);
    if (Step == SQLITE_ROW)
    {
        if (!OGSQLiteExactInteger::InRange(Statement, 3, 0, MAX_int64))
        {
            OutError = TEXT("Stored Manifestation presentation has an invalid canonical tick.");
            sqlite3_finalize(Statement);
            return false;
        }
        bOutFound = true;
        OutState.ManifestationId = ManifestationId;
        OutState.SelectedSkinId = FOGContentId(ItemColumnText(Statement, 0));
        OutState.OutfitStateJson = ItemColumnText(Statement, 1);
        OutState.PresentationVariantStateJson = ItemColumnText(Statement, 2);
        OutState.UpdatedWorldTick = sqlite3_column_int64(Statement, 3);
    }
    else if (Step != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read Manifestation presentation"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertOwnedPresentationUnlock(
    const FOGOwnedPresentationUnlockRecord& Unlock,
    FString& OutError)
{
    OutError.Reset();

    if (!Unlock.OwnerEntityId.IsValid() ||
        !Unlock.PresentationId.IsValid() ||
        Unlock.AcquiredWorldTick < 0 ||
        Unlock.State.IsNone())
    {
        OutError = TEXT("Owned presentation unlock is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO owned_presentation_unlocks(owner_entity_id, presentation_content_id, acquired_world_tick, state) "
        "VALUES(?, ?, ?, ?) "
        "ON CONFLICT(owner_entity_id, presentation_content_id) DO UPDATE SET "
        "acquired_world_tick = MIN(owned_presentation_unlocks.acquired_world_tick, excluded.acquired_world_tick), "
        "state = excluded.state;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare presentation unlock upsert"));
        return false;
    }

    const bool bSucceeded =
        BindItemText(Statement, 1, Unlock.OwnerEntityId.ToString()) &&
        BindItemText(Statement, 2, Unlock.PresentationId.ToString()) &&
        sqlite3_bind_int64(Statement, 3, Unlock.AcquiredWorldTick) == SQLITE_OK &&
        BindItemText(Statement, 4, Unlock.State.ToString()) &&
        sqlite3_step(Statement) == SQLITE_DONE;

    if (!bSucceeded)
    {
        OutError = LastError(TEXT("Upsert presentation unlock"));
    }
    sqlite3_finalize(Statement);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::ListOwnedPresentationUnlocks(
    const FOGEntityId& OwnerId,
    TArray<FOGOwnedPresentationUnlockRecord>& OutUnlocks,
    FString& OutError) const
{
    OutUnlocks.Reset();
    OutError.Reset();

    if (!OwnerId.IsValid())
    {
        OutError = TEXT("Presentation unlock list requires a valid owner.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT presentation_content_id, acquired_world_tick, state "
        "FROM owned_presentation_unlocks WHERE owner_entity_id = ? "
        "ORDER BY acquired_world_tick, presentation_content_id;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare presentation unlock list"));
        return false;
    }

    if (!BindItemText(Statement, 1, OwnerId.ToString()))
    {
        OutError = LastError(TEXT("Bind presentation unlock list"));
        sqlite3_finalize(Statement);
        return false;
    }

    for (;;)
    {
        const int32 Step = sqlite3_step(Statement);
        if (Step == SQLITE_DONE)
        {
            break;
        }
        if (Step != SQLITE_ROW)
        {
            OutError = LastError(TEXT("Read presentation unlock list"));
            sqlite3_finalize(Statement);
            OutUnlocks.Reset();
            return false;
        }

        FOGOwnedPresentationUnlockRecord Unlock;
        Unlock.OwnerEntityId = OwnerId;
        Unlock.PresentationId = FOGContentId(ItemColumnText(Statement, 0));
        Unlock.AcquiredWorldTick = sqlite3_column_int64(Statement, 1);
        Unlock.State = FName(*ItemColumnText(Statement, 2));

        if (!Unlock.PresentationId.IsValid() || Unlock.State.IsNone())
        {
            OutError = TEXT("Stored presentation unlock is invalid.");
            sqlite3_finalize(Statement);
            OutUnlocks.Reset();
            return false;
        }
        OutUnlocks.Add(MoveTemp(Unlock));
    }

    sqlite3_finalize(Statement);
    return true;
}
