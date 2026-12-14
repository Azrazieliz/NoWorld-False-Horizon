#include "Persistence/OGSQLiteWorldStore.h"
#include "sqlite/sqlite3.h"

namespace OGStrategicDiscovery
{
// This is deliberately not a timer registry. It contains only disposable
// invalidations and read-again hints; gameplay, the Director, issuance and
// canonical due records continue to own the actual operation and deadline.
constexpr const TCHAR* Kinds[]={
    TEXT("military_operation"),TEXT("logistics_shipment"),TEXT("production_facility"),TEXT("dispatch"),
    TEXT("individual_autonomy"),TEXT("individual_transition"),TEXT("knowledge_runtime"),TEXT("knowledge_belief"),
    TEXT("knowledge_transmission"),TEXT("exploration_operation"),TEXT("ecology_recovery"),TEXT("ruler_gacha_clock"),
    TEXT("project"),TEXT("territory_claim"),TEXT("war_order"),TEXT("domain_core_runtime"),TEXT("provider_supply")
};
bool Tracked(FName Kind)
{
    for (const TCHAR* Name:Kinds) if (Kind==Name) return true;
    // Civilization may have been attached to a pre-existing typed entity.
    // Its table, not the generic entity kind, owns the enrollment set.
    return Kind==TEXT("civilization_state");
}
bool Bind(sqlite3_stmt* Statement,int32 Column,const FString& Text)
{
    FTCHARToUTF8 Bytes(*Text);
    return sqlite3_bind_text(Statement,Column,Bytes.Get(),Bytes.Length(),SQLITE_TRANSIENT)==SQLITE_OK;
}
FString ColumnText(sqlite3_stmt* Statement,int32 Column)
{
    const auto* Bytes=sqlite3_column_text(Statement,Column);
    return Bytes ? FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes))) : FString();
}

bool HoldsReady(sqlite3* Database,const FOGCanonicalReadStamp& Stamp)
{
    sqlite3_stmt* Epoch=nullptr;
    if (sqlite3_prepare_v2(Database,
        "SELECT stamp FROM temp.nw_wake_epoch WHERE singleton=1 AND holds_ready=1 AND invalidation IN (0,1);",
        -1,&Epoch,nullptr)!=SQLITE_OK) return false;
    const FString Prefix=LexToString(Stamp.DatabaseEpoch)+TEXT(":")+LexToString(Stamp.DataVersion)+TEXT(":");
    const bool Ready=sqlite3_step(Epoch)==SQLITE_ROW &&
        ColumnText(Epoch,0).StartsWith(Prefix,ESearchCase::CaseSensitive);
    sqlite3_finalize(Epoch);
    return Ready;
}
constexpr const TCHAR* Dirty=
    TEXT("INSERT INTO nw_wake(kind,subject,dirty,wake,local_time) VALUES(NEW.kind,NEW.id,1,-1,0) ")
    TEXT("ON CONFLICT(kind,subject) DO UPDATE SET dirty=1 WHERE dirty=0;");
