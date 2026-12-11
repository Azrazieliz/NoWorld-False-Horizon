"""Exercise default Manifestation writes against the canonical acquisition and first-anchor evidence."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence"

def sql(file, method):
    body = (STORE / file).read_text(encoding="utf-8").split(
        "bool FOGSQLiteWorldStore::" + method + "(", 1)[1]
    definition = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body, re.S).group(1)
    return "".join(json.loads(value) for value in re.findall(r'"(?:[^"\\]|\\.)*"', definition))

class ManifestationAnchorAuthorityTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        for path in sorted((ROOT / "Database/Migrations").glob("*.sql")):
            self.db.executescript(path.read_text(encoding="utf-8"))
        self.db.executemany("INSERT INTO entities(id,kind,created_world_tick) VALUES(?,?,0)",
                            [("ruler", "ruler"), ("copy", "character_manifestation")])
        self.db.executemany("INSERT INTO entities(id,kind,created_world_tick) VALUES(?,?,0)",
                            [("claim", "territory_claim"), ("location", "location"), ("controlled", "territory")])
        self.db.execute("INSERT INTO locations(location_entity_id,kind) VALUES('location','region')")
        self.db.execute("INSERT INTO territories(territory_entity_id,root_location_entity_id) VALUES('controlled','location')")
        self.db.execute("INSERT INTO territory_claims(claim_entity_id,territory_entity_id,ruler_entity_id,"
                        "claim_kind,control_state,claim_start_world_tick,updated_world_tick) "
                        "VALUES('claim','controlled','ruler','control','effective',10,20)")
        self.upsert = sql("OGSQLiteWorldStore.Content.cpp", "UpsertCharacterManifestationRow")
        self.anchor = sql("OGSQLiteWorldStore.Manifestations.cpp", "SetManifestationAnchor")
        self.assertEqual(self.write(self.upsert, self.row()), 1)

    def write(self, query, params):
        self.db.execute(query, params)
        return self.db.execute("SELECT changes()").fetchone()[0]

    def row(self, territory=None, tick=None, level=1, acquired=10, ordinal=0,
            pull=None, reconstruct=False, lifecycle="active"):
        return ("copy", "ruler", "identity", "version", level, "MR", "{}", acquired, ordinal,
                pull, territory, tick, lifecycle, "", int(reconstruct))

    def read(self):
        return self.db.execute("SELECT world_mode_anchor_territory_id,world_mode_anchor_tick,level "
                               "FROM character_manifestations WHERE manifestation_entity_id = 'copy'").fetchone()

    def test_convergence_terminal_lifecycle_cannot_be_reactivated_or_relabeled(self):
        lifecycle = sql("OGSQLiteWorldStore.Manifestations.cpp", "SetManifestationLifecycle")
        self.assertEqual(self.write(lifecycle, ("converged", "copy")), 1)
        self.assertEqual(self.write(lifecycle, ("converged", "copy")), 1)
        for target in ("active", "grand", "archived"):
            self.assertEqual(self.write(lifecycle, (target, "copy")), 0)
            self.assertEqual(self.write(self.upsert, self.row(lifecycle=target)), 0)
        self.assertEqual(self.db.execute("SELECT lifecycle_state FROM character_manifestations").fetchone(),
                         ("converged",))

    def test_first_anchor_requires_exact_effective_owner_claim_as_of(self):
        self.assertEqual(self.write(self.anchor, ("controlled", 19, "copy")), 0)
        self.db.execute("UPDATE territory_claims SET control_state='disputed'")
        self.assertEqual(self.write(self.anchor, ("controlled", 20, "copy")), 0)
        self.db.execute("UPDATE territory_claims SET control_state='effective',ruler_entity_id='copy'")
        self.assertEqual(self.write(self.anchor, ("controlled", 20, "copy")), 0)
        self.db.execute("UPDATE territory_claims SET ruler_entity_id='ruler', effective_control_start_world_tick=21")
        self.assertEqual(self.write(self.anchor, ("controlled", 20, "copy")), 0)
        self.assertEqual(self.write(self.anchor, ("controlled", 21, "copy")), 1)

    def test_generic_writer_cannot_establish_first_anchor(self):
        self.assertEqual(self.write(self.upsert, self.row("controlled", 20, 2)), 0)
        self.assertEqual(self.read(), (None, None, 1))
        self.assertEqual(self.write(self.upsert, self.row(level=2)), 1)
        self.assertEqual(self.write(self.anchor, ("controlled", 20, "copy")), 1)
        self.assertEqual(self.read(), ("controlled", 20, 2))

    def test_generic_writer_cannot_erase_or_retime_existing_anchor(self):
        self.assertEqual(self.write(self.anchor, ("controlled", 20, "copy")), 1)
        for territory, tick in ((None,None), ("another",20), ("controlled",21)):
            self.assertEqual(self.write(self.upsert, self.row(territory, tick, 2)), 0)
            self.assertEqual(self.read(), ("controlled", 20, 1))
        self.assertEqual(self.write(self.upsert, self.row("controlled", 20, 3)), 1)
        self.assertEqual(self.read(), ("controlled", 20, 3))

    def test_acquisition_tuple_is_null_safe_and_immutable_during_runtime(self):
        for changes in ({"acquired": 9}, {"acquired": 11},
                        {"ordinal": 1}, {"pull": "fabricated"}):
            self.assertEqual(self.write(self.upsert, self.row(level=2, **changes)), 0)
        self.assertEqual(self.read(), (None, None, 1))
        self.assertEqual(self.write(self.upsert, self.row(level=2)), 1)

    def test_migration_may_restore_source_but_further_runtime_changes_are_refused(self):
        self.assertEqual(self.write(self.upsert, self.row(
            acquired=4, ordinal=7, pull="retained", reconstruct=True)), 1)
        self.assertEqual(self.write(self.upsert, self.row(acquired=4, ordinal=7)), 0)
        self.assertEqual(self.write(self.upsert, self.row(
            acquired=4, ordinal=7, pull="different")), 0)
        self.assertEqual(self.write(self.upsert, self.row(
            acquired=4, ordinal=7, pull="retained", level=3)), 1)
        evidence = self.db.execute(
            "SELECT acquisition_world_tick, acquisition_ordinal, origin_pull_event_id "
            "FROM character_manifestations").fetchone()
        self.assertEqual(evidence, (4, 7, "retained"))

if __name__ == "__main__":
    unittest.main()
