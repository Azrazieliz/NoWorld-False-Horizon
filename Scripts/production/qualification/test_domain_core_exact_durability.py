"""Exercise the actual schema-15 DDL on SQLite; verify runtime wiring separately.
Native arithmetic/persistence/upgrade execution remains a native qualification.
"""
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence"

class DomainCoreExactDurabilityTests(unittest.TestCase):
    def test_native_and_sql_ddl_are_identical_and_preserve_legacy_rows(self):
        migration = ROOT / "Database/Migrations/0015_domain_core_exact_durability.sql"
        sql = migration.read_text(encoding="utf-8")
        sql = " ".join(line.strip() for line in sql.splitlines() if not line.startswith("--"))
        source = (STORE / "OGSQLiteWorldStore.cpp").read_text(encoding="utf-8")
        body = source.split("static const TCHAR* Migration0015Sql =", 1)[1].split(
            "static const FOGMigrationDefinition Migrations[]", 1)[0]
        native_sql = "".join(re.findall(r'TEXT\("([^"]*)"\)', body))
        self.assertEqual(sql.rstrip("; "), native_sql.rstrip("; "))
        with sqlite3.connect(":memory:") as db:
            db.execute("CREATE TABLE domain_cores(core_entity_id TEXT PRIMARY KEY, "
                       "durability_sig INTEGER, durability_exp INTEGER, "
                       "max_durability_sig INTEGER, max_durability_exp INTEGER)")
            db.execute("INSERT INTO domain_cores VALUES('old', 100000000, 7, 100000000, 7)")
            db.executescript(native_sql)
            self.assertEqual(db.execute("SELECT * FROM domain_cores").fetchone(),
                             ("old", 100000000, 7, 100000000, 7, "", ""))
            db.execute("UPDATE domain_cores SET durability_exact=?, max_durability_exact=? "
                       "WHERE core_entity_id='old'", ("100000000e7", "100000000e7"))
            self.assertEqual(db.execute("SELECT durability_exact, typeof(durability_exact) "
                                        "FROM domain_cores").fetchone(),
                             ("100000000e7", "text"))

    def test_authoritative_runtime_paths_are_wired_to_exact_codec(self):
        persistence = (STORE / "OGSQLiteWorldStore.Territory.cpp").read_text(encoding="utf-8")
        service = (ROOT / "Source/OfflineGame/Private/World/OGDomainCoreService.cpp").read_text(encoding="utf-8")
        core = (STORE / "OGSQLiteWorldStore.cpp").read_text(encoding="utf-8")
        self.assertIn("Store.MigrateDomainCoreDurability0015(Error)", core)
        self.assertIn("!ValidateDomainCoreDurability0015(OutError)", core)
        self.assertIn("Current.ToExactString()", persistence)
        self.assertIn("Maximum.ToExactString()", persistence)
        self.assertIn("TryParseExactString(TerritoryColumnText(Statement, 7), ExactCurrent)", persistence)
        self.assertIn("TryParseExactString(TerritoryColumnText(Statement, 8), ExactMaximum)", persistence)
        self.assertIn("TrySubtract(Core.CurrentDurability, Damage, Remaining)", service)
        self.assertNotIn("const FOGLargeNumber NegativeDamage", service)

if __name__ == "__main__":
    unittest.main()