struct FTypedSubject
{
    const TCHAR* Table;
    const TCHAR* Key;
    const TCHAR* Kind;
    bool bEntityScoped;
};
constexpr FTypedSubject Subjects[]={
    {TEXT("dispatches"),TEXT("dispatch_entity_id"),TEXT("dispatch"),true},
    {TEXT("projects"),TEXT("project_entity_id"),TEXT("project"),true},
    {TEXT("territory_claims"),TEXT("claim_entity_id"),TEXT("territory_claim"),true},
    {TEXT("war_orders"),TEXT("order_entity_id"),TEXT("war_order"),true},
    {TEXT("civilization_state"),TEXT("civilization_entity_id"),TEXT("civilization_state"),false}
};
struct FDomainDependency
{
    const TCHAR* Table;
    const TCHAR* Key;
    const TCHAR* Reference;
};
constexpr FDomainDependency DomainDependencies[]={
    {TEXT("domain_cores"),TEXT("core_entity_id"),TEXT("core_ref")},
    {TEXT("territories"),TEXT("territory_entity_id"),TEXT("territory_ref")},
    {TEXT("territory_domain_state"),TEXT("territory_entity_id"),TEXT("territory_ref")}
};
constexpr const TCHAR* Reproject=TEXT("UPDATE nw_wake_epoch SET invalidation=1 WHERE invalidation=0;");
constexpr const TCHAR* Rebuild=TEXT("UPDATE nw_wake_epoch SET invalidation=2 WHERE invalidation<2;");
struct FHook
{
    const TCHAR* Name;
    const TCHAR* On;
    const TCHAR* Condition;
    const TCHAR* Body;
};
// The first hook is the installation marker: removed first, created last.
// All names and SQL fragments are constants; no authored input enters DDL.
constexpr FHook Hooks[]={
    {TEXT("entity_insert"),TEXT("INSERT ON main.entities"),nullptr,Dirty},
    {TEXT("entity_update"),TEXT("UPDATE ON main.entities"),nullptr,Dirty},
    {TEXT("entity_remove"),TEXT("DELETE ON main.entities"),TEXT(""),
        TEXT("DELETE FROM nw_wake WHERE kind=OLD.kind AND subject=OLD.id; ")
        TEXT("DELETE FROM nw_work_hold WHERE project=OLD.id AND OLD.kind COLLATE NOCASE='project'; ")
        TEXT("DELETE FROM nw_force_hold WHERE operation=OLD.id AND OLD.kind COLLATE NOCASE='military_operation'; ")
        TEXT("UPDATE nw_wake_epoch SET invalidation=1 WHERE invalidation=0 AND OLD.kind COLLATE NOCASE='location_reality_binding';")},
    {TEXT("identity_change"),TEXT("UPDATE OF id,kind,created_world_tick ON main.entities"),
        TEXT("OLD.id IS NOT NEW.id OR OLD.kind IS NOT NEW.kind OR OLD.created_world_tick IS NOT NEW.created_world_tick"),Rebuild},
    // War orders additionally verify that any joined front still belongs to
    // the same War. A transfer/rekey must not leave a stale terminal join.
    {TEXT("front_rebound"),TEXT("UPDATE OF front_entity_id,war_entity_id ON main.war_fronts"),
        TEXT("OLD.front_entity_id IS NOT NEW.front_entity_id OR OLD.war_entity_id IS NOT NEW.war_entity_id"),Rebuild},
    {TEXT("front_removed"),TEXT("DELETE ON main.war_fronts"),TEXT(""),Rebuild},
    {TEXT("binding_insert"),TEXT("INSERT ON main.entities"),TEXT("NEW.kind COLLATE NOCASE='location_reality_binding'"),Reproject},
    {TEXT("binding_update"),TEXT("UPDATE OF state_json ON main.entities"),
        TEXT("NEW.kind COLLATE NOCASE='location_reality_binding' AND OLD.state_json IS NOT NEW.state_json"),Reproject},
    {TEXT("mapping_insert"),TEXT("INSERT ON main.time_domain_mapping_history"),TEXT(""),Reproject},
    {TEXT("mapping_update"),TEXT("UPDATE ON main.time_domain_mapping_history"),TEXT(""),Reproject},
    {TEXT("mapping_delete"),TEXT("DELETE ON main.time_domain_mapping_history"),TEXT(""),Reproject},
    {TEXT("parent_change"),TEXT("UPDATE OF parent_location_entity_id ON main.locations"),
        TEXT("OLD.parent_location_entity_id IS NOT NEW.parent_location_entity_id"),Reproject},
    {TEXT("location_insert"),TEXT("INSERT ON main.locations"),TEXT(""),Reproject},
    {TEXT("location_delete"),TEXT("DELETE ON main.locations"),TEXT(""),Reproject},
    {TEXT("reality_insert"),TEXT("INSERT ON main.reality_nodes"),TEXT(""),Reproject},
    {TEXT("reality_change"),TEXT("UPDATE OF time_domain_entity_id ON main.reality_nodes"),
        TEXT("OLD.time_domain_entity_id IS NOT NEW.time_domain_entity_id"),Reproject},
    {TEXT("reality_delete"),TEXT("DELETE ON main.reality_nodes"),TEXT(""),Reproject}
};
FString Installation()
{
    FString Sql=
        TEXT("CREATE TEMP TABLE nw_wake(kind TEXT COLLATE NOCASE NOT NULL,subject TEXT NOT NULL,dirty INTEGER NOT NULL,")
        TEXT("wake INTEGER NOT NULL,local_time INTEGER NOT NULL,core_ref TEXT,territory_ref TEXT,PRIMARY KEY(kind,subject)) WITHOUT ROWID;")
        TEXT("CREATE INDEX temp.nw_ready ON nw_wake(kind,subject) WHERE dirty=1;")
        TEXT("CREATE INDEX temp.nw_observation ON nw_wake(wake) WHERE dirty=0 AND wake>=0;")
        TEXT("CREATE INDEX temp.nw_local ON nw_wake(kind,subject) WHERE dirty=0 AND local_time=1;")
        TEXT("CREATE INDEX temp.nw_by_core ON nw_wake(core_ref) WHERE dirty=0 AND core_ref IS NOT NULL;")
        TEXT("CREATE INDEX temp.nw_by_territory ON nw_wake(territory_ref) WHERE dirty=0 AND territory_ref IS NOT NULL;")
        TEXT("CREATE TEMP TABLE nw_work_hold(project TEXT NOT NULL,item TEXT NOT NULL,PRIMARY KEY(project,item)) WITHOUT ROWID;")
        TEXT("CREATE INDEX temp.nw_work_by_item ON nw_work_hold(item,project);")
        TEXT("CREATE TEMP TABLE nw_force_hold(operation TEXT NOT NULL,kind INTEGER NOT NULL,scope_id TEXT NOT NULL,")
        TEXT("PRIMARY KEY(operation,kind,scope_id)) WITHOUT ROWID;")
        TEXT("CREATE INDEX temp.nw_force_by_scope ON nw_force_hold(kind,scope_id,operation);")
        TEXT("CREATE TEMP TABLE nw_wake_epoch(singleton INTEGER PRIMARY KEY CHECK(singleton=1),stamp TEXT NOT NULL,")
        TEXT("invalidation INTEGER NOT NULL,observed INTEGER NOT NULL,holds_ready INTEGER NOT NULL);")
        TEXT("INSERT INTO temp.nw_wake_epoch VALUES(1,'',2,-1,0);");
    // The typed tables can change independently of the entity's JSON.
    for (const auto& Subject:Subjects)
    {
        FString Filter;
        if (Subject.bEntityScoped)
            Filter=FString::Printf(TEXT("WHEN EXISTS(SELECT 1 FROM main.entities WHERE id=NEW.%s AND kind COLLATE NOCASE='%s')"),
                Subject.Key,Subject.Kind);
        for (const TCHAR* Verb:{TEXT("INSERT"),TEXT("UPDATE")})
            Sql+=FString::Printf(TEXT("CREATE TEMP TRIGGER nw_typed_%s_%s AFTER %s ON main.%s %s BEGIN ")
                TEXT("INSERT INTO nw_wake(kind,subject,dirty,wake,local_time) VALUES('%s',NEW.%s,1,-1,0) ")
                TEXT("ON CONFLICT(kind,subject) DO UPDATE SET dirty=1 WHERE dirty=0; END;"),
                Subject.Table,Verb,Verb,Subject.Table,*Filter,Subject.Kind,Subject.Key);
        Sql+=FString::Printf(TEXT("CREATE TEMP TRIGGER nw_typed_%s_rekey AFTER UPDATE OF %s ON main.%s ")
            TEXT("WHEN OLD.%s IS NOT NEW.%s BEGIN %s END;"),Subject.Table,Subject.Key,Subject.Table,Subject.Key,Subject.Key,Rebuild);
        Sql+=FString::Printf(TEXT("CREATE TEMP TRIGGER nw_typed_%s_remove AFTER DELETE ON main.%s BEGIN %s END;"),
            Subject.Table,Subject.Table,Rebuild);
    }
    // A Core can change controller or move, and a Territory can lose one
    // heart and acquire another while older Cores survive in its history.
    // Follow every actual dependency, not just the current active heart.
    for (const auto& Dependency:DomainDependencies)
    {
        const auto Invalidate=[&](const TCHAR* Row)
        {
            return FString::Printf(TEXT("UPDATE nw_wake SET dirty=1 WHERE dirty=0 AND %s IS NOT NULL AND %s=%s.%s;"),
                Dependency.Reference,Dependency.Reference,Row,Dependency.Key);
        };
        const FString Prior=Invalidate(TEXT("OLD")),Current=Invalidate(TEXT("NEW"));
        Sql+=FString::Printf(TEXT("CREATE TEMP TRIGGER nw_domain_%s_insert AFTER INSERT ON main.%s BEGIN %s END;"),
            Dependency.Table,Dependency.Table,*Current);
        Sql+=FString::Printf(TEXT("CREATE TEMP TRIGGER nw_domain_%s_update AFTER UPDATE ON main.%s BEGIN %s %s END;"),
            Dependency.Table,Dependency.Table,*Prior,*Current);
        Sql+=FString::Printf(TEXT("CREATE TEMP TRIGGER nw_domain_%s_remove AFTER DELETE ON main.%s BEGIN %s END;"),
            Dependency.Table,Dependency.Table,*Prior);
    }
    FString Condition=TEXT("NEW.kind COLLATE NOCASE IN (");
    for (int32 I=0;I<static_cast<int32>(UE_ARRAY_COUNT(Kinds));++I)
    {
        if (I!=0) Condition+=TEXT(",");
        Condition+=FString::Printf(TEXT("'%s'"),Kinds[I]);
    }
    Condition+=TEXT(")");
    for (int32 I=UE_ARRAY_COUNT(Hooks)-1;I>=0;--I)
    {
        const auto& Hook=Hooks[I];
        const TCHAR* When=Hook.Condition ? Hook.Condition : *Condition;
        Sql+=FString::Printf(TEXT("CREATE TEMP TRIGGER nw_wake_%s AFTER %s %s%s BEGIN %s END;"),
            Hook.Name,Hook.On,*When?TEXT("WHEN "):TEXT(""),When,Hook.Body);
    }
    return Sql;
}
}

