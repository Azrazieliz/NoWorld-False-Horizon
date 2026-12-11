"""Exercise the actual Convergence source writer against canonical migration tables."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Progression.cpp"


class ConvergenceSourceAuthorityTests(unittest.TestCase):
    def test_exact_owner_identity_source_and_retained_lineage(self):
        with sqlite3.connect(":memory:") as db:
            db.execute("PRAGMA foreign_keys=ON")
            for path in sorted((ROOT / "Database/Migrations").glob("*.sql")):
                db.executescript(path.read_text(encoding="utf-8"))
            copies = [("result", "ruler", "hero", 10, "grand"),
                      ("source", "ruler", "hero", 9, "active"),
                      ("other", "other_ruler", "hero", 9, "active"),
                      ("foreign", "ruler", "other_hero", 9, "active"),
                      ("later", "ruler", "hero", 11, "active"),
                      ("second", "ruler", "hero", 9, "active")]
            db.executemany("INSERT INTO entities(id,kind,created_world_tick) VALUES(?,?,0)",
                           [("ruler", "ruler"), ("other_ruler", "ruler"), ("merge", "character_convergence"),
                            ("merge2", "character_convergence")] + [(x[0], "character_manifestation") for x in copies])
            db.executemany("INSERT INTO character_manifestations(manifestation_entity_id,owning_ruler_entity_id,"
                           "identity_content_id,active_version_content_id,acquisition_world_tick,lifecycle_state) "
                           "VALUES(?,?,?,'version',?,?)", copies)
            db.executemany("INSERT INTO character_convergences(convergence_entity_id,identity_content_id,"
                           "result_manifestation_entity_id,rule_content_id,world_tick) VALUES(?,'hero','result',?,10)",
                           [("merge","rule"),("merge2","rule2")])
            store = STORE.read_text(encoding="utf-8")
            receipt = store.split("bool FOGSQLiteWorldStore::UpsertCharacterConvergence(", 1)[1].split(
                "\nbool FOGSQLiteWorldStore::", 1)[0]
            self.assertLess(receipt.index("TryReadEntity(Convergence.ConvergenceId"), receipt.index("!UpsertEntity("))
            self.assertIn("sqlite3_changes(Database) == 1", receipt)
            receipt_sql = re.search(r"const char\* Sql =\s*(.*?);\s*\n", receipt, re.S).group(1)
            receipt_write = "".join(json.loads(value) for value in re.findall(r'"(?:[^"\\]|\\.)*"', receipt_sql))
            db.execute("INSERT INTO entities(id,kind,created_world_tick) VALUES('merge3','character_convergence',10)")
            self.assertEqual(db.execute(receipt_write, ("merge3", "hero", "source", "new", 10, "{}")).rowcount, 0)
            self.assertEqual(db.execute(receipt_write, ("merge3", "other_hero", "result", "new", 10, "{}")).rowcount, 0)
            self.assertEqual(db.execute(receipt_write, ("merge3", "hero", "result", "new", 9, "{}")).rowcount, 0)
            self.assertEqual(db.execute(receipt_write, ("merge3", "hero", "result", "new", 10, "{}")).rowcount, 1)
            self.assertEqual(db.execute(receipt_write, ("merge", "hero", "result", "replacement", 20, "{}")).rowcount, 0)
            self.assertEqual(db.execute("SELECT rule_content_id, world_tick FROM character_convergences "
                                        "WHERE convergence_entity_id='merge'").fetchone(), ("rule", 10))
            body = store.split("bool FOGSQLiteWorldStore::UpsertCharacterConvergenceSource(", 1)[1]
            definition = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body, re.S).group(1)
            write = "".join(json.loads(value) for value in re.findall(r'"(?:[^"\\]|\\.)*"', definition))
            for invalid in ("result", "other", "foreign", "later"):
                self.assertEqual(db.execute(write, ("merge", invalid, "lineage_a", 0)).rowcount, 0)
            for subject in ("source", "result"):
                db.execute("UPDATE entities SET kind='npc' WHERE id=?", (subject,))
                self.assertEqual(db.execute(write, ("merge", "source", "lineage_a", 0)).rowcount, 0)
                db.execute("UPDATE entities SET kind='character_manifestation', created_world_tick=11 WHERE id=?", (subject,))
                self.assertEqual(db.execute(write, ("merge", "source", "lineage_a", 0)).rowcount, 0)
                db.execute("UPDATE entities SET created_world_tick=10 WHERE id=?", (subject,))
            db.execute("UPDATE character_manifestations SET acquisition_world_tick=11 WHERE manifestation_entity_id='result'")
            self.assertEqual(db.execute(write, ("merge", "source", "lineage_a", 0)).rowcount, 0)
            db.execute("UPDATE character_manifestations SET acquisition_world_tick=10 WHERE manifestation_entity_id='result'")
            self.assertEqual(db.execute(write, ("merge", "source", "lineage_a", 0)).rowcount, 1)
            self.assertEqual(db.execute(write, ("merge", "source", "rewritten", 1)).rowcount, 0)
            self.assertEqual(db.execute(write, ("merge2", "source", "lineage_b", 2)).rowcount, 0)
            self.assertEqual(db.execute(write, ("merge", "second", "lineage_a", 1)).rowcount, 0)
            self.assertEqual(db.execute(write, ("merge", "second", "lineage_b", 0)).rowcount, 0)
            self.assertEqual(db.execute(write, ("merge", "second", "lineage_b", 1)).rowcount, 1)
            self.assertEqual(db.execute("SELECT lineage_content_id,ordinal FROM character_convergence_sources "
                                        "WHERE source_manifestation_entity_id='source'").fetchone(), ("lineage_a", 0))


if __name__ == "__main__":
    unittest.main()
