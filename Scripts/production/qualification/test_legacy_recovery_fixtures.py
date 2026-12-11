"""Run native recovery fixture SQL against the embedded migration schema without Unreal."""

from contextlib import closing
import json
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"
STORE = SOURCE / "Persistence/OGSQLiteWorldStore.cpp"
FIXTURES = SOURCE / "Tests/OGRecoveryDiagnosticsTests.cpp"
STRINGS = re.compile(r'"(?:\\.|[^"\\])*"')


def literals(text):
    return "".join(json.loads(match.group()) for match in STRINGS.finditer(text))


class LegacyRecoveryFixtureTests(unittest.TestCase):
    def setUp(self):
        source = STORE.read_text(encoding="utf-8")
        self.schema = {
            int(number): literals(body)
            for number, body in re.findall(
                r"static const TCHAR\* Migration(\d{4})Sql\s*=\s*((?:TEXT\([^\n]*\)\s*)+);",
                source,
            )
        }
        self.assertEqual(list(self.schema), list(range(1, max(self.schema) + 1)))
        self.fixture = FIXTURES.read_text(encoding="utf-8")

    def runtime_schema(self, db, through):
        db.execute("PRAGMA foreign_keys=ON")
        db.execute("CREATE TABLE schema_migrations(version INTEGER PRIMARY KEY)")
        for version in range(1, through + 1):
            db.executescript(self.schema[version])
            db.execute("INSERT INTO schema_migrations VALUES (?)", (version,))
        db.commit()

    def core_schema(self, db):
        columns = db.execute("PRAGMA table_info(domain_cores)").fetchall()
        fk = db.execute("PRAGMA foreign_key_list(domain_cores)").fetchall()
        indexes = {
            (row[2], row[3], row[4], tuple(index[2] for index in db.execute(
                f"PRAGMA index_info({row[1]})"
            )))
            for row in db.execute("PRAGMA index_list(domain_cores)")
        }
        return columns, fk, indexes

    def test_domain_authority_schema_restored_and_round_trips(self):
        prefix = literals(self.fixture.split("LegacyDomainAndAuthorityFixtureSql[] =", 1)[1]
                          .split("bool ExecuteLegacyRecoveryFixtureSql(", 1)[0])
        with closing(sqlite3.connect(":memory:")) as latest, closing(sqlite3.connect(":memory:")) as historic:
            self.runtime_schema(latest, len(self.schema))
            self.runtime_schema(historic, 14)
            latest.executescript("PRAGMA foreign_keys=OFF; BEGIN;" + prefix + "COMMIT;")
            self.assertEqual(self.core_schema(latest), self.core_schema(historic))

            objects = lambda db: {
                (type_, name) for type_, name in db.execute(
                    "SELECT type, name FROM sqlite_master WHERE type IN ('trigger','index') "
                    "AND name NOT LIKE 'sqlite_%'"
                )
            }
            self.assertEqual(objects(latest), objects(historic))
            latest.executescript("PRAGMA foreign_keys=ON;")
            for version in range(15, len(self.schema) + 1):
                latest.executescript(self.schema[version])
            self.assertEqual(latest.execute("PRAGMA foreign_key_check").fetchall(), [])

    def test_every_historical_downgrade_removes_later_ddl_before_ledger_rewrite(self):
        calls = re.findall(
            r'ExecuteLegacyRecoveryFixtureSql\(\s*DatabasePath,((?:\s*"(?:\\.|[^"\\])*")+)\s*,',
            self.fixture,
        )
        self.assertGreaterEqual(len(calls), 10)
        self.assertEqual(len(calls), self.fixture.count("DELETE FROM schema_migrations WHERE version >= 15;"))
        self.assertIn("Result.TargetSchemaVersion, FOGSQLiteWorldStore::LatestSchemaVersion()", self.fixture)

        prefix = literals(self.fixture.split("LegacyDomainAndAuthorityFixtureSql[] =", 1)[1]
                          .split("bool ExecuteLegacyRecoveryFixtureSql(", 1)[0])
        source_versions = (8, 13, 6, 7, 8, 9, 10, 11, 12, 13)
        self.assertEqual(len(calls), len(source_versions))
        reports = STORE.with_name("OGSQLiteWorldStore.PackagesReports.cpp").read_text(encoding="utf-8")
        reports_validation = literals(reports.split("int32 InvalidReports = 0;", 1)[1]
                                      .split("InvalidReports,", 1)[0])
        for index, (script, expected_version) in enumerate(zip(calls, source_versions)):
            with self.subTest(version=expected_version), closing(sqlite3.connect(":memory:")) as db:
                self.runtime_schema(db, len(self.schema))
                db.executescript("PRAGMA foreign_keys=OFF;BEGIN;" + prefix + literals(script) + "COMMIT;")
                self.assertEqual(
                    db.execute("SELECT version FROM schema_migrations ORDER BY version").fetchall(),
                    [(version,) for version in range(1, expected_version + 1)],
                )
                db.execute("PRAGMA foreign_keys=ON")
                if index == 1:  # Deliberately malformed reports table.
                    db.executescript(self.schema[14])
                    with self.assertRaisesRegex(sqlite3.OperationalError, "no such column: category"):
                        db.execute(reports_validation)
                else:
                    for version in range(expected_version + 1, len(self.schema) + 1):
                        db.executescript(self.schema[version])
                    self.assertEqual(db.execute("PRAGMA foreign_key_check").fetchall(), [])


if __name__ == "__main__":
    unittest.main()
