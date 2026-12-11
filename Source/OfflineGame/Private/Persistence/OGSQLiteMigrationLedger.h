#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGSQLiteExactInteger.h"

// Use identical admission for a read-only bootstrap probe and the live store.
// A wide or malformed version must never alias the runtime target on narrowing.
namespace OGSQLiteMigrationLedger
{
inline constexpr const char* ReadSql =
    "SELECT COUNT(*), COUNT(DISTINCT CASE WHEN typeof(version)='integer' THEN version END), "
    "COALESCE(MIN(version), 0), COALESCE(MAX(version), 0) FROM schema_migrations;";

inline bool TryReadVersion(sqlite3_stmt* Statement, int32& OutVersion)
{
    OutVersion = INDEX_NONE;
    for (int32 Column = 0; Column < 4; ++Column)
    {
        if (!OGSQLiteExactInteger::InRange(Statement, Column, 0, MAX_int32))
        {
            return false;
        }
    }

    const int64 Count = sqlite3_column_int64(Statement, 0);
    const int64 DistinctExact = sqlite3_column_int64(Statement, 1);
    const int64 Minimum = sqlite3_column_int64(Statement, 2);
    const int64 Maximum = sqlite3_column_int64(Statement, 3);
    if (DistinctExact != Count || Minimum != (Count == 0 ? 0 : 1) || Maximum != Count)
    {
        return false;
    }

    OutVersion = static_cast<int32>(Maximum);
    return true;
}
}
