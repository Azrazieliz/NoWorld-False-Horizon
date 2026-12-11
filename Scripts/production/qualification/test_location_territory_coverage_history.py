"""Portable SQLite tests against the actual 0020 scope/coverage writer and reader."""
import ast
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
PERSISTENCE = ROOT / "Source/OfflineGame/Private/Persistence"
MIGRATIONS = ROOT / "Database/Migrations"

def sql(text):
    return "".join(ast.literal_eval(s) for s in re.findall(r'"[^"\n]*"', text))


class CoverageTimeline(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        for path in sorted(MIGRATIONS.glob("*.sql")):
            if path.name.startswith("0020"):
                self.ddl = path.read_text()
                break
            self.db.executescript(path.read_text())
        self.db.executemany("INSERT INTO entities(id,kind,created_world_tick) VALUES (?,?,?)",
                            [(key, kind, 0) for key, kind in (("l","location"),("u","location"),
                            ("owner","ruler"),("rival","ruler"),("t","territory"),("late","territory"),
                            ("claim","territory_claim"),("other","territory_claim"))])
        self.db.execute("INSERT INTO locations(location_entity_id,kind) VALUES ('l','region'),('u','region')")
        self.db.execute("INSERT INTO territories(territory_entity_id,root_location_entity_id) VALUES ('t','l'),('late','u')")
        self.db.executemany("INSERT INTO territory_claims(claim_entity_id,territory_entity_id,ruler_entity_id,"
                            "claim_kind,control_state,claim_start_world_tick,updated_world_tick) "
                            "VALUES (?,?,?,'control','controlled',0,0)",
                            [("claim","t","owner"),("other","late","rival")])
        self.db.execute("INSERT INTO location_territories(location_entity_id,territory_entity_id,coverage_bps) "
                        "VALUES ('l','t',3000)")
        self.db.executescript(self.ddl)
        source = (PERSISTENCE / "OGSQLiteWorldStore.Sovereignty.cpp").read_text()
        self.writer = sql(source.split("::WriteLocationTerritoryCoverage(",1)[1].split("const char* Sql =",1)[1]
                          .split("if (sqlite3_prepare_v2",1)[0])
        reader = source.split("::ListActiveClaimsForLocation(",1)[1]
        self.reader = sql(reader.split("ReadClaimIds(",1)[1].split("{LocationId.ToString(),",1)[0])
        self.unknown = sql(reader.split("if (!ReadClaimIds(Database,",1)[1].split("{LocationId.ToString(),",1)[0])
        self.validate = sql(source.split("::ValidateLocationTerritoryCoverage0020(",1)[1].split("const char* Sql =",1)[1]
                            .split("sqlite3_stmt*",1)[0])

    def write(self, territory, tick, coverage, kind="contained", origin=2, site="l"):
        return self.db.execute(self.writer, (site, territory, kind, coverage, tick, origin)).rowcount

    def observe(self, tick):
        return [r[0] for r in self.db.execute(self.reader, ("l", str(tick)))]

    def unproven(self, tick):
        return [r[0] for r in self.db.execute(self.unknown, ("l", str(tick)))]

    def test_exact_published_suffix_and_legacy_unknown_prefix(self):
        tick = 2**53 + 1
        self.assertEqual(self.db.execute("SELECT COUNT(*) FROM location_territory_coverage_history").fetchone(), (0,))
        self.assertEqual(self.observe(1), ["claim"])
        self.assertEqual(self.write("t", None, 3000), 1)
        self.assertEqual(self.write("t", None, 0), 0)
        self.assertEqual(self.write("t", tick, 0), 1)
        self.assertEqual(self.unproven(tick - 1), ["t"])
        self.assertEqual(self.observe(tick), [])
        self.assertEqual(self.unproven(tick), [])
        self.assertEqual(self.write("t", tick+10, 3000), 1)
        self.assertEqual(self.observe(tick+9), [])
        self.assertEqual(self.observe(tick+10), ["claim"])
        self.assertEqual(self.write("t", tick+9, 0), 0)
        self.assertEqual(self.write("t", tick+11, 3000), 1)
        self.assertEqual(self.db.execute("SELECT effective_world_tick FROM location_territory_coverage_history "
                                         "ORDER BY effective_world_tick").fetchall(), [(tick,), (tick+10,)])
        self.assertEqual(self.db.execute(self.validate).fetchone(), (1,))

    def test_later_positive_coverage_cannot_qualify_historical_place(self):
        self.db.execute("UPDATE entities SET created_world_tick=4 WHERE id='late'")
        self.assertEqual(self.write("late", None, 1000), 0)
        self.assertEqual(self.write("late", 3, 1000), 0)
        self.assertEqual(self.write("late", 5, 1000), 1)
        self.assertEqual(self.observe(4), ["claim"])
        self.assertEqual(self.unproven(4), [])
        self.assertEqual(self.observe(5), ["claim","other"])
        self.assertEqual(self.write("late", 6, 0), 1)
        self.assertEqual(self.observe(5), ["claim","other"])
        self.assertEqual(self.observe(6), ["claim"])
        self.db.execute("DELETE FROM location_territory_coverage_history WHERE territory_entity_id='late'")
        self.assertEqual(self.db.execute(self.validate).fetchone(), (0,))

    def test_legacy_reobservation_proves_only_its_observed_suffix(self):
        self.assertEqual(self.write("t", 3, 3000), 1)
        self.assertEqual(self.unproven(2), ["t"])
        self.assertEqual(self.unproven(3), [])
        self.assertEqual(self.observe(3), ["claim"])
        self.assertEqual(self.write("t", 5, 0), 1)
        self.assertEqual(self.observe(4), ["claim"])
        self.assertEqual(self.observe(5), [])

    def test_coverage_write_and_snapshot_rollback_together(self):
        self.db.execute("SAVEPOINT outer_gameplay")
        self.assertEqual(self.write("t", 3, 0), 1)
        self.assertEqual(self.observe(3), [])
        self.db.execute("ROLLBACK TO outer_gameplay")
        self.db.execute("RELEASE outer_gameplay")
        self.assertEqual(self.observe(3), ["claim"])
        self.assertEqual(self.unproven(2), [])
        self.assertEqual(self.db.execute("SELECT COUNT(*) FROM location_territory_coverage_history").fetchone(), (0,))

    def test_reparent_retires_confirmed_root_coverage_but_not_independent_or_imported(self):
        # The typed writer marks only actual root publications as derived.
        self.assertEqual(self.write("late", 3, 10000, origin=1), 1)
        self.assertEqual(self.observe(3), ["claim", "other"])
        self.assertEqual(self.write("late", 5, 0, origin=1), 1)
        self.assertEqual(self.observe(4), ["claim", "other"])
        self.assertEqual(self.observe(5), ["claim"])
        self.assertEqual(self.write("late", 6, 10000, origin=1, site="u"), 1)
        self.assertEqual(self.write("late", 7, 10000, site="u"), 1)
        self.assertEqual(self.write("late", 8, 0, origin=1, site="u"), 0)
        self.assertEqual(self.write("t", 9, 0, origin=1), 0)
        self.assertEqual(self.db.execute("SELECT coverage_origin, coverage_observed_world_tick "
                                         "FROM location_territories WHERE location_entity_id='u'").fetchone(), (2,7))
        root = (PERSISTENCE / "OGSQLiteWorldStore.Territory.cpp").read_text().split("::UpsertTerritory(", 1)[1]
        root = root.split("::TryReadTerritory(", 1)[0]
        self.assertIn("bPriorFound && Prior.RootLocationId != Territory.RootLocationId", root)
        self.assertIn("bOriginFound && (Origin == 0", root)
        self.assertIn("if (bOriginFound && Origin == 1)", root)
        self.assertIn("OldRoot.CoverageBps = 0;", root)
        self.assertLess(root.index("WriteLocationTerritoryCoverage(OldRoot"), root.index("CommitTransaction(OutError)"))

    def test_native_migration_contains_the_same_ddl(self):
        native = (PERSISTENCE / "OGSQLiteWorldStore.cpp").read_text()
        embedded = sql(native.split("Migration0020Sql =",1)[1].split("static const FOGMigrationDefinition",1)[0])
        portable = " ".join(line.strip() for line in self.ddl.splitlines()
                            if line.strip() and not line.startswith("--"))
        self.assertEqual(embedded.strip(), portable)
