"""Exercise the authoritative migration and writer SQL with independent SQLite."""
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence"
MIGRATIONS = ROOT / "Database/Migrations"
MIGRATION = MIGRATIONS / "0016_canonical_authority_history.sql"


def migration_sql():
    source = (STORE / "OGSQLiteWorldStore.cpp").read_text(encoding="utf-8")
    body = source.split("static const TCHAR* Migration0016Sql =", 1)[1].split(
        "static const TCHAR* Migration0017Sql =", 1)[0]
    return "".join(re.findall(r'TEXT\("([^"]*)"\)', body))


def writer_sql(file, method):
    source = (STORE / file).read_text(encoding="utf-8")
    body = source.split(f"bool FOGSQLiteWorldStore::{method}(", 1)[1].split(
        "const char* Sql =", 1)[1].split("if (sqlite3_prepare_v2", 1)[0]
    return "".join(re.findall(r'"([^"]*)"', body))


class CanonicalAuthorityHistoryTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys = ON")
        for path in sorted(MIGRATIONS.glob("*.sql")):
            if path.name < MIGRATION.name:
                self.db.executescript(path.read_text(encoding="utf-8"))

    def seed_entities(self, *entities):
        self.db.executemany("INSERT INTO entities(id, kind, created_world_tick) VALUES(?, 'test', 0)",
                            [(entity,) for entity in entities])

    def test_exact_unlock_recovery_retains_unwitnessed_legacy_history(self):
        source_sql = MIGRATION.read_text(encoding="utf-8")
        expected = " ".join(line.strip() for line in source_sql.splitlines()
                            if line.strip() and not line.startswith("--"))
        self.assertEqual(migration_sql().strip(), expected)
        self.seed_entities("overwritten", "grandfathered", "missing")
        self.db.executemany(
            "INSERT INTO ruler_gacha_access(ruler_entity_id, qualification_start_world_tick, "
            "unlocked_world_tick, permanently_unlocked, updated_world_tick) VALUES(?,?,?,?,?)",
            [("overwritten", 60, None, 0, 60), ("grandfathered", None, 5, 1, 8)])
        self.db.executemany(
            "INSERT INTO world_events(event_id,event_type,world_tick,primary_entity_id) VALUES(?, ?, ?, ?)",
            [("late", "gacha.permanently_unlocked", 30, "overwritten"),
             ("first", "Gacha.Permanently_Unlocked", 20, "overwritten"),
             ("only", "gacha.permanently_unlocked", 44, "missing"),
             ("later-pull", "gacha_pull", 41, "grandfathered")])
        self.db.executemany(
            "INSERT INTO ruler_sovereignty_state(ruler_entity_id, current_title, historical_peak_title, "
            "updated_world_tick) VALUES(?, ?, ?, ?)",
            [("overwritten", "Overlord", "ruler", 60), ("grandfathered", "none", "overlord", 8)])
        self.db.executescript(migration_sql())
        self.assertEqual(self.db.execute(
            "SELECT ruler_entity_id, qualification_start_world_tick, unlocked_world_tick, "
            "permanently_unlocked, updated_world_tick FROM ruler_gacha_access ORDER BY ruler_entity_id").fetchall(),
            [("grandfathered", None, 5, 1, 8), ("missing", None, 44, 1, 44),
             ("overwritten", None, 20, 1, 60)])
        self.assertEqual(self.db.execute(
            "SELECT historical_peak_title FROM ruler_sovereignty_state ORDER BY ruler_entity_id").fetchall(),
            [("overlord",), ("overlord",)])
        with self.assertRaisesRegex(sqlite3.IntegrityError, "original unlock tick"):
            self.db.execute("UPDATE ruler_gacha_access SET unlocked_world_tick = 19 WHERE ruler_entity_id='overwritten'")
        with self.assertRaisesRegex(sqlite3.IntegrityError, "Historical sovereignty peak"):
            self.db.execute("UPDATE ruler_sovereignty_state SET historical_peak_title='none'")

    def test_runtime_keeps_irreversible_history_and_rejects_stale_projections(self):
        self.db.executescript(migration_sql())
        self.seed_entities("ruler")
        gacha = writer_sql("OGSQLiteWorldStore.Sovereignty.cpp", "UpsertRulerGachaAccess")
        self.assertEqual(self.db.execute(gacha, ("ruler", 6, None, 34, 1, 34)).rowcount, 1)
        self.assertEqual(self.db.execute(gacha, ("ruler", None, None, None, 0, 35)).rowcount, 1)
        self.assertEqual(self.db.execute(gacha, ("ruler", 7, None, 9, 1, 36)).rowcount, 1)
        self.assertEqual(self.db.execute(gacha, ("ruler", 5, None, None, 0, 34)).rowcount, 0)
        self.assertEqual(self.db.execute("SELECT * FROM ruler_gacha_access").fetchone(),
                         ("ruler", 6, None, 34, 1, 36))

        sovereignty = writer_sql("OGSQLiteWorldStore.Sovereignty.cpp", "UpsertRulerSovereigntyState")
        self.assertEqual(self.db.execute(sovereignty, ("ruler", "overlord", "overlord", 4, 41, "{}", 41)).rowcount, 1)
        self.assertEqual(self.db.execute(sovereignty, ("ruler", "none", "none", None, None, "{}", 42)).rowcount, 1)
        self.assertEqual(self.db.execute(sovereignty, ("ruler", "ruler", "ruler", 3, 40, "{}", 40)).rowcount, 0)
        self.assertEqual(self.db.execute("SELECT * FROM ruler_sovereignty_state").fetchone(),
                         ("ruler", "none", "overlord", None, 41, "{}", 42))

    def test_war_scope_and_participation_chronology(self):
        self.seed_entities("warA", "warB", "front", "faction", "order")
        self.db.executemany("INSERT INTO wars(war_entity_id,status,objective_type,start_world_tick) VALUES(?,0,'hold',5)",
                            [("warA",), ("warB",)])
        self.db.execute("INSERT INTO factions(faction_entity_id,kind) VALUES('faction','faction')")
        self.db.execute("INSERT INTO war_fronts(front_entity_id,war_entity_id,state,start_world_tick) "
                        "VALUES('front','warA','active',6)")
        self.db.executescript(migration_sql())

        world = "OGSQLiteWorldStore.StrategyExpansion.cpp"
        objective = writer_sql(world, "UpsertWarObjective")
        with self.assertRaisesRegex(sqlite3.IntegrityError, "front must belong"):
            self.db.execute(objective, ("warB", "front", "objective", None, 10, "active", "{}"))
        with self.assertRaisesRegex(sqlite3.IntegrityError, "front must belong"):
            self.db.execute(objective, ("warA", "missing", "objective", None, 10, "active", "{}"))
        self.db.execute(objective, ("warA", "", "objective", None, 10, "active", "{}"))
        self.db.execute(objective, ("warA", "front", "objective", None, 10, "active", "{}"))
        with self.assertRaisesRegex(sqlite3.IntegrityError, "parent and start tick"):
            self.db.execute("UPDATE war_fronts SET war_entity_id='warB' WHERE front_entity_id='front'")
        with self.assertRaisesRegex(sqlite3.IntegrityError, "objective front must belong"):
            self.db.execute("UPDATE war_objectives SET war_entity_id='warB' WHERE front_entity_id='front'")

        order = writer_sql(world, "UpsertWarOrder")
        with self.assertRaisesRegex(sqlite3.IntegrityError, "order front must belong"):
            self.db.execute(order, ("order", "warB", "front", "faction", "faction", "hold", "{}", 6, "pending", "{}"))
        self.assertEqual(self.db.execute(order,
            ("order", "warA", "front", "faction", "faction", "hold", "{}", 6, "pending", "{}")).rowcount, 1)
        self.assertEqual(self.db.execute(order,
            ("order", "warA", "front", "faction", "faction", "overwrite", "{}", 6, "complete", "{}")).rowcount, 0)
        self.assertEqual(self.db.execute(order,
            ("order", "warA", "front", "faction", "faction", "hold", "{}", 6, "complete", "{}")).rowcount, 1)

        history = writer_sql(world, "UpsertWarParticipantHistory")
        self.assertEqual(self.db.execute(history, ("warA", "faction", 0, 4, None, None)).rowcount, 0)
        self.assertEqual(self.db.execute(history, ("warA", "faction", 0, 5, None, None)).rowcount, 1)
        self.assertEqual(self.db.execute(history, ("warA", "faction", 0, 6, None, None)).rowcount, 0)
        self.assertEqual(self.db.execute(history, ("warA", "faction", 1, 5, None, None)).rowcount, 0)
        self.assertEqual(self.db.execute(history, ("warA", "faction", 0, 5, 9, "withdrawal")).rowcount, 1)
        self.assertEqual(self.db.execute(history, ("warA", "faction", 0, 5, None, None)).rowcount, 0)
        self.assertEqual(self.db.execute(history, ("warA", "faction", 0, 9, None, None)).rowcount, 1)

        war = writer_sql("OGSQLiteWorldStore.Strategy.cpp", "UpsertWar")
        self.assertEqual(self.db.execute(war, ("warA", 1, "hold", None, 5, 6, "{}")).rowcount, 0)
        self.assertEqual(self.db.execute(war, ("warA", 1, "hold", None, 5, 10, "{}")).rowcount, 1)
        self.assertEqual(self.db.execute(war, ("warA", 0, "hold", None, 5, 0, "{}")).rowcount, 0)

    def test_claim_requires_existing_ruler_and_territory_at_start(self):
        self.seed_entities("claim", "territory", "region", "ruler")
        start = 2**53 + 1
        self.db.execute("UPDATE entities SET created_world_tick=? WHERE id='territory'", (start,))
        self.db.execute("UPDATE entities SET created_world_tick=? WHERE id='ruler'", (start + 1,))
        self.db.execute("INSERT INTO locations(location_entity_id,kind) VALUES('region','region')")
        self.db.execute("INSERT INTO territories(territory_entity_id,root_location_entity_id) VALUES('territory','region')")
        claim = writer_sql("OGSQLiteWorldStore.Sovereignty.cpp", "UpsertTerritoryClaim")

        def persist(begun, effective):
            return self.db.execute(claim, ("claim", "territory", "ruler", "control", "controlled", 9000,
                                          begun, effective, None, None, start + 2, "{}")).rowcount

        self.assertEqual(persist(start - 1, start + 2), 0)
        self.assertEqual(persist(start, start + 2), 0)
        self.assertEqual(persist(start + 1, start + 2), 1)
        self.assertEqual(self.db.execute("SELECT claim_start_world_tick FROM territory_claims").fetchone(),
                         (start + 1,))

    def test_claim_keeps_ownership_and_requires_new_continuity_after_loss(self):
        self.seed_entities("claim", "territory", "region", "ruler", "other-ruler")
        self.db.execute("INSERT INTO locations(location_entity_id,kind) VALUES('region','region')")
        self.db.execute("INSERT INTO territories(territory_entity_id,root_location_entity_id) VALUES('territory','region')")
        claim = writer_sql("OGSQLiteWorldStore.Sovereignty.cpp", "UpsertTerritoryClaim")

        def persist(ruler, state, effective, displaced, deadline, tick):
            return self.db.execute(claim, ("claim", "territory", ruler, "control", state, 9000, 3,
                                          effective, displaced, deadline, tick, "{}")).rowcount

        self.assertEqual(persist("ruler", "controlled", 3, None, None, 3), 1)
        self.assertEqual(persist("ruler", "displaced", 3, 5, 12, 5), 1)
        self.assertEqual(persist("ruler", "lost", 3, 5, 12, 13), 1)
        self.assertEqual(persist("ruler", "controlled", 3, None, None, 14), 0)
        self.assertEqual(persist("other-ruler", "controlled", 14, None, None, 14), 0)
        self.assertEqual(persist("ruler", "controlled", 14, None, None, 14), 1)
        self.assertEqual(persist("ruler", "lost", 3, 5, 12, 13), 0)
        self.assertEqual(self.db.execute("SELECT ruler_entity_id, control_state, claim_start_world_tick, "
                                         "effective_control_start_world_tick FROM territory_claims").fetchone(),
                         ("ruler", "controlled", 3, 14))