bool FOGSQLiteWorldStore::RetireStrategicDiscovery(FString& Error) const
{
    if (!Database || !bCanonicalWritableConnection || bReadOnlyImage)
    { Error=TEXT("Lifecycle discovery cleanup requires the admitted writable connection."); return false; }
    FString Sql;
    for (const auto& Hook:OGStrategicDiscovery::Hooks)
        Sql+=FString::Printf(TEXT("DROP TRIGGER IF EXISTS temp.nw_wake_%s;"),Hook.Name);
    for (const auto& Subject:OGStrategicDiscovery::Subjects)
        for (const TCHAR* Suffix:{TEXT("INSERT"),TEXT("UPDATE"),TEXT("rekey"),TEXT("remove")})
            Sql+=FString::Printf(TEXT("DROP TRIGGER IF EXISTS temp.nw_typed_%s_%s;"),Subject.Table,Suffix);
    for (const auto& Dependency:OGStrategicDiscovery::DomainDependencies)
        for (const TCHAR* Suffix:{TEXT("insert"),TEXT("update"),TEXT("remove")})
            Sql+=FString::Printf(TEXT("DROP TRIGGER IF EXISTS temp.nw_domain_%s_%s;"),Dependency.Table,Suffix);
    Sql+=TEXT("DROP TABLE IF EXISTS temp.nw_wake; DROP TABLE IF EXISTS temp.nw_work_hold; ")
         TEXT("DROP TABLE IF EXISTS temp.nw_force_hold; DROP TABLE IF EXISTS temp.nw_wake_epoch;");
    return ExecuteSql(Sql,Error);
}

