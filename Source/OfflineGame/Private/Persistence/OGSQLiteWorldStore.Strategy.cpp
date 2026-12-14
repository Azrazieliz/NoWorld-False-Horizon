#include "Persistence/OGSQLiteWorldStore.h"
#include "Persistence/OGSQLiteExactInteger.h"
#include "World/OGDispatchService.h"

#include "sqlite/sqlite3.h"

namespace
{
bool BindStrategyText(
    sqlite3_stmt* Statement,
    int32 Index,
    const FString& Value)
{
    FTCHARToUTF8 Utf8(*Value);
    return sqlite3_bind_text(
        Statement,
        Index,
        Utf8.Get(),
        Utf8.Length(),
        SQLITE_TRANSIENT) == SQLITE_OK;
}

FString StrategyColumnText(
    sqlite3_stmt* Statement,
    int32 Column)
{
    const unsigned char* Text =
        sqlite3_column_text(
            Statement,
            Column);

    return Text
        ? UTF8_TO_TCHAR(
            reinterpret_cast<const char*>(Text))
        : FString();
}

FOGEntityId ParseStrategyEntityId(
    const FString& Value)
{
    if (Value.IsEmpty())
    {
        return FOGEntityId();
    }

    FGuid Guid;
    return FGuid::Parse(Value, Guid)
        ? FOGEntityId(Guid)
        : FOGEntityId();
}

bool BindOptionalStrategyEntityId(
    sqlite3_stmt* Statement,
    int32 Index,
    const FOGEntityId& EntityId)
{
    if (!EntityId.IsValid())
    {
        return sqlite3_bind_null(
            Statement,
            Index) == SQLITE_OK;
    }

    return BindStrategyText(
        Statement,
        Index,
        EntityId.ToString());
}
}

