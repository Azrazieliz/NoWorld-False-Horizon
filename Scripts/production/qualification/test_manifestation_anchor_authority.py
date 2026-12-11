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
            pull=None, reconstruct=False, lifecycle="active", version="version", authored_version=False):
        return ("copy", "ruler", "identity", version, level, "MR", "{}", acquired, ordinal,
                pull, territory, tick, lifecycle, "", int(reconstruct), int(authored_version))

    def read(self):
        return self.db.execute("SELECT world_mode_anchor_territory_id,world_mode_anchor_tick,level "
                               "FROM character_manifestations WHERE manifestation_entity_id = 'copy'").fetchone()

    def test_existing_acquisition_owner_is_not_mutable_metadata(self):
        self.db.execute("INSERT INTO entities(id,kind,created_world_tick) VALUES('buyer','ruler',0)")
        replacement = list(self.row(level=2, version="other", authored_version=True))
        replacement[1] = "buyer"
        self.assertEqual(self.write(self.upsert, replacement), 0)
        replacement[15] = 0
        self.assertEqual(self.write(self.upsert, replacement), 0)
        self.assertEqual(self.db.execute("SELECT owning_ruler_entity_id, active_version_content_id, level "
                                         "FROM character_manifestations").fetchone(), ("ruler", "version", 1))
        replacement[14] = 1  # Established private legacy reconstruction is not an ordinary write.
        self.assertEqual(self.write(self.upsert, replacement), 1)

    def test_existing_version_is_writable_only_by_its_owned_authored_writer(self):
        self.assertEqual(self.write(self.upsert, self.row(version="other")), 0)
        self.assertEqual(self.write(self.upsert, self.row(level=2)), 1)
        self.assertEqual(self.write(self.upsert, self.row(level=2, version="other", authored_version=True)), 1)
        self.assertEqual(self.write(self.upsert, self.row(level=3)), 0)
        self.assertEqual(self.write(self.upsert, self.row(level=3, version="other")), 1)
        self.assertEqual(self.db.execute("SELECT active_version_content_id,level FROM character_manifestations").fetchone(),
                         ("other", 3))

    def test_shared_body_decoder_consumes_exact_acquisition_and_anchor_types(self):
        read_sql = sql("OGSQLiteWorldStore.Content.cpp", "TryReadCharacterManifestation")
        source = (STORE / "OGSQLiteWorldStore.Content.cpp").read_text(encoding="utf-8").split(
            "bool FOGSQLiteWorldStore::TryReadCharacterManifestation(", 1)[1]
        roster = (STORE / "OGSQLiteWorldStore.Manifestations.cpp").read_text(encoding="utf-8")
        for column in (6, 7, 10):
            guard = f"OGSQLiteExactInteger::InRange(Statement, {column}, 0, MAX_int64)"
            self.assertLess(source.index(guard), source.index("bOutFound = true"))
        self.assertIn("sqlite3_column_type(Statement, 10) != SQLITE_NULL", source)
        for method in ("ListCharacterManifestationsByOwner(", "ListCharacterManifestationsByOwnerAndIdentity("):
            self.assertIn("TryReadCharacterManifestation(", roster.split(
                "bool FOGSQLiteWorldStore::" + method, 1)[1].split("\nbool FOGSQLiteWorldStore::", 1)[0])
        exact = 2 ** 53 + 1
        self.db.execute("UPDATE character_manifestations SET acquisition_world_tick=?, acquisition_ordinal=?",
                        (exact, exact + 1))
        actual = self.db.execute(read_sql, ("copy",)).fetchone()
        self.assertEqual((actual[6], actual[7], actual[10]), (exact, exact + 1, None))
        self.db.execute("UPDATE character_manifestations SET acquisition_world_tick='unknown', "
                        "acquisition_ordinal=1.5, world_mode_anchor_tick=-1")
        malformed = self.db.execute(read_sql, ("copy",)).fetchone()
        self.assertEqual((malformed[6], malformed[7], malformed[10]), ("unknown", 1.5, -1))

    def test_convergence_terminal_lifecycle_cannot_be_reactivated_or_relabeled(self):
        lifecycle = sql("OGSQLiteWorldStore.Manifestations.cpp", "SetManifestationLifecycle")
        self.assertEqual(self.write(lifecycle, ("converged", "copy")), 0)
        self.assertEqual(self.write(self.upsert, self.row(lifecycle="converged")), 0)
        self.db.executemany("INSERT INTO entities(id,kind,created_world_tick) VALUES(?,?,10)",
                            [("grand", "character_manifestation"), ("fusion", "character_convergence")])
        self.db.execute("INSERT INTO character_manifestations(manifestation_entity_id,owning_ruler_entity_id,"
                        "identity_content_id,active_version_content_id,acquisition_world_tick,lifecycle_state) "
                        "VALUES('grand','ruler','identity','version',10,'grand')")
        self.db.execute("INSERT INTO character_convergences(convergence_entity_id,identity_content_id,"
                        "result_manifestation_entity_id,rule_content_id,world_tick) "
                        "VALUES('fusion','identity','grand','rule',10)")
        source_write = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertCharacterConvergenceSource")
        self.assertEqual(self.write(source_write, ("fusion", "copy", "lineage", 0)), 1)
        self.assertEqual(self.write(self.upsert, self.row(lifecycle="converged")), 0)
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
