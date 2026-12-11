"""Exercise the runtime's actual migration aggregate on historical and malformed SQLite ledgers."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

PERSISTENCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence"


class WorldMigrationLedgerTests(unittest.TestCase):
    def setUp(self):
        header = (PERSISTENCE / "OGSQLiteMigrationLedger.h").read_text(encoding="utf-8")
        declaration = header.split("ReadSql =", 1)[1].split("inline bool", 1)[0]
        self.query = "".join(
            json.loads(literal) for literal in re.findall(r'"[^"\n]*"', declaration)
        )
        self.assertIn("DistinctExact != Count", header)
        self.assertIn("Maximum != Count", header)
        self.assertIn("OGSQLiteExactInteger::InRange(Statement, Column, 0, MAX_int32)", header)
        for file in ("OGWorldBootstrap.cpp", "OGSQLiteWorldStore.cpp"):
            source = (PERSISTENCE / file).read_text(encoding="utf-8")
            self.assertIn("OGSQLiteMigrationLedger::ReadSql", source)
            self.assertIn("OGSQLiteMigrationLedger::TryReadVersion", source)
        self.assertIn(
            "if (CurrentVersion > LatestSchemaVersion())",
            (PERSISTENCE / "OGSQLiteWorldStore.cpp").read_text(encoding="utf-8"),
        )
        self.connection = sqlite3.connect(":memory:")
        self.addCleanup(self.connection.close)

    def stats(self, rows, ddl="CREATE TABLE schema_migrations (version INTEGER PRIMARY KEY)"):
        self.connection.execute("DROP TABLE IF EXISTS schema_migrations")
        self.connection.execute(ddl)
        self.connection.executemany("INSERT INTO schema_migrations VALUES (?)", ((v,) for v in rows))
        return self.connection.execute(self.query).fetchone()

    def test_exact_contiguous_historical_and_current_rows(self):
        for version in (0, 1, 7, 16, 17):
            with self.subTest(version=version):
                self.assertEqual(
                    self.stats(range(1, version + 1)),
                    (version, version, 0 if version == 0 else 1, version),
                )

    def test_future_version_never_aliases_current(self):
        exact = (1 << 32) + 16
        self.assertEqual(self.stats([exact]), (1, 1, exact, exact))
        self.assertGreater(exact, (1 << 31) - 1)
        self.assertEqual(exact & ((1 << 32) - 1), 16)

    def test_gapped_duplicate_and_wrong_storage_rows(self):
        self.assertEqual(self.stats([1, 3]), (2, 2, 1, 3))
        self.assertEqual(
            self.stats([1, 1, 3], "CREATE TABLE schema_migrations (version)"), (3, 2, 1, 3)
        )
        self.assertEqual(
            self.stats([1, 2.0], "CREATE TABLE schema_migrations (version)"), (2, 1, 1, 2.0)
        )
        self.assertEqual(
            self.stats([1, None], "CREATE TABLE schema_migrations (version)"), (2, 1, 1, 1)
        )


if __name__ == "__main__":
    unittest.main()