bool FOGSQLiteWorldStore::PrepareStrategicDiscovery(int64 At,int64 DefinitionRevision,bool bCompletePass,bool& bIncremental,FString& Error)
{
    bIncremental=false; Error.Reset();
    FOGCanonicalReadStamp Stamp;
    if (At<0 || !bCanonicalWritableConnection || bReadOnlyImage || !TryGetActiveTransactionReadStamp(Stamp))
    { Error=TEXT("Lifecycle indexing requires the active, writable, canonical gameplay transaction."); return false; }
    // DDL and all observations are in this transaction and its ordinary
    // savepoints. Do not keep a C++ 'installed' flag across a failed commit.
    sqlite3_stmt* Probe=nullptr;
    if (sqlite3_prepare_v2(Database,"SELECT 1 FROM sqlite_temp_master WHERE type='trigger' AND name='nw_wake_entity_insert';",
        -1,&Probe,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare strategic discovery admission")); return false; }
    const int32 Present=sqlite3_step(Probe);
    sqlite3_finalize(Probe);
    if (Present==SQLITE_DONE)
    {
        if (!RetireStrategicDiscovery(Error) || !ExecuteSql(OGStrategicDiscovery::Installation(),Error)) return false;
    }
    else if (Present!=SQLITE_ROW) { Error=LastError(TEXT("Read strategic discovery admission")); return false; }

    // A replacement, an external connection or a newly published content
    // graph cannot have fired this connection's hooks. Rebuild also on an
    // earlier observation, before treating a later recipe/receipt as visible.
    const FString Current=LexToString(Stamp.DatabaseEpoch)+TEXT(":")+LexToString(Stamp.DataVersion)+TEXT(":")+LexToString(DefinitionRevision);
    sqlite3_stmt* Epoch=nullptr;
    if (sqlite3_prepare_v2(Database,"SELECT stamp,invalidation,observed FROM temp.nw_wake_epoch WHERE singleton=1;",-1,&Epoch,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare strategic discovery epoch")); return false; }
    if (sqlite3_step(Epoch)!=SQLITE_ROW || sqlite3_column_type(Epoch,1)!=SQLITE_INTEGER || sqlite3_column_type(Epoch,2)!=SQLITE_INTEGER)
    { sqlite3_finalize(Epoch); Error=TEXT("Strategic discovery has lost its connection epoch."); return false; }
    const bool Same=Current==OGStrategicDiscovery::ColumnText(Epoch,0);
    const int32 Invalidation=sqlite3_column_int(Epoch,1);
    const int64 Observed=sqlite3_column_int64(Epoch,2);
    sqlite3_finalize(Epoch);
    if (!Same || Observed>At || (Invalidation!=0 && Invalidation!=1))
    {
        // The second military/shipment/gacha pass cannot certify that the
        // remaining kinds have been revisited. Leave full invalidation armed.
        if (!bCompletePass) return true;
        if (!ExecuteSql(TEXT("DELETE FROM temp.nw_wake; DELETE FROM temp.nw_work_hold; DELETE FROM temp.nw_force_hold;"),Error)) return false;
        sqlite3_stmt* Reset=nullptr;
        if (sqlite3_prepare_v2(Database,"UPDATE temp.nw_wake_epoch SET stamp=?1,invalidation=0,observed=?2,holds_ready=0 WHERE singleton=1;",-1,&Reset,nullptr)!=SQLITE_OK)
        { Error=LastError(TEXT("Prepare strategic epoch reset")); return false; }
        const bool Recorded=OGStrategicDiscovery::Bind(Reset,1,Current) && sqlite3_bind_int64(Reset,2,At)==SQLITE_OK &&
            sqlite3_step(Reset)==SQLITE_DONE && sqlite3_changes(Database)==1;
        sqlite3_finalize(Reset);
        if (!Recorded) { Error=LastError(TEXT("Record strategic discovery epoch")); return false; }
        return true;
    }
    if (Invalidation==1 && !ExecuteSql(
        TEXT("UPDATE temp.nw_wake INDEXED BY nw_local SET dirty=1 WHERE dirty=0 AND local_time=1;")
        TEXT("UPDATE temp.nw_wake_epoch SET invalidation=0 WHERE singleton=1;"),Error)) return false;
    if (At!=Observed)
    {
        sqlite3_stmt* Advance=nullptr;
        if (sqlite3_prepare_v2(Database,"UPDATE temp.nw_wake_epoch SET observed=?1 WHERE singleton=1;",-1,&Advance,nullptr)!=SQLITE_OK)
        { Error=LastError(TEXT("Prepare lifecycle observation chronology")); return false; }
        const bool Written=sqlite3_bind_int64(Advance,1,At)==SQLITE_OK && sqlite3_step(Advance)==SQLITE_DONE && sqlite3_changes(Database)==1;
        sqlite3_finalize(Advance);
        if (!Written) { Error=LastError(TEXT("Record lifecycle observation chronology")); return false; }
    }
    sqlite3_stmt* Due=nullptr;
    if (sqlite3_prepare_v2(Database,"UPDATE temp.nw_wake INDEXED BY nw_observation SET dirty=1 WHERE dirty=0 AND wake>=0 AND wake<=?1;",-1,&Due,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare strategic observation frontier")); return false; }
    const bool Promoted=sqlite3_bind_int64(Due,1,At)==SQLITE_OK && sqlite3_step(Due)==SQLITE_DONE;
    sqlite3_finalize(Due);
    if (!Promoted) { Error=LastError(TEXT("Advance strategic observation frontier")); return false; }
    bIncremental=true;
    return true;
}

bool FOGSQLiteWorldStore::ListStrategicChangesPage(FName Kind,const FOGEntityId& After,int32 Limit,
    TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
{
    Out.Reset(); Next={}; Error.Reset();
    if (!Database || !bCanonicalWritableConnection || !bTransactionActive || sqlite3_get_autocommit(Database) || Limit<=0 || Kind.IsNone())
    { Error=TEXT("Lifecycle discovery lost the canonical write scope or its positive discovery budget."); return false; }
    // New kinds are correct by default even if their optimization is not yet installed.
    if (!OGStrategicDiscovery::Tracked(Kind)) return ListEntityIdsByKindPage(Kind,After,Limit,Out,Next,Error);
    sqlite3_stmt* Query=nullptr;
    if (sqlite3_prepare_v2(Database,"SELECT subject FROM temp.nw_wake INDEXED BY nw_ready WHERE dirty=1 AND kind=?1 AND subject>?2 ORDER BY subject LIMIT ?3;",
        -1,&Query,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare strategic invalidation page")); return false; }
    const auto Fail=[&](){ Error=LastError(TEXT("Read strategic invalidation page")); sqlite3_finalize(Query); Out.Reset(); return false; };
    if (!OGStrategicDiscovery::Bind(Query,1,Kind.ToString()) || !OGStrategicDiscovery::Bind(Query,2,After.IsValid()?After.ToString():FString()) ||
        sqlite3_bind_int(Query,3,Limit)!=SQLITE_OK) return Fail();
    for (;;)
    {
        const int32 Step=sqlite3_step(Query);
        if (Step==SQLITE_DONE) break;
        if (Step!=SQLITE_ROW) return Fail();
        const FString Key=OGStrategicDiscovery::ColumnText(Query,0);
        FGuid Guid;
        if (!FGuid::ParseExact(Key,EGuidFormats::DigitsWithHyphensLower,Guid) || !Guid.IsValid() || FOGEntityId(Guid).ToString()!=Key)
        { sqlite3_finalize(Query); Error=TEXT("Lifecycle invalidation contains a noncanonical identity."); Out.Reset(); return false; }
        Out.Emplace(Guid);
    }
    sqlite3_finalize(Query);
    if (Out.Num()==Limit) Next=Out.Last();
    return true;
}

bool FOGSQLiteWorldStore::ObserveStrategicWake(FName Kind,const FOGEntityId& Subject,int64 Wake,bool bLocal,FString& Error,
    const FOGEntityId& CoreId,const FOGEntityId& TerritoryId)
{
    if (!Database || !bCanonicalWritableConnection || !bTransactionActive || sqlite3_get_autocommit(Database) ||
        !Subject.IsValid() || Kind.IsNone() || Wake<INDEX_NONE)
    { Error=TEXT("Lifecycle read acknowledgement lost its subject or transaction."); return false; }
    if (!OGStrategicDiscovery::Tracked(Kind)) return true;
    if (CoreId.IsValid()!=TerritoryId.IsValid() || (CoreId.IsValid() && Kind!=TEXT("domain_core_runtime")))
    { Error=TEXT("A Core observation requires its exact Territory and lifecycle."); return false; }
    const bool Retain=Wake>=0 || bLocal || CoreId.IsValid();
    const char* Sql=Retain
        ? "INSERT INTO temp.nw_wake(kind,subject,dirty,wake,local_time,core_ref,territory_ref) VALUES(?1,?2,0,?3,?4,?5,?6) "
          "ON CONFLICT(kind,subject) DO UPDATE SET dirty=0,wake=excluded.wake,local_time=excluded.local_time,"
          "core_ref=excluded.core_ref,territory_ref=excluded.territory_ref;"
        : "DELETE FROM temp.nw_wake WHERE kind=?1 AND subject=?2;";
    sqlite3_stmt* Statement=nullptr;
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare lifecycle read acknowledgement")); return false; }
    const bool Written=OGStrategicDiscovery::Bind(Statement,1,Kind.ToString()) && OGStrategicDiscovery::Bind(Statement,2,Subject.ToString()) &&
        (!Retain || (sqlite3_bind_int64(Statement,3,Wake)==SQLITE_OK && sqlite3_bind_int(Statement,4,bLocal?1:0)==SQLITE_OK)) &&
        (!CoreId.IsValid() || (OGStrategicDiscovery::Bind(Statement,5,CoreId.ToString()) &&
            OGStrategicDiscovery::Bind(Statement,6,TerritoryId.ToString()))) &&
        sqlite3_step(Statement)==SQLITE_DONE;
    sqlite3_finalize(Statement);
    if (!Written) { Error=LastError(TEXT("Record lifecycle read acknowledgement")); return false; }
    return true;
}

bool FOGSQLiteWorldStore::ObserveProjectRetentions(const FOGEntityId& Project,const TArray<FOGEntityId>& Items,
    bool bUnclassified,FString& Error)
{
    if (!Database || !bCanonicalWritableConnection || !bTransactionActive || sqlite3_get_autocommit(Database) || !Project.IsValid())
    { Error=TEXT("Project retention observation requires its canonical write scope."); return false; }
    sqlite3_stmt* Statement=nullptr;
    const FString Subject=Project.ToString();
    if (sqlite3_prepare_v2(Database,"DELETE FROM temp.nw_work_hold WHERE project=?1;",-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare Project retention replacement")); return false; }
    const bool Cleared=OGStrategicDiscovery::Bind(Statement,1,Subject) && sqlite3_step(Statement)==SQLITE_DONE;
    sqlite3_finalize(Statement);
    if (!Cleared) { Error=LastError(TEXT("Replace Project retentions")); return false; }
    const int32 Count=bUnclassified?1:Items.Num();
    if (!Count) return true;
    if (sqlite3_prepare_v2(Database,
        "INSERT INTO temp.nw_work_hold(project,item) VALUES(?1,?2) ON CONFLICT(project,item) DO NOTHING;",
        -1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare Project retention observation")); return false; }
    bool Ok=OGStrategicDiscovery::Bind(Statement,1,Subject);
    for (int32 Index=0;Ok && Index<Count;++Index)
    {
        // Empty is a conservative wildcard, never an actual item ID.
        const FString Item=bUnclassified?FString():Items[Index].ToString();
        Ok=(bUnclassified || Items[Index].IsValid()) && OGStrategicDiscovery::Bind(Statement,2,Item) &&
            sqlite3_step(Statement)==SQLITE_DONE && sqlite3_reset(Statement)==SQLITE_OK;
    }
    sqlite3_finalize(Statement);
    if (!Ok) { Error=LastError(TEXT("Observe Project retentions")); return false; }
    return true;
}

bool FOGSQLiteWorldStore::CompleteProjectRetentionPass(FString& Error)
{
    if (!Database || !bCanonicalWritableConnection || !bTransactionActive || sqlite3_get_autocommit(Database))
    { Error=TEXT("Project retention pass lost its gameplay transaction."); return false; }
    return ExecuteSql(TEXT("UPDATE temp.nw_wake_epoch SET holds_ready=1 WHERE singleton=1;"),Error);
}

bool FOGSQLiteWorldStore::ListWorkReservationCandidates(const FOGEntityId& Item,TArray<FOGEntityId>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    const auto Full=[&](){return ListEntityIdsByKind(TEXT("project"),Out,Error);};
    FOGCanonicalReadStamp Before;
    if (!Item.IsValid() || !Database || !bCanonicalWritableConnection || bReadOnlyImage ||
        !(bTransactionActive?TryGetActiveTransactionReadStamp(Before):TryGetCanonicalReadStamp(Before))) return Full();
    // Not all stores have attached strategy yet. Never assume an absent,
    // partly populated or externally invalidated TEMP index is an empty one.
    if (!OGStrategicDiscovery::HoldsReady(Database,Before)) return Full();
    // A Project may reserve another item inside the current savepoint, before
    // the next strategic boundary. Every such dirty row joins the current set
    // regardless of the previous projection. All candidates use typed re-read.
    sqlite3_stmt* Statement=nullptr;
    if (sqlite3_prepare_v2(Database,
        "SELECT project FROM temp.nw_work_hold WHERE item=?1 "
        "UNION SELECT project FROM temp.nw_work_hold WHERE item='' "
        "UNION SELECT subject FROM temp.nw_wake INDEXED BY nw_ready WHERE kind='project' AND dirty=1 ORDER BY 1;",
        -1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare Project reservation candidates")); return false; }
    bool Ok=OGStrategicDiscovery::Bind(Statement,1,Item.ToString()),Legacy=false;
    while (Ok)
    {
        const int32 Step=sqlite3_step(Statement);
        if (Step==SQLITE_DONE) break;
        if (Step!=SQLITE_ROW) { Ok=false; break; }
        FGuid Guid;
        const FString Raw=OGStrategicDiscovery::ColumnText(Statement,0);
        if (!FGuid::ParseExact(Raw,EGuidFormats::DigitsWithHyphensLower,Guid) ||
            !Guid.IsValid() || Raw!=FOGEntityId(Guid).ToString())
        { Legacy=true; break; }
        Out.Emplace(Guid);
    }
    sqlite3_finalize(Statement);
    if (!Ok) { Out.Reset(); Error=LastError(TEXT("Read Project reservation candidates")); return false; }
    FOGCanonicalReadStamp After;
    if (Legacy || (!bTransactionActive && (!TryGetCanonicalReadStamp(After) || Before!=After))) return Full();
    return true;
}

bool FOGSQLiteWorldStore::ObserveMilitaryBindings(const FOGEntityId& Operation,const TArray<FOGEntityId>& Forces,
    const FOGEntityId& Site,bool bUnclassified,FString& Error)
{
    if (!Database || !bCanonicalWritableConnection || !bTransactionActive || sqlite3_get_autocommit(Database) || !Operation.IsValid())
    { Error=TEXT("Military observation requires its canonical write scope."); return false; }
    sqlite3_stmt* Statement=nullptr;
    const auto Subject=Operation.ToString();
    if (sqlite3_prepare_v2(Database,"DELETE FROM temp.nw_force_hold WHERE operation=?1;",-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare military observation replacement")); return false; }
    const bool Cleared=OGStrategicDiscovery::Bind(Statement,1,Subject) && sqlite3_step(Statement)==SQLITE_DONE;
    sqlite3_finalize(Statement);
    if (!Cleared) { Error=LastError(TEXT("Replace military observations")); return false; }
    if (!bUnclassified && Forces.IsEmpty() && !Site.IsValid()) return true;
    if (sqlite3_prepare_v2(Database,
        "INSERT INTO temp.nw_force_hold(operation,kind,scope_id) VALUES(?1,?2,?3) "
        "ON CONFLICT(operation,kind,scope_id) DO NOTHING;",-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare military observation")); return false; }
    const auto Record=[&](int Kind,const FString& Scope)
    {
        return sqlite3_bind_int(Statement,2,Kind)==SQLITE_OK && OGStrategicDiscovery::Bind(Statement,3,Scope) &&
            sqlite3_step(Statement)==SQLITE_DONE && sqlite3_reset(Statement)==SQLITE_OK;
    };
    bool Ok=OGStrategicDiscovery::Bind(Statement,1,Subject);
    // 0: uncertain shape (all readers); 1: reserved force; 2: paid site.
    if (bUnclassified) Ok=Ok && Record(0,TEXT("*"));
    else
    {
        for (const auto& Army:Forces) Ok=Ok && Army.IsValid() && Record(1,Army.ToString());
        if (Site.IsValid()) Ok=Ok && Record(2,Site.ToString());
    }
    sqlite3_finalize(Statement);
    if (!Ok) { Error=LastError(TEXT("Observe military bindings")); return false; }
    return true;
}

bool FOGSQLiteWorldStore::ListMilitaryCandidates(bool bContact,const TArray<FOGEntityId>& Subjects,
    TArray<FOGEntityId>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    const auto Full=[&](){return ListEntityIdsByKind(TEXT("military_operation"),Out,Error);};
    FOGCanonicalReadStamp Before;
    if (Subjects.IsEmpty() || !Database || !bCanonicalWritableConnection || bReadOnlyImage ||
        !(bTransactionActive?TryGetActiveTransactionReadStamp(Before):TryGetCanonicalReadStamp(Before)) ||
        !OGStrategicDiscovery::HoldsReady(Database,Before)) return Full();

    TSet<FOGEntityId> Candidates;
    bool Legacy=false;
    const auto Read=[&](sqlite3_stmt* Query)
    {
        for (;;)
        {
            const int32 Step=sqlite3_step(Query);
            if (Step==SQLITE_DONE) return true;
            if (Step!=SQLITE_ROW) return false;
            const auto Text=OGStrategicDiscovery::ColumnText(Query,0);
            FGuid Guid;
            if (!FGuid::ParseExact(Text,EGuidFormats::DigitsWithHyphensLower,Guid) ||
                !Guid.IsValid() || FOGEntityId(Guid).ToString()!=Text)
            { Legacy=true; return true; }
            Candidates.Add(FOGEntityId(Guid));
        }
    };
    sqlite3_stmt* Query=nullptr;
    // Include every changed operation (even in a nested savepoint) before
    // its next synchronization. A stale hit will fail the typed rejoin.
    if (sqlite3_prepare_v2(Database,
        "SELECT operation FROM temp.nw_force_hold WHERE kind=0 UNION ALL "
        "SELECT subject FROM temp.nw_wake INDEXED BY nw_ready WHERE kind='military_operation' AND dirty=1;",
        -1,&Query,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare changed military observations")); return false; }
    bool Ok=Read(Query);
    sqlite3_finalize(Query);
    if (!Ok) { Error=LastError(TEXT("Read changed military observations")); return false; }
    if (Legacy) return Full();
    TSet<FOGEntityId> Scopes;
    if (bContact)
    {
        // Most battles have no potential strategic overlap. Only look up
        // the roster's actual current presence keys if a paid site exists.
        if (sqlite3_prepare_v2(Database,"SELECT 1 FROM temp.nw_force_hold WHERE kind=2 LIMIT 1;",-1,&Query,nullptr)!=SQLITE_OK)
        { Error=LastError(TEXT("Prepare military contact admission")); return false; }
        const int32 Present=sqlite3_step(Query);
        sqlite3_finalize(Query);
        if (Present!=SQLITE_ROW && Present!=SQLITE_DONE) { Error=LastError(TEXT("Read military contact admission")); return false; }
        if (Present==SQLITE_ROW)
        {
            if (sqlite3_prepare_v2(Database,"SELECT location_entity_id FROM world_presence WHERE entity_id=?1;",
                -1,&Query,nullptr)!=SQLITE_OK)
            { Error=LastError(TEXT("Prepare potential campaign sites")); return false; }
            for (const auto& Unit:Subjects)
            {
                if (!Unit.IsValid()) { Legacy=true; break; }
                if (!OGStrategicDiscovery::Bind(Query,1,Unit.ToString())) { Ok=false; break; }
                const int32 Step=sqlite3_step(Query);
                if (Step==SQLITE_ROW)
                {
                    FGuid Guid;
                    if (!FGuid::Parse(OGStrategicDiscovery::ColumnText(Query,0),Guid) || !Guid.IsValid())
                    { Legacy=true; break; }
                    Scopes.Add(FOGEntityId(Guid));
                }
                else if (Step!=SQLITE_DONE) { Ok=false; break; }
                if (sqlite3_reset(Query)!=SQLITE_OK) { Ok=false; break; }
            }
            sqlite3_finalize(Query);
            if (!Ok) { Error=LastError(TEXT("Read potential campaign sites")); return false; }
            if (Legacy) return Full();
        }
    }
    else for (const auto& Force:Subjects)
    {
        if (!Force.IsValid()) return Full();
        Scopes.Add(Force);
    }
    if (!Scopes.IsEmpty())
    {
        if (sqlite3_prepare_v2(Database,"SELECT operation FROM temp.nw_force_hold WHERE kind=?1 AND scope_id=?2;",
            -1,&Query,nullptr)!=SQLITE_OK)
        { Error=LastError(TEXT("Prepare scoped military candidates")); return false; }
        Ok=sqlite3_bind_int(Query,1,bContact?2:1)==SQLITE_OK;
        for (const auto& Scope:Scopes)
        {
            if (!Ok || Legacy) break;
            Ok=OGStrategicDiscovery::Bind(Query,2,Scope.ToString()) && Read(Query) && sqlite3_reset(Query)==SQLITE_OK;
        }
        sqlite3_finalize(Query);
        if (!Ok) { Error=LastError(TEXT("Read scoped military candidates")); return false; }
        if (Legacy) return Full();
    }
    FOGCanonicalReadStamp After;
    if (!bTransactionActive && (!TryGetCanonicalReadStamp(After) || Before!=After)) return Full();
    Out=Candidates.Array();
    Out.Sort([](const auto& L,const auto& R){return L.ToString()<R.ToString();});
    return true;
}
