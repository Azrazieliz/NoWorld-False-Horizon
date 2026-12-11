"""Exercise the actual Rank writer against acquired, active canonical bodies."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Progression.cpp"


class RankOwnerAuthorityTests(unittest.TestCase):
    def test_exact_rank_ticks_and_owner_lifecycle(self):
        with sqlite3.connect(":memory:") as db:
            db.execute("PRAGMA foreign_keys=ON")
            for path in sorted((ROOT / "Database/Migrations").glob("*.sql")):
                db.executescript(path.read_text(encoding="utf-8"))
            db.executemany("INSERT INTO entities(id,kind,created_world_tick) VALUES(?,?,0)",
                           [("copy", "character_manifestation"), ("owner", "ruler")])
            exact = 2 ** 53 + 1
            body = STORE.read_text(encoding="utf-8").split(
                "bool FOGSQLiteWorldStore::UpsertEntityRankState(", 1)[1]
            definition = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body, re.S).group(1)
            write = "".join(json.loads(value) for value in re.findall(r'"(?:[^"\\]|\\.)*"', definition))
            learned = ("copy","rank:known",90,"rank:suppressed",2,"rank:peak",95,exact,"{}")
            self.assertEqual(db.execute(write, learned).rowcount, 0)
            db.execute("INSERT INTO character_manifestations(manifestation_entity_id,owning_ruler_entity_id,"
                       "identity_content_id,active_version_content_id,acquisition_world_tick) "
                       "VALUES('copy','owner','identity','version',?)", (exact,))
            self.assertEqual(db.execute(write, (*learned[:7], exact - 1, "{}")).rowcount, 0)
            db.execute("UPDATE entities SET created_world_tick=? WHERE id='copy'", (exact + 1,))
            self.assertEqual(db.execute(write, learned).rowcount, 0)
            db.execute("UPDATE entities SET created_world_tick=? WHERE id='copy'", (exact,))
            self.assertEqual(db.execute(write, learned).rowcount, 1)
            restored = ("copy","rank:known",90,None,None,"rank:peak",95,exact+1,"{}")
            self.assertEqual(db.execute(write, restored).rowcount, 1)
            self.assertEqual(db.execute(write, learned).rowcount, 0)
            db.execute("UPDATE character_manifestations SET lifecycle_state='converged'")
            self.assertEqual(db.execute(write, (*learned[:7], exact + 2, "{}")).rowcount, 0)
            for bad_tick in (exact + 1, -1, "unproved", 1.5):
                db.execute("UPDATE entities SET created_world_tick=? WHERE id='owner'", (bad_tick,))
                self.assertEqual(db.execute(write, ("owner",*learned[1:])).rowcount, 0)
            db.execute("UPDATE entities SET created_world_tick=? WHERE id='owner'", (exact,))
            self.assertEqual(db.execute(write, ("owner",*learned[1:])).rowcount, 1)
            self.assertEqual(db.execute("SELECT attained_level,effective_level,peak_level,updated_world_tick "
                                        "FROM entity_rank_state WHERE entity_id='copy'").fetchone(),
                             (90,None,95,exact+1))


if __name__ == "__main__":
    unittest.main()
