"""Prove a replacement heart can coexist with retained Core history in SQLite."""
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
MIGRATIONS = ROOT / "Database" / "Migrations"
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.cpp"
DEPENDENTS = ("domain_core_aspects", "territory_domain_state", "domain_core_concepts", "domain_core_fusions", "domain_core_lineage")


class DomainCoreHistoryMigrationTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        for path in sorted(MIGRATIONS.glob("*.sql")):
            if path.name.startswith("0017"):
                continue
            self.db.executescript(path.read_text(encoding="utf-8"))
        self.db.executemany("INSERT INTO entities(id,kind) VALUES (?,?)", (
            ("location-a", "location"), ("location-b", "location"), ("territory-a", "territory"),
            ("territory-b", "territory"), ("ruler", "ruler"), ("historic-core", "domain_core"),
            ("active-core", "domain_core"), ("new-core", "domain_core"), ("extra-core", "domain_core"),
            ("fusion", "domain_core_fusion"), ("recovery-project", "project"),
        ))
        self.db.executemany("INSERT INTO locations(location_entity_id,kind) VALUES (?, 'region')",
                            (("location-a",), ("location-b",)))
        self.db.executemany("INSERT INTO territories(territory_entity_id,root_location_entity_id) VALUES (?,?)",
                            (("territory-a", "location-a"), ("territory-b", "location-b")))
        self.db.execute("INSERT INTO domain_cores VALUES "
                        "('historic-core','territory-a',NULL,3,100000000,0,100000000,0,'100000000e0','100000000e0'),"
                        "('active-core','territory-b','ruler',1,200000000,0,200000000,0,'200000000e0','200000000e0')")
        self.db.execute("INSERT INTO domain_core_aspects VALUES ('historic-core','core:stone',7)")
        self.db.execute("INSERT INTO territory_domain_state VALUES ('territory-b','active-core','functional',NULL,NULL,NULL,'{}')")
        self.db.execute("INSERT INTO domain_core_concepts VALUES ('active-core','core:stone',7,'historic-core',NULL,'{}')")
        self.db.execute("INSERT INTO domain_core_fusions VALUES "
                        "('fusion','active-core','active-core','historic-core',20,0,NULL,'integrated',41,'{}')")
        self.db.execute("INSERT INTO domain_core_lineage VALUES ('active-core','historic-core','fusion','absorbed')")
        self.db.commit()

    def migrate(self):
        migration = MIGRATIONS / "0017_domain_core_history.sql"
        sql = migration.read_text(encoding="utf-8")
        source = STORE.read_text(encoding="utf-8")
        const = source.split("static const TCHAR* Migration0017Sql =", 1)[1].split(
            "static const FOGMigrationDefinition Migrations[]", 1)[0]
        native_sql = "".join(re.findall(r'TEXT\("([^"]*)"\)', const))
        portable_sql = " ".join(line.strip() for line in sql.splitlines() if line.strip() and not line.lstrip().startswith("--"))
        self.assertEqual(portable_sql.strip(), native_sql.strip())
        self.db.executescript("BEGIN IMMEDIATE; " + native_sql + " COMMIT;")
        self.assertEqual(self.db.execute("PRAGMA foreign_keys").fetchone(), (1,))
        self.assertEqual(self.db.execute("SELECT name FROM sqlite_master WHERE name LIKE 'm0017_%'").fetchall(), [])
        self.assertEqual(self.db.execute("PRAGMA foreign_key_check").fetchall(), [])

    def create_core(self, entity, lifecycle):
        return self.db.execute("INSERT INTO domain_cores "
                               "(core_entity_id,territory_entity_id,lifecycle) VALUES (?,'territory-a',?)",
                               (entity,lifecycle))

    def test_preserves_each_dependent_row_and_allows_only_one_live_successor(self):
        before = {name: self.db.execute(f"SELECT * FROM {name}").fetchall()
                  for name in ("domain_cores", *DEPENDENTS)}
        self.migrate()
        for name, rows in before.items():
            with self.subTest(table=name):
                self.assertEqual(self.db.execute(f"SELECT * FROM {name}").fetchall(), rows)
        self.create_core("new-core", 1)
        with self.assertRaisesRegex(sqlite3.IntegrityError, "UNIQUE"):
            self.create_core("extra-core", 0)
        self.db.execute("UPDATE territory_domain_state SET active_core_entity_id = 'active-core' "
                        "WHERE territory_entity_id = 'territory-b'")
        self.assertEqual(self.db.execute("SELECT core_entity_id,lifecycle FROM domain_cores "
                                         "WHERE territory_entity_id='territory-a' ORDER BY lifecycle").fetchall(),
                         [("new-core", 1), ("historic-core", 3)])
        self.assertEqual(self.db.execute("PRAGMA foreign_key_check").fetchall(), [])
        with self.assertRaisesRegex(sqlite3.IntegrityError, "history cannot be deleted"):
            self.db.execute("DELETE FROM domain_cores WHERE core_entity_id='historic-core'")
        with self.assertRaisesRegex(sqlite3.IntegrityError, "history cannot be rewritten"):
            self.db.execute("UPDATE domain_cores SET lifecycle=2 WHERE core_entity_id='historic-core'")
        self.db.execute("UPDATE domain_cores SET lifecycle=2 WHERE core_entity_id='new-core'")
        self.create_core("extra-core", 1)
        self.assertEqual(self.db.execute("SELECT COUNT(*) FROM domain_cores "
                                         "WHERE territory_entity_id='territory-a'").fetchone(), (3,))


    def test_same_broken_core_can_only_return_through_completed_reconstitution(self):
        self.migrate()
        self.create_core("new-core", 2)
        awaken = "UPDATE domain_cores SET lifecycle=1 WHERE core_entity_id='new-core'"
        with self.assertRaisesRegex(sqlite3.IntegrityError, "history cannot be rewritten"):
            self.db.execute(awaken)
        self.db.execute("INSERT INTO projects VALUES "
                        "('recovery-project','ruler','location-a','core:reconstitution',1,21,30,0,'{}')")
        self.db.execute("INSERT INTO territory_domain_state VALUES "
                        "('territory-a',NULL,'reconstituting',20,21,'recovery-project','{}')")
        with self.assertRaisesRegex(sqlite3.IntegrityError, "history cannot be rewritten"):
            self.db.execute(awaken)
        self.db.execute("UPDATE projects SET status=2 WHERE project_entity_id='recovery-project'")
        self.assertEqual(self.db.execute(awaken).rowcount, 1)
        with self.assertRaisesRegex(sqlite3.IntegrityError, "history cannot be rewritten"):
            self.db.execute("UPDATE domain_cores SET lifecycle=1 WHERE core_entity_id='historic-core'")

    def test_rebuild_rollback_leaves_original_schema_and_dependents(self):
        # Force the final copy to fail without changing SQLite's FK behavior.
        # All staged table drops/recreation must remain transactional.
        migration = MIGRATIONS / "0017_domain_core_history.sql"
        sql = migration.read_text(encoding="utf-8")
        with self.assertRaises(sqlite3.IntegrityError):
            self.db.executescript("BEGIN IMMEDIATE; " + sql +
                                  "INSERT INTO domain_cores(core_entity_id,territory_entity_id,lifecycle) "
                                  "VALUES ('missing-entity','territory-a',1); COMMIT;")
        self.db.rollback()
        self.assertEqual(self.db.execute("SELECT source_core_entity_id FROM domain_core_lineage").fetchone(),
                         ("historic-core",))
        with self.assertRaisesRegex(sqlite3.IntegrityError, "UNIQUE"):
            self.create_core("new-core", 1)


if __name__ == "__main__":
    unittest.main()
