#pragma once

#include "sqlite/sqlite3.h"

/** SQLite integer affinity is not an integer storage guarantee. Validate the
 * actual storage class before conversion so REAL, TEXT and NULL cannot be
 * silently converted into authoritative counters, balances or deadlines. */
namespace OGSQLiteExactInteger
{
inline bool IsExact(sqlite3_stmt* Statement, int Column)
{
    return sqlite3_column_type(Statement, Column) == SQLITE_INTEGER;
}

inline bool InRange(sqlite3_stmt* Statement, int Column,
    sqlite3_int64 Minimum, sqlite3_int64 Maximum)
{
    if (!IsExact(Statement, Column))
        return false;
    const sqlite3_int64 Value = sqlite3_column_int64(Statement, Column);
    return Value >= Minimum && Value <= Maximum;
}
}