bool FOGSQLiteWorldStore::ListDispatchIds(const FOGEntityId& Owner,bool ActiveOnly,
    TArray<FOGEntityId>& Out,FString& Error) const
{
    Error.Reset(); Out.Reset();
    if (!Owner.IsValid() && !ActiveOnly) { Error=TEXT("A dispatch history requires its actual owner."); return false; }
    sqlite3_stmt* Statement=nullptr;
    if (sqlite3_prepare_v2(Database,"SELECT dispatch_entity_id FROM dispatches WHERE "
        "(?1 = '' OR owner_entity_id = ?1) AND (?2 = 0 OR status = ?3) "
        "ORDER BY start_world_tick DESC, dispatch_entity_id;",-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare dispatch list")); return false; }
    const FString OwnerValue=Owner.IsValid()?Owner.ToString():FString();
    if (!BindStrategyText(Statement,1,OwnerValue) || sqlite3_bind_int(Statement,2,ActiveOnly?1:0)!=SQLITE_OK ||
        sqlite3_bind_int(Statement,3,static_cast<int32>(EOGDispatchStatus::Active))!=SQLITE_OK)
    {
        Error=LastError(TEXT("Bind dispatch list"));
        sqlite3_finalize(Statement); return false;
    }
    TArray<FOGEntityId> Rows;
    int32 Step;
    while ((Step=sqlite3_step(Statement))==SQLITE_ROW)
    {
        const auto Id=ParseStrategyEntityId(StrategyColumnText(Statement,0));
        if (!Id.IsValid())
        {
            Error=TEXT("Saved dispatch identity is invalid.");
            sqlite3_finalize(Statement); return false;
        }
        Rows.Add(Id);
    }
    if (Step!=SQLITE_DONE) Error=LastError(TEXT("Read dispatch list"));
    sqlite3_finalize(Statement);
    if (Step!=SQLITE_DONE) return false;
    Out=MoveTemp(Rows);
    return true;
}

bool FOGSQLiteWorldStore::ListDispatchReservationIdsPage(const FOGEntityId& After,int32 Limit,
    TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
{
    Error.Reset(); Out.Reset(); Next={};
    if (!Database || Limit<=0)
    { Error=TEXT("Dispatch reservation paging needs an open World and a positive page size."); return false; }
    // A copy may have changed owner since launch. Do not query one owner's
    // history, or broaden history access, to decide whether it is still busy.
    const char* Sql =
        "SELECT d.dispatch_entity_id FROM dispatches d JOIN entities e ON e.id=d.dispatch_entity_id "
        "WHERE d.dispatch_entity_id>?1 COLLATE BINARY AND (d.status=?2 OR "
        "(d.status IN (?3,?4) AND json_type(e.state_json,'$.mission_execution.recovering')='true')) "
        "ORDER BY d.dispatch_entity_id COLLATE BINARY LIMIT ?5;";
    sqlite3_stmt* Statement=nullptr;
    if (sqlite3_prepare_v2(Database,Sql,-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare Dispatch reservation page")); return false; }
    const auto Fail=[&]()
    {
        Error=LastError(TEXT("Read Dispatch reservation page"));
        sqlite3_finalize(Statement); Out.Reset(); return false;
    };
    if (!BindStrategyText(Statement,1,After.IsValid()?After.ToString():FString()) ||
        sqlite3_bind_int(Statement,2,static_cast<int32>(EOGDispatchStatus::Active))!=SQLITE_OK ||
        sqlite3_bind_int(Statement,3,static_cast<int32>(EOGDispatchStatus::Succeeded))!=SQLITE_OK ||
        sqlite3_bind_int(Statement,4,static_cast<int32>(EOGDispatchStatus::Failed))!=SQLITE_OK ||
        sqlite3_bind_int(Statement,5,Limit)!=SQLITE_OK) return Fail();
    for (;;)
    {
        const int32 Step=sqlite3_step(Statement);
        if (Step==SQLITE_DONE) break;
        if (Step!=SQLITE_ROW) return Fail();
        const FString Text=StrategyColumnText(Statement,0);
        const auto Id=ParseStrategyEntityId(Text);
        if (!Id.IsValid() || !Id.ToString().Equals(Text,ESearchCase::CaseSensitive))
        {
            sqlite3_finalize(Statement); Out.Reset();
            Error=TEXT("A Dispatch reservation has an invalid identity."); return false;
        }
        Out.Add(Id);
    }
    sqlite3_finalize(Statement);
    if (Out.Num()==Limit) Next=Out.Last();
    return true;
}

bool FOGSQLiteWorldStore::UpsertDispatch(
    const FOGDispatchRecord& Dispatch,
    int64 CreatedWorldTick,
    FString& OutError,
    const FOGDispatchWriteAuthority* Authority)
{
    OutError.Reset();

    if (static_cast<uint8>(Dispatch.Status) > static_cast<uint8>(EOGDispatchStatus::Cancelled) ||
        !Dispatch.DispatchId.IsValid() ||
        !Dispatch.OwnerEntityId.IsValid() ||
        static_cast<uint8>(Dispatch.Type)>static_cast<uint8>(EOGDispatchType::Other) ||
        static_cast<uint8>(Dispatch.Status)>static_cast<uint8>(EOGDispatchStatus::Cancelled) ||
        Dispatch.StartWorldTick < 0 ||
        Dispatch.ResolveWorldTick <
            Dispatch.StartWorldTick ||
        Dispatch.RiskBps < 0 ||
        Dispatch.RiskBps > 10000 ||
        Dispatch.RiskToleranceBps < 0 ||
        Dispatch.RiskToleranceBps > 10000 ||
        (Dispatch.bHasDelayUntilWorldTick &&
         (Dispatch.Status != EOGDispatchStatus::Active ||
          Dispatch.DelayUntilWorldTick != Dispatch.ResolveWorldTick)))
    {
        OutError =
            TEXT("Dispatch record is invalid.");
        return false;
    }

    TSet<FOGEntityId> Participants;
    for (const FOGEntityId& Participant :
         Dispatch.ParticipantEntityIds)
    {
        if (!Participant.IsValid() ||
            Participants.Contains(
                Participant))
        {
            OutError =
                TEXT("Dispatch contains invalid or duplicate participants.");
            return false;
        }

        Participants.Add(
            Participant);
    }

    if (Authority && !IsWriteTransactionActive())
    { OutError = TEXT("Authored Dispatch publication requires its originating World transaction."); return false; }
    // The entity, Dispatch header and ordered party form one canonical
    // write even when a wider lifecycle transaction already exists.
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

    FString EntityError, ExistingState;
    bool bExisting = false;
    FName ExistingKind;
    int64 ExistingRevision = 0;
    if (!TryReadEntity(Dispatch.DispatchId, bExisting, ExistingKind, ExistingState, ExistingRevision, EntityError))
        return Fail(EntityError);
    if (bExisting && ExistingKind != TEXT("dispatch"))
        return Fail(TEXT("A Dispatch cannot replace an unrelated canonical entity."));
    FOGDispatchRecord ExistingDispatch;
    bool bDispatchFound = false;
    if (!TryReadDispatch(Dispatch.DispatchId, bDispatchFound, ExistingDispatch, OutError))
        return Fail(OutError);
    const bool bIncomingAuthored = FOGDispatchService::IsOwnedAuthoredDispatchPolicy(Dispatch.AbortPolicyJson);
    const bool bExistingAuthored = bDispatchFound &&
        FOGDispatchService::IsOwnedAuthoredDispatchPolicy(ExistingDispatch.AbortPolicyJson);
    if ((bExistingAuthored || bIncomingAuthored) && !Authority)
        return Fail(TEXT("An authored Dispatch requires its owning admission or consequence transaction."));
    if (bDispatchFound && bIncomingAuthored != bExistingAuthored)
        return Fail(TEXT("An existing Dispatch cannot change its authored policy owner."));
    if (bExistingAuthored &&
        (Dispatch.TargetEntityId != ExistingDispatch.TargetEntityId ||
         Dispatch.Type != ExistingDispatch.Type ||
         Dispatch.OwnerEntityId != ExistingDispatch.OwnerEntityId ||
         Dispatch.ParticipantEntityIds != ExistingDispatch.ParticipantEntityIds ||
         Dispatch.StartWorldTick != ExistingDispatch.StartWorldTick ||
         Dispatch.ResolveWorldTick != ExistingDispatch.ResolveWorldTick ||
         Dispatch.RiskBps != ExistingDispatch.RiskBps ||
         Dispatch.RiskToleranceBps != ExistingDispatch.RiskToleranceBps ||
         Dispatch.ResolutionSeed != ExistingDispatch.ResolutionSeed ||
         Dispatch.AbortPolicyJson != ExistingDispatch.AbortPolicyJson))
        return Fail(TEXT("Authored Dispatch settlement cannot replace its exact issued party, deadline or plan."));
    if (bDispatchFound && ExistingDispatch.Status != EOGDispatchStatus::Planned &&
        ExistingDispatch.Status != EOGDispatchStatus::Active &&
        ExistingDispatch.ParticipantEntityIds != Dispatch.ParticipantEntityIds)
        return Fail(TEXT("A terminal Dispatch cannot replace or reorder its canonical party."));
    if (!UpsertEntity(
            Dispatch.DispatchId,
            TEXT("dispatch"),
            CreatedWorldTick,
            bExisting ? ExistingState : TEXT("{}"),
            EntityError))
    {
        return Fail(EntityError);
    }

    static_assert(static_cast<uint8>(EOGDispatchStatus::Planned) == 0 &&
                  static_cast<uint8>(EOGDispatchStatus::Active) == 1,
                  "Dispatch writer transition predicate must match the persisted enum.");
    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO dispatches("
        "dispatch_entity_id, owner_entity_id, target_entity_id, dispatch_type, status, "
        "start_world_tick, resolve_world_tick, risk_bps, risk_tolerance_bps, "
        "abort_policy_json, outcome_state, delay_until_world_tick, resolution_seed, result_json"
        ") VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(dispatch_entity_id) DO UPDATE SET "
        "target_entity_id = excluded.target_entity_id, "
        "dispatch_type = excluded.dispatch_type, "
        "status = excluded.status, "
        "start_world_tick = excluded.start_world_tick, "
        "resolve_world_tick = excluded.resolve_world_tick, "
        "risk_bps = excluded.risk_bps, "
        "risk_tolerance_bps = excluded.risk_tolerance_bps, "
        "abort_policy_json = excluded.abort_policy_json, "
        "outcome_state = excluded.outcome_state, "
        "delay_until_world_tick = excluded.delay_until_world_tick, "
        "resolution_seed = excluded.resolution_seed, "
        "result_json = excluded.result_json "
        "WHERE dispatches.owner_entity_id = excluded.owner_entity_id "
        "AND (dispatches.status IN (0,1) OR ("
        "dispatches.target_entity_id IS excluded.target_entity_id "
        "AND dispatches.dispatch_type = excluded.dispatch_type "
        "AND dispatches.start_world_tick = excluded.start_world_tick "
        "AND dispatches.risk_bps = excluded.risk_bps "
        "AND dispatches.risk_tolerance_bps = excluded.risk_tolerance_bps "
        "AND dispatches.abort_policy_json = excluded.abort_policy_json "
        "AND dispatches.resolution_seed = excluded.resolution_seed "
        "AND dispatches.status = excluded.status "
        "AND dispatches.resolve_world_tick = excluded.resolve_world_tick "
        "AND dispatches.outcome_state IS excluded.outcome_state "
        "AND dispatches.delay_until_world_tick IS excluded.delay_until_world_tick "
        "AND dispatches.result_json = excluded.result_json));";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(
                TEXT("Prepare dispatch upsert")));
    }

    const bool bBound =
        BindStrategyText(
            Statement,
            1,
            Dispatch.DispatchId.ToString()) &&
        BindStrategyText(
            Statement,
            2,
            Dispatch.OwnerEntityId.ToString()) &&
        BindOptionalStrategyEntityId(
            Statement,
            3,
            Dispatch.TargetEntityId) &&
        sqlite3_bind_int(
            Statement,
            4,
            static_cast<int32>(
                Dispatch.Type)) ==
            SQLITE_OK &&
        sqlite3_bind_int(
            Statement,
            5,
            static_cast<int32>(
                Dispatch.Status)) ==
            SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            6,
            Dispatch.StartWorldTick) ==
            SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            7,
            Dispatch.ResolveWorldTick) ==
            SQLITE_OK &&
        sqlite3_bind_int(
            Statement,
            8,
            Dispatch.RiskBps) ==
            SQLITE_OK &&
        sqlite3_bind_int(
            Statement,
            9,
            Dispatch.RiskToleranceBps) ==
            SQLITE_OK &&
        BindStrategyText(
            Statement,
            10,
            Dispatch.AbortPolicyJson.IsEmpty()
                ? TEXT("{}")
                : Dispatch.AbortPolicyJson) &&
        BindStrategyText(
            Statement,
            11,
            Dispatch.OutcomeState.IsNone()
                ? FString()
                : Dispatch.OutcomeState.ToString()) &&
        (Dispatch.bHasDelayUntilWorldTick
            ? sqlite3_bind_int64(
                Statement,
                12,
                Dispatch.DelayUntilWorldTick) == SQLITE_OK
            : sqlite3_bind_null(
                Statement,
                12) == SQLITE_OK) &&
        sqlite3_bind_int64(
            Statement,
            13,
            Dispatch.ResolutionSeed) ==
            SQLITE_OK &&
        BindStrategyText(
            Statement,
            14,
            Dispatch.ResultJson.IsEmpty()
                ? TEXT("{}")
                : Dispatch.ResultJson);

    const bool bSucceeded =
        bBound &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    const FString SqlError =
        bSucceeded
            ? FString()
            : LastError(
                TEXT("Upsert dispatch"));

    const bool bApplied = bSucceeded && sqlite3_changes(Database) == 1;
    sqlite3_finalize(Statement);

    if (!bSucceeded)
    {
        return Fail(SqlError);
    }

    if (!bApplied)
        return Fail(TEXT("A Dispatch cannot be reassigned or have its terminal contract or outcome rewritten."));

    sqlite3_stmt* Reset = nullptr;
    if (sqlite3_prepare_v2(
            Database,
            "DELETE FROM dispatch_participants WHERE dispatch_entity_id = ?;",
            -1,
            &Reset,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(
                TEXT("Prepare dispatch participant reset")));
    }

    const bool bReset =
        BindStrategyText(
            Reset,
            1,
            Dispatch.DispatchId.ToString()) &&
        sqlite3_step(Reset) ==
            SQLITE_DONE;

    const FString ResetError =
        bReset
            ? FString()
            : LastError(
                TEXT("Reset dispatch participants"));

    sqlite3_finalize(Reset);

    if (!bReset)
    {
        return Fail(ResetError);
    }

    for (int32 Index = 0;
         Index <
             Dispatch.ParticipantEntityIds.Num();
         ++Index)
    {
        sqlite3_stmt* Insert = nullptr;
        const char* InsertSql =
            "INSERT INTO dispatch_participants("
            "dispatch_entity_id, participant_entity_id, ordinal"
            ") VALUES(?, ?, ?);";

        if (sqlite3_prepare_v2(
                Database,
                InsertSql,
                -1,
                &Insert,
                nullptr) != SQLITE_OK)
        {
            return Fail(
                LastError(
                    TEXT("Prepare dispatch participant insert")));
        }

        const bool bInsert =
            BindStrategyText(
                Insert,
                1,
                Dispatch.DispatchId.ToString()) &&
            BindStrategyText(
                Insert,
                2,
                Dispatch.ParticipantEntityIds[Index].ToString()) &&
            sqlite3_bind_int(
                Insert,
                3,
                Index) ==
                SQLITE_OK &&
            sqlite3_step(Insert) ==
                SQLITE_DONE;

        const FString InsertError =
            bInsert
                ? FString()
                : LastError(
                    TEXT("Insert dispatch participant"));

        sqlite3_finalize(Insert);

        if (!bInsert)
        {
            return Fail(InsertError);
        }
    }

    if (!CommitTransaction(OutError))
        return Fail(FString(OutError));

    return true;
}

bool FOGSQLiteWorldStore::TryReadDispatch(
    const FOGEntityId& DispatchId,
    bool& bOutFound,
    FOGDispatchRecord& OutDispatch,
    FString& OutError) const
{
    bOutFound = false;
    OutDispatch =
        FOGDispatchRecord();
    OutError.Reset();

    if (!DispatchId.IsValid())
    {
        OutError =
            TEXT("Dispatch ID is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT owner_entity_id, target_entity_id, dispatch_type, status, "
        "start_world_tick, resolve_world_tick, risk_bps, risk_tolerance_bps, "
        "abort_policy_json, outcome_state, delay_until_world_tick, resolution_seed, result_json "
        "FROM dispatches WHERE dispatch_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare dispatch read"));
        return false;
    }

    if (!BindStrategyText(
            Statement,
            1,
            DispatchId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind dispatch read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);

    if (Step == SQLITE_ROW)
    {
        const FOGEntityId Owner =
            ParseStrategyEntityId(
                StrategyColumnText(
                    Statement,
                    0));

        if (!Owner.IsValid())
        {
            OutError =
                TEXT("Stored dispatch has an invalid owner.");
            sqlite3_finalize(Statement);
            return false;
        }

        // A stored fractional deadline or wide enum must never become an
        // earlier deadline or a valid active job when the resolver opens it.
        const int64 StartTick=sqlite3_column_int64(Statement, 4);
        if (!OGSQLiteExactInteger::InRange(Statement, 2, 0, static_cast<int64>(EOGDispatchType::Other)) ||
            !OGSQLiteExactInteger::InRange(Statement, 3, 0, static_cast<int64>(EOGDispatchStatus::Cancelled)) ||
            !OGSQLiteExactInteger::InRange(Statement, 4, 0, MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement, 5, StartTick, MAX_int64) ||
            !OGSQLiteExactInteger::InRange(Statement, 6, 0, 10000) ||
            !OGSQLiteExactInteger::InRange(Statement, 7, 0, 10000) ||
            (sqlite3_column_type(Statement, 10)!=SQLITE_NULL &&
             !OGSQLiteExactInteger::InRange(Statement, 10, StartTick, MAX_int64)) ||
            !OGSQLiteExactInteger::IsExact(Statement, 11))
        {
            OutError = TEXT("Stored Dispatch type, risk or settlement chronology is not canonical.");
            sqlite3_finalize(Statement);
            return false;
        }
        bOutFound = true;
        OutDispatch.DispatchId =
            DispatchId;
        OutDispatch.OwnerEntityId =
            Owner;
        OutDispatch.TargetEntityId =
            ParseStrategyEntityId(
                StrategyColumnText(
                    Statement,
                    1));
        OutDispatch.Type =
            static_cast<EOGDispatchType>(
                sqlite3_column_int(
                    Statement,
                    2));
        OutDispatch.Status =
            static_cast<EOGDispatchStatus>(
                sqlite3_column_int(
                    Statement,
                    3));
        OutDispatch.StartWorldTick =
            sqlite3_column_int64(
                Statement,
                4);
        OutDispatch.ResolveWorldTick =
            sqlite3_column_int64(
                Statement,
                5);
        OutDispatch.RiskBps =
            sqlite3_column_int(
                Statement,
                6);
        OutDispatch.RiskToleranceBps =
            sqlite3_column_int(
                Statement,
                7);
        OutDispatch.AbortPolicyJson =
            StrategyColumnText(
                Statement,
                8);

        const FString OutcomeState =
            StrategyColumnText(
                Statement,
                9);
        if (!OutcomeState.IsEmpty())
        {
            OutDispatch.OutcomeState =
                FName(*OutcomeState);
        }

        if (sqlite3_column_type(
                Statement,
                10) != SQLITE_NULL)
        {
            if (!OGSQLiteExactInteger::InRange(Statement, 10, 0, MAX_int64))
            {
                sqlite3_finalize(Statement);
                OutDispatch = FOGDispatchRecord();
                bOutFound = false;
                OutError = TEXT("Persisted Dispatch delay tick is not an exact World tick.");
                return false;
            }
            OutDispatch.bHasDelayUntilWorldTick =
                true;
            OutDispatch.DelayUntilWorldTick =
                sqlite3_column_int64(
                    Statement,
                    10);
        }

        OutDispatch.ResolutionSeed =
            sqlite3_column_int64(
                Statement,
                11);
        OutDispatch.ResultJson =
            StrategyColumnText(
                Statement,
                12);
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(
                TEXT("Read dispatch"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);

    if (!bOutFound)
    {
        return true;
    }

    sqlite3_stmt* Participants = nullptr;
    const char* ParticipantSql =
        "SELECT participant_entity_id, ordinal "
        "FROM dispatch_participants "
        "WHERE dispatch_entity_id = ? "
        "ORDER BY ordinal;";

    if (sqlite3_prepare_v2(
            Database,
            ParticipantSql,
            -1,
            &Participants,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare dispatch participants read"));
        return false;
    }

    if (!BindStrategyText(
            Participants,
            1,
            DispatchId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind dispatch participants read"));
        sqlite3_finalize(Participants);
        return false;
    }

    while (true)
    {
        const int32 ParticipantStep =
            sqlite3_step(
                Participants);

        if (ParticipantStep == SQLITE_ROW)
        {
            const FOGEntityId ParticipantId =
                ParseStrategyEntityId(
                    StrategyColumnText(
                        Participants,
                        0));

            const int64 ExpectedOrdinal=OutDispatch.ParticipantEntityIds.Num();
            if (!ParticipantId.IsValid() ||
                !OGSQLiteExactInteger::InRange(Participants, 1, ExpectedOrdinal, ExpectedOrdinal))
            {
                OutError = TEXT("Stored Dispatch participant has invalid identity or canonical order.");
                bOutFound = false;
                OutDispatch = FOGDispatchRecord();
                sqlite3_finalize(Participants);
                return false;
            }

            OutDispatch.ParticipantEntityIds.Add(
                ParticipantId);
            continue;
        }

        if (ParticipantStep == SQLITE_DONE)
        {
            break;
        }

        OutError =
            LastError(
                TEXT("Read dispatch participants"));
        sqlite3_finalize(Participants);
        return false;
    }

    sqlite3_finalize(Participants);
    return true;
}

bool FOGSQLiteWorldStore::UpsertFaction(
    const FOGFactionRecord& Faction,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!Faction.FactionId.IsValid() ||
        Faction.Kind.IsNone() ||
        Faction.Population < 0)
    {
        OutError =
            TEXT("Faction record is invalid.");
        return false;
    }

    const bool bOwnTransaction =
        !bTransactionActive;

    if (bOwnTransaction &&
        !BeginTransaction(OutError))
    {
        return false;
    }

    auto Fail =
        [this, bOwnTransaction, &OutError](
            const FString& Error)
        {
            OutError = Error;
            if (bOwnTransaction)
            {
                FString RollbackError;
                RollbackTransaction(
                    RollbackError);
            }
            return false;
        };

    FString EntityError;
    if (!UpsertEntity(
            Faction.FactionId,
            TEXT("faction"),
            CreatedWorldTick,
            TEXT("{}"),
            EntityError))
    {
        return Fail(EntityError);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO factions("
        "faction_entity_id, leader_ruler_entity_id, kind, population"
        ") VALUES(?, ?, ?, ?) "
        "ON CONFLICT(faction_entity_id) DO UPDATE SET "
        "leader_ruler_entity_id = excluded.leader_ruler_entity_id, "
        "kind = excluded.kind, "
        "population = excluded.population;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(
                TEXT("Prepare faction upsert")));
    }

    const bool bSucceeded =
        BindStrategyText(
            Statement,
            1,
            Faction.FactionId.ToString()) &&
        BindOptionalStrategyEntityId(
            Statement,
            2,
            Faction.LeaderRulerId) &&
        BindStrategyText(
            Statement,
            3,
            Faction.Kind.ToString()) &&
        sqlite3_bind_int64(
            Statement,
            4,
            Faction.Population) ==
            SQLITE_OK &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    const FString Error =
        bSucceeded
            ? FString()
            : LastError(
                TEXT("Upsert faction"));

    sqlite3_finalize(Statement);

    if (!bSucceeded)
    {
        return Fail(Error);
    }

    if (bOwnTransaction &&
        !CommitTransaction(OutError))
    {
        FString RollbackError;
        RollbackTransaction(
            RollbackError);
        return false;
    }

    return true;
}

bool FOGSQLiteWorldStore::TryReadFaction(
    const FOGEntityId& FactionId,
    bool& bOutFound,
    FOGFactionRecord& OutFaction,
    FString& OutError) const
{
    bOutFound = false;
    OutFaction = FOGFactionRecord();
    OutError.Reset();

    if (!FactionId.IsValid())
    {
        OutError = TEXT("Faction ID is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT leader_ruler_entity_id, kind, population "
        "FROM factions WHERE faction_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare faction read"));
        return false;
    }

    if (!BindStrategyText(
            Statement,
            1,
            FactionId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind faction read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);

    if (Step == SQLITE_ROW)
    {
        bOutFound = true;
        OutFaction.FactionId =
            FactionId;
        OutFaction.LeaderRulerId =
            ParseStrategyEntityId(
                StrategyColumnText(
                    Statement,
                    0));
        OutFaction.Kind =
            FName(
                *StrategyColumnText(
                    Statement,
                    1));
        OutFaction.Population =
            sqlite3_column_int64(
                Statement,
                2);
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(
                TEXT("Read faction"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListFactionIdsLedBy(const FOGEntityId& Ruler,TArray<FOGEntityId>& Out,FString& Error) const
{
    Error.Reset(); Out.Reset();
    if (!Ruler.IsValid()) { Error=TEXT("Faction lookup needs a real Ruler."); return false; }
    sqlite3_stmt* Statement=nullptr;
    if (sqlite3_prepare_v2(Database,"SELECT faction_entity_id FROM factions "
        "WHERE leader_ruler_entity_id = ? ORDER BY faction_entity_id;",-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare led faction lookup")); return false; }
    if (!BindStrategyText(Statement,1,Ruler.ToString()))
    {
        Error=LastError(TEXT("Bind led faction lookup"));
        sqlite3_finalize(Statement); return false;
    }
    TArray<FOGEntityId> Rows;
    int32 Step;
    while ((Step=sqlite3_step(Statement))==SQLITE_ROW)
    {
        const auto Id=ParseStrategyEntityId(StrategyColumnText(Statement,0));
        if (!Id.IsValid())
        {
            Error=TEXT("Saved faction identity is invalid.");
            sqlite3_finalize(Statement); return false;
        }
        Rows.Add(Id);
    }
    if (Step!=SQLITE_DONE) Error=LastError(TEXT("Read led faction lookup"));
    sqlite3_finalize(Statement);
    if (Step!=SQLITE_DONE) return false;
    Out=MoveTemp(Rows);
    return true;
}

bool FOGSQLiteWorldStore::UpsertFactionLink(
    const FOGFactionLinkRecord& Link,
    FString& OutError)
{
    OutError.Reset();

    if (!Link.SourceFactionId.IsValid() ||
        !Link.TargetFactionId.IsValid() ||
        Link.SourceFactionId ==
            Link.TargetFactionId ||
        Link.UpdatedWorldTick < 0)
    {
        OutError =
            TEXT("Faction link requires distinct valid factions and nonnegative chronology.");
        return false;
    }

    // Only Subordination carries hierarchical command. Reciprocal or cyclic
    // support/alliance relationships are not hierarchy and remain untouched.
    static_assert(static_cast<int32>(EOGFactionLinkType::Subordination) == 2,
        "Persisted SQLite faction link types cannot be renumbered.");
    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "WITH RECURSIVE superior(id) AS ("
        "SELECT ?2 WHERE ?3=2 AND ?4=1 "
        "UNION SELECT l.target_faction_entity_id FROM faction_links l "
        "JOIN superior s ON l.source_faction_entity_id=s.id WHERE l.link_type=2 AND l.active=1"
        ") INSERT INTO faction_links("
        "source_faction_entity_id, target_faction_entity_id, link_type, active, updated_world_tick"
        ") SELECT ?1,?2,?3,?4,?5 WHERE ?5>=0 "
        "AND NOT EXISTS (SELECT 1 FROM superior WHERE id=?1) "
        "ON CONFLICT(source_faction_entity_id, target_faction_entity_id, link_type) "
        "DO UPDATE SET active = excluded.active, updated_world_tick = excluded.updated_world_tick "
        "WHERE excluded.updated_world_tick >= faction_links.updated_world_tick;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare faction link upsert"));
        return false;
    }

    const bool bBound =
        BindStrategyText(
            Statement,
            1,
            Link.SourceFactionId.ToString()) &&
        BindStrategyText(
            Statement,
            2,
            Link.TargetFactionId.ToString()) &&
        sqlite3_bind_int(
            Statement,
            3,
            static_cast<int32>(
                Link.Type)) ==
            SQLITE_OK &&
        sqlite3_bind_int(
            Statement,
            4,
            Link.bActive ? 1 : 0) ==
            SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            5,
            Link.UpdatedWorldTick) == SQLITE_OK;
    const bool bExecuted = bBound && sqlite3_step(Statement) == SQLITE_DONE;
    const bool bSucceeded = bExecuted && sqlite3_changes(Database) == 1;
    if (!bSucceeded)
    {
        OutError = bExecuted
            ? TEXT("Faction link predates retained diplomacy or would create a Subordination cycle.")
            : LastError(TEXT("Upsert faction link"));
    }

    sqlite3_finalize(Statement);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::TryReadFactionLink(
    const FOGEntityId& SourceFactionId,
    const FOGEntityId& TargetFactionId,
    EOGFactionLinkType Type,
    bool& bOutFound,
    FOGFactionLinkRecord& OutLink,
    FString& OutError) const
{
    bOutFound = false;
    OutLink = FOGFactionLinkRecord();
    OutError.Reset();

    if (!SourceFactionId.IsValid() ||
        !TargetFactionId.IsValid())
    {
        OutError =
            TEXT("Faction link lookup requires valid faction IDs.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT active, updated_world_tick "
        "FROM faction_links "
        "WHERE source_faction_entity_id = ? "
        "AND target_faction_entity_id = ? "
        "AND link_type = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare faction link read"));
        return false;
    }

    const bool bBound =
        BindStrategyText(
            Statement,
            1,
            SourceFactionId.ToString()) &&
        BindStrategyText(
            Statement,
            2,
            TargetFactionId.ToString()) &&
        sqlite3_bind_int(
            Statement,
            3,
            static_cast<int32>(Type)) ==
            SQLITE_OK;

    if (!bBound)
    {
        OutError =
            LastError(
                TEXT("Bind faction link read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);

    if (Step == SQLITE_ROW)
    {
        if (!OGSQLiteExactInteger::InRange(Statement, 0, 0, 1) ||
            !OGSQLiteExactInteger::InRange(Statement, 1, 0, MAX_int64))
        {
            OutError = TEXT("Stored faction link has invalid exact state or chronology.");
            sqlite3_finalize(Statement);
            return false;
        }
        bOutFound = true;
        OutLink.SourceFactionId =
            SourceFactionId;
        OutLink.TargetFactionId =
            TargetFactionId;
        OutLink.Type = Type;
        OutLink.bActive =
            sqlite3_column_int(
                Statement,
                0) != 0;
        OutLink.UpdatedWorldTick =
            sqlite3_column_int64(
                Statement,
                1);
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(
                TEXT("Read faction link"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::UpsertArmy(
    const FOGArmyRecord& Army,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!Army.ArmyId.IsValid() ||
        !Army.FactionId.IsValid() ||
        !Army.LocationId.IsValid() ||
        Army.Headcount < 0 ||
        Army.EffectivePower.GetSign() < 0 ||
        Army.State.IsNone())
    {
        OutError =
            TEXT("Army record is invalid.");
        return false;
    }

    TSet<FOGEntityId> Commanders;
    for (const FOGEntityId& Commander :
         Army.CommanderEntityIds)
    {
        if (!Commander.IsValid() ||
            Commanders.Contains(
                Commander))
        {
            OutError =
                TEXT("Army has invalid or duplicate commanders.");
            return false;
        }
        Commanders.Add(Commander);
    }

    // Army entity, strength/location and ordered commanders are one write.
    // The local savepoint shields other canonical settlement work on failure.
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

    FString EntityError, ExistingState;
    bool bExisting = false;
    FName ExistingKind;
    int64 ExistingRevision = 0;
    if (!TryReadEntity(Army.ArmyId, bExisting, ExistingKind, ExistingState, ExistingRevision, EntityError))
        return Fail(EntityError);
    if (bExisting && ExistingKind != TEXT("army"))
        return Fail(TEXT("An Army cannot replace an unrelated canonical entity."));
    if (!UpsertEntity(
            Army.ArmyId,
            TEXT("army"),
            CreatedWorldTick,
            bExisting ? ExistingState : TEXT("{}"),
            EntityError))
    {
        return Fail(EntityError);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO armies("
        "army_entity_id, faction_entity_id, location_entity_id, headcount, power_sig, power_exp, state"
        ") VALUES(?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(army_entity_id) DO UPDATE SET "
        "faction_entity_id = excluded.faction_entity_id, "
        "location_entity_id = excluded.location_entity_id, "
        "headcount = excluded.headcount, "
        "power_sig = excluded.power_sig, "
        "power_exp = excluded.power_exp, "
        "state = excluded.state;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(
                TEXT("Prepare army upsert")));
    }

    const bool bSucceeded =
        BindStrategyText(
            Statement,
            1,
            Army.ArmyId.ToString()) &&
        BindStrategyText(
            Statement,
            2,
            Army.FactionId.ToString()) &&
        BindStrategyText(
            Statement,
            3,
            Army.LocationId.ToString()) &&
        sqlite3_bind_int64(
            Statement,
            4,
            Army.Headcount) ==
            SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            5,
            Army.EffectivePower.Significand) ==
            SQLITE_OK &&
        sqlite3_bind_int(
            Statement,
            6,
            Army.EffectivePower.Exponent10) ==
            SQLITE_OK &&
        BindStrategyText(
            Statement,
            7,
            Army.State.ToString()) &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    const FString Error =
        bSucceeded
            ? FString()
            : LastError(
                TEXT("Upsert army"));

    sqlite3_finalize(Statement);

    if (!bSucceeded)
    {
        return Fail(Error);
    }

    sqlite3_stmt* Reset = nullptr;
    if (sqlite3_prepare_v2(
            Database,
            "DELETE FROM army_commanders WHERE army_entity_id = ?;",
            -1,
            &Reset,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(
                TEXT("Prepare army commander reset")));
    }

    const bool bReset =
        BindStrategyText(
            Reset,
            1,
            Army.ArmyId.ToString()) &&
        sqlite3_step(Reset) ==
            SQLITE_DONE;

    const FString ResetError =
        bReset
            ? FString()
            : LastError(
                TEXT("Reset army commanders"));

    sqlite3_finalize(Reset);

    if (!bReset)
    {
        return Fail(ResetError);
    }

    for (int32 Index = 0;
         Index <
             Army.CommanderEntityIds.Num();
         ++Index)
    {
        sqlite3_stmt* Insert = nullptr;
        const char* InsertSql =
            "INSERT INTO army_commanders("
            "army_entity_id, commander_entity_id, ordinal"
            ") VALUES(?, ?, ?);";

        if (sqlite3_prepare_v2(
                Database,
                InsertSql,
                -1,
                &Insert,
                nullptr) != SQLITE_OK)
        {
            return Fail(
                LastError(
                    TEXT("Prepare army commander insert")));
        }

        const bool bInsert =
            BindStrategyText(
                Insert,
                1,
                Army.ArmyId.ToString()) &&
            BindStrategyText(
                Insert,
                2,
                Army.CommanderEntityIds[Index].ToString()) &&
            sqlite3_bind_int(
                Insert,
                3,
                Index) ==
                SQLITE_OK &&
            sqlite3_step(Insert) ==
                SQLITE_DONE;

        const FString InsertError =
            bInsert
                ? FString()
                : LastError(
                    TEXT("Insert army commander"));

        sqlite3_finalize(Insert);

        if (!bInsert)
        {
            return Fail(InsertError);
        }
    }

    if (!CommitTransaction(OutError))
        return Fail(FString(OutError));

    return true;
}

bool FOGSQLiteWorldStore::TryReadArmy(
    const FOGEntityId& ArmyId,
    bool& bOutFound,
    FOGArmyRecord& OutArmy,
    FString& OutError) const
{
    bOutFound = false;
    OutArmy = FOGArmyRecord();
    OutError.Reset();

    if (!ArmyId.IsValid())
    {
        OutError = TEXT("Army ID is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT faction_entity_id, location_entity_id, headcount, power_sig, power_exp, state "
        "FROM armies WHERE army_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare army read"));
        return false;
    }

    if (!BindStrategyText(
            Statement,
            1,
            ArmyId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind army read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);

    if (Step == SQLITE_ROW)
    {
        const FOGEntityId FactionId =
            ParseStrategyEntityId(
                StrategyColumnText(
                    Statement,
                    0));
        const FOGEntityId LocationId =
            ParseStrategyEntityId(
                StrategyColumnText(
                    Statement,
                    1));

        if (!FactionId.IsValid() ||
            !LocationId.IsValid())
        {
            OutError =
                TEXT("Stored army has invalid references.");
            sqlite3_finalize(Statement);
            return false;
        }

        bOutFound = true;
        OutArmy.ArmyId = ArmyId;
        OutArmy.FactionId =
            FactionId;
        OutArmy.LocationId =
            LocationId;
        OutArmy.Headcount =
            sqlite3_column_int64(
                Statement,
                2);
        OutArmy.EffectivePower =
            FOGLargeNumber(
                sqlite3_column_int64(
                    Statement,
                    3),
                sqlite3_column_int(
                    Statement,
                    4));
        OutArmy.State =
            FName(
                *StrategyColumnText(
                    Statement,
                    5));
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(
                TEXT("Read army"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);

    if (!bOutFound)
    {
        return true;
    }

    sqlite3_stmt* Commanders = nullptr;
    const char* CommanderSql =
        "SELECT commander_entity_id "
        "FROM army_commanders "
        "WHERE army_entity_id = ? "
        "ORDER BY ordinal;";

    if (sqlite3_prepare_v2(
            Database,
            CommanderSql,
            -1,
            &Commanders,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare army commanders read"));
        return false;
    }

    if (!BindStrategyText(
            Commanders,
            1,
            ArmyId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind army commanders read"));
        sqlite3_finalize(Commanders);
        return false;
    }

    while (true)
    {
        const int32 CommanderStep =
            sqlite3_step(
                Commanders);

        if (CommanderStep == SQLITE_ROW)
        {
            const FOGEntityId CommanderId =
                ParseStrategyEntityId(
                    StrategyColumnText(
                        Commanders,
                        0));

            if (!CommanderId.IsValid())
            {
                OutError =
                    TEXT("Stored army commander ID is invalid.");
                sqlite3_finalize(Commanders);
                return false;
            }

            OutArmy.CommanderEntityIds.Add(
                CommanderId);
            continue;
        }

        if (CommanderStep == SQLITE_DONE)
        {
            break;
        }

        OutError =
            LastError(
                TEXT("Read army commanders"));
        sqlite3_finalize(Commanders);
        return false;
    }

    sqlite3_finalize(Commanders);
    return true;
}

bool FOGSQLiteWorldStore::UpsertWar(
    const FOGWarRecord& War,
    int64 CreatedWorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!War.WarId.IsValid() ||
        War.ObjectiveType.IsNone() ||
        static_cast<uint8>(War.Status) > static_cast<uint8>(EOGWarStatus::Collapsed) ||
        CreatedWorldTick < 0 || War.StartWorldTick < CreatedWorldTick ||
        (War.Status == EOGWarStatus::Active &&
         War.EndWorldTick != 0) ||
        (War.Status != EOGWarStatus::Active &&
         War.EndWorldTick <
             War.StartWorldTick) ||
        War.Participants.Num() < 2)
    {
        OutError =
            TEXT("War record is invalid.");
        return false;
    }

    TSet<FOGEntityId> Factions;
    TSet<int32> Sides;

    for (const FOGWarParticipant& Participant :
         War.Participants)
    {
        if (!Participant.FactionId.IsValid() ||
            Participant.SideIndex < 0 ||
            Factions.Contains(
                Participant.FactionId))
        {
            OutError =
                TEXT("War contains invalid or duplicate participants.");
            return false;
        }

        Factions.Add(
            Participant.FactionId);
        Sides.Add(
            Participant.SideIndex);
    }

    if (Sides.Num() < 2)
    {
        OutError =
            TEXT("War requires at least two opposing sides.");
        return false;
    }

    if (!BeginTransaction(OutError))
    {
        return false;
    }

    auto Fail =
        [this, &OutError](
            const FString& Error)
        {
            OutError = Error;
            FString RollbackError;
            RollbackTransaction(RollbackError);
            return false;
        };

    FString EntityError;
    bool bEntityFound = false;
    FName ExistingKind;
    FString ExistingState;
    int64 Revision = 0;
    if (!TryReadEntity(War.WarId, bEntityFound, ExistingKind, ExistingState, Revision, EntityError))
    {
        return Fail(EntityError);
    }
    if (bEntityFound && ExistingKind != FName(TEXT("war")))
    {
        return Fail(TEXT("War cannot reuse an entity ID of another kind."));
    }
    bool bWarFound = false;
    FOGWarRecord Recorded;
    if (!TryReadWar(War.WarId, bWarFound, Recorded, EntityError))
    {
        return Fail(EntityError);
    }
    if (bWarFound && Recorded.Status != EOGWarStatus::Active)
    {
        // A terminal War is canonical outcome evidence, not an editable snapshot.
        // Roster order is not authority: the persisted roster is read in SQL order.
        const bool bSameRoster = War.Participants.Num() == Recorded.Participants.Num() &&
            !War.Participants.ContainsByPredicate([&Recorded](const FOGWarParticipant& Candidate)
            {
                return !Recorded.Participants.ContainsByPredicate([&Candidate](const FOGWarParticipant& Saved)
                {
                    return Saved.FactionId == Candidate.FactionId &&
                        Saved.SideIndex == Candidate.SideIndex && Saved.bPrimary == Candidate.bPrimary;
                });
            });
        const FString Resolution = War.ResolutionJson.IsEmpty() ? TEXT("{}") : War.ResolutionJson;
        if (!bSameRoster || War.Status != Recorded.Status ||
            War.StartWorldTick != Recorded.StartWorldTick || War.EndWorldTick != Recorded.EndWorldTick ||
            War.ObjectiveType != Recorded.ObjectiveType ||
            War.ObjectiveTargetEntityId != Recorded.ObjectiveTargetEntityId ||
            Resolution != Recorded.ResolutionJson)
        {
            return Fail(TEXT("A terminal War cannot replace its objective, participants or outcome."));
        }
        // Exact replay leaves entity revision, outcome and participants unchanged.
        if (!CommitTransaction(OutError))
        {
            return Fail(OutError);
        }
        return true;
    }

    if (!UpsertEntity(
            War.WarId,
            TEXT("war"),
            CreatedWorldTick,
            TEXT("{}"),
            EntityError))
    {
        return Fail(EntityError);
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO wars("
        "war_entity_id, status, objective_type, objective_target_entity_id, "
        "start_world_tick, end_world_tick, resolution_json"
        ") SELECT ?1, ?2, ?3, ?4, ?5, ?6, ?7 "
        "WHERE EXISTS(SELECT 1 FROM wars saved WHERE saved.war_entity_id = ?1) "
        "OR ?4 IS NULL OR EXISTS (SELECT 1 FROM entities target WHERE target.id = ?4 "
        "AND typeof(target.created_world_tick) = 'integer' AND target.created_world_tick BETWEEN 0 AND ?5) "
        "ON CONFLICT(war_entity_id) DO UPDATE SET "
        "status = excluded.status, "
        "objective_type = excluded.objective_type, "
        "objective_target_entity_id = excluded.objective_target_entity_id, "
        "end_world_tick = excluded.end_world_tick, "
        "resolution_json = excluded.resolution_json "
        "WHERE wars.start_world_tick = excluded.start_world_tick "
        "AND (wars.status = 0 OR (wars.status = excluded.status "
        "AND wars.end_world_tick = excluded.end_world_tick)) "
        "AND (excluded.status = 0 OR ("
        "NOT EXISTS (SELECT 1 FROM war_fronts f WHERE f.war_entity_id = wars.war_entity_id "
        "AND (f.start_world_tick > excluded.end_world_tick OR f.end_world_tick > excluded.end_world_tick)) "
        "AND NOT EXISTS (SELECT 1 FROM war_orders o WHERE o.war_entity_id = wars.war_entity_id "
        "AND o.issued_world_tick > excluded.end_world_tick) "
        "AND NOT EXISTS (SELECT 1 FROM war_participant_history h WHERE h.war_entity_id = wars.war_entity_id "
        "AND (h.joined_world_tick > excluded.end_world_tick OR h.left_world_tick > excluded.end_world_tick))));";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(
                TEXT("Prepare war upsert")));
    }

    const bool bExecuted =
        BindStrategyText(
            Statement,
            1,
            War.WarId.ToString()) &&
        sqlite3_bind_int(
            Statement,
            2,
            static_cast<int32>(
                War.Status)) ==
            SQLITE_OK &&
        BindStrategyText(
            Statement,
            3,
            War.ObjectiveType.ToString()) &&
        BindOptionalStrategyEntityId(
            Statement,
            4,
            War.ObjectiveTargetEntityId) &&
        sqlite3_bind_int64(
            Statement,
            5,
            War.StartWorldTick) ==
            SQLITE_OK &&
        sqlite3_bind_int64(
            Statement,
            6,
            War.EndWorldTick) ==
            SQLITE_OK &&
        BindStrategyText(
            Statement,
            7,
            War.ResolutionJson.IsEmpty()
                ? TEXT("{}")
                : War.ResolutionJson) &&
        sqlite3_step(Statement) ==
            SQLITE_DONE;

    const bool bSucceeded = bExecuted && sqlite3_changes(Database) == 1;
    FString Error;
    if (!bSucceeded)
    {
        Error = bExecuted
            ? TEXT("War write conflicts with its recorded start, resolution or subordinate chronology.")
            : LastError(TEXT("Upsert war"));
    }

    sqlite3_finalize(Statement);

    if (!bSucceeded)
    {
        return Fail(Error);
    }

    sqlite3_stmt* Reset = nullptr;
    if (sqlite3_prepare_v2(
            Database,
            "DELETE FROM war_participants WHERE war_entity_id = ?;",
            -1,
            &Reset,
            nullptr) != SQLITE_OK)
    {
        return Fail(
            LastError(
                TEXT("Prepare war participant reset")));
    }

    const bool bReset =
        BindStrategyText(
            Reset,
            1,
            War.WarId.ToString()) &&
        sqlite3_step(Reset) ==
            SQLITE_DONE;

    const FString ResetError =
        bReset
            ? FString()
            : LastError(
                TEXT("Reset war participants"));

    sqlite3_finalize(Reset);

    if (!bReset)
    {
        return Fail(ResetError);
    }

    for (const FOGWarParticipant& Participant :
         War.Participants)
    {
        sqlite3_stmt* Insert = nullptr;
        const char* InsertSql =
            "INSERT INTO war_participants("
            "war_entity_id, faction_entity_id, side_index, primary_participant"
            ") SELECT ?1, ?2, ?3, ?4 WHERE ?5 = 0 OR EXISTS ("
            "SELECT 1 FROM factions f JOIN entities participant ON participant.id = f.faction_entity_id "
            "WHERE f.faction_entity_id = ?2 AND typeof(participant.created_world_tick) = 'integer' "
            "AND participant.created_world_tick BETWEEN 0 AND ?6);";

        if (sqlite3_prepare_v2(
                Database,
                InsertSql,
                -1,
                &Insert,
                nullptr) != SQLITE_OK)
        {
            return Fail(
                LastError(
                    TEXT("Prepare war participant insert")));
        }

        const bool bParticipantExecuted =
            BindStrategyText(
                Insert,
                1,
                War.WarId.ToString()) &&
            BindStrategyText(
                Insert,
                2,
                Participant.FactionId.ToString()) &&
            sqlite3_bind_int(
                Insert,
                3,
                Participant.SideIndex) ==
                SQLITE_OK &&
            sqlite3_bind_int(
                Insert,
                4,
                Participant.bPrimary ? 1 : 0) ==
                SQLITE_OK &&
            sqlite3_bind_int(Insert, 5, bWarFound ? 0 : 1) == SQLITE_OK &&
            sqlite3_bind_int64(Insert, 6, War.StartWorldTick) == SQLITE_OK &&
            sqlite3_step(Insert) ==
                SQLITE_DONE;
        const bool bInsert = bParticipantExecuted && sqlite3_changes(Database) == 1;

        const FString InsertError =
            bInsert
                ? FString()
                : (bParticipantExecuted ? TEXT("A founding War participant must exist by the declaration tick.") :
                    LastError(TEXT("Insert war participant")));

        sqlite3_finalize(Insert);

        if (!bInsert)
        {
            return Fail(InsertError);
        }
    }

    if (!CommitTransaction(OutError))
    {
        FString RollbackError;
        RollbackTransaction(
            RollbackError);
        return false;
    }

    return true;
}

bool FOGSQLiteWorldStore::TryReadWar(
    const FOGEntityId& WarId,
    bool& bOutFound,
    FOGWarRecord& OutWar,
    FString& OutError) const
{
    bOutFound = false;
    OutWar = FOGWarRecord();
    OutError.Reset();

    if (!WarId.IsValid())
    {
        OutError = TEXT("War ID is invalid.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT status, objective_type, objective_target_entity_id, "
        "start_world_tick, end_world_tick, resolution_json "
        "FROM wars WHERE war_entity_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare war read"));
        return false;
    }

    if (!BindStrategyText(
            Statement,
            1,
            WarId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind war read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(Statement);

    if (Step == SQLITE_ROW)
    {
        bOutFound = true;
        OutWar.WarId =
            WarId;
        OutWar.Status =
            static_cast<EOGWarStatus>(
                sqlite3_column_int(
                    Statement,
                    0));
        OutWar.ObjectiveType =
            FName(
                *StrategyColumnText(
                    Statement,
                    1));
        OutWar.ObjectiveTargetEntityId =
            ParseStrategyEntityId(
                StrategyColumnText(
                    Statement,
                    2));
        OutWar.StartWorldTick =
            sqlite3_column_int64(
                Statement,
                3);
        OutWar.EndWorldTick =
            sqlite3_column_int64(
                Statement,
                4);
        OutWar.ResolutionJson =
            StrategyColumnText(
                Statement,
                5);
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(
                TEXT("Read war"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);

    if (!bOutFound)
    {
        return true;
    }

    sqlite3_stmt* Participants = nullptr;
    const char* ParticipantSql =
        "SELECT faction_entity_id, side_index, primary_participant "
        "FROM war_participants "
        "WHERE war_entity_id = ? "
        "ORDER BY side_index, faction_entity_id;";

    if (sqlite3_prepare_v2(
            Database,
            ParticipantSql,
            -1,
            &Participants,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare war participants read"));
        return false;
    }

    if (!BindStrategyText(
            Participants,
            1,
            WarId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind war participants read"));
        sqlite3_finalize(Participants);
        return false;
    }

    while (true)
    {
        const int32 ParticipantStep =
            sqlite3_step(
                Participants);

        if (ParticipantStep == SQLITE_ROW)
        {
            FOGWarParticipant Participant;
            Participant.FactionId =
                ParseStrategyEntityId(
                    StrategyColumnText(
                        Participants,
                        0));
            Participant.SideIndex =
                sqlite3_column_int(
                    Participants,
                    1);
            Participant.bPrimary =
                sqlite3_column_int(
                    Participants,
                    2) != 0;

            if (!Participant.FactionId.IsValid())
            {
                OutError =
                    TEXT("Stored war participant ID is invalid.");
                sqlite3_finalize(Participants);
                return false;
            }

            OutWar.Participants.Add(
                MoveTemp(Participant));
            continue;
        }

        if (ParticipantStep == SQLITE_DONE)
        {
            break;
        }

        OutError =
            LastError(
                TEXT("Read war participants"));
        sqlite3_finalize(Participants);
        return false;
    }

    sqlite3_finalize(Participants);
    return true;
}
