"""Exercise exact item affinity writer SQL with all installed migration DDL."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Items.cpp"

def affinity_sql():
    body = STORE.read_text(encoding="utf-8").split(
        "bool FOGSQLiteWorldStore::UpsertItemOwnerAffinity(", 1)[1]
    definition = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body, re.S).group(1)
    return "".join(json.loads(value) for value in re.findall(r'"(?:[^"\\]|\\.)*"', definition))

class ExactItemAffinityChronologyTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        for path in sorted((ROOT / "Database/Migrations").glob("*.sql")):
            self.db.executescript(path.read_text(encoding="utf-8"))
        self.db.executemany("INSERT INTO entities(id,kind,created_world_tick) VALUES(?,?,0)",
                            [("item","item"),("owner","character"),("other","character")])
        self.db.execute("INSERT INTO item_instances(item_entity_id,definition_content_id,owner_entity_id) "
                        "VALUES('item','gear:model','owner')")
        self.sql = affinity_sql()

    def update(self, owner, value, milestone, tick, state="{}"):
        self.db.execute(self.sql, ("item", owner, value, milestone, tick, state))
        return self.db.execute("SELECT changes()").fetchone()[0]

    def read(self, owner="owner"):
        return self.db.execute("SELECT affinity_value,milestone_content_id,updated_world_tick,state_json "
                               "FROM item_owner_affinity WHERE owner_entity_id=?", (owner,)).fetchone()

    def test_exact_owner_chronology_preserves_legitimate_resets(self):
        large = (1 << 63) - 1
        self.assertEqual(self.update("owner", large, "gear:bond", large-1), 1)
        self.assertEqual(self.update("owner", 0, None, large-2), 0)
        self.assertEqual(self.read(), (large, "gear:bond", large-1, "{}"))
        self.assertEqual(self.update("other", 0, None, 1), 1)
        self.assertEqual(self.update("owner", 0, None, large-1), 1)
        self.assertEqual(self.update("owner", -2, None, large), 1)
        self.assertEqual(self.read(), (-2, None, large, "{}"))
        self.assertEqual(self.read("other"), (0, None, 1, "{}"))

    def test_malformed_retained_tick_cannot_be_silently_overwritten(self):
        self.assertEqual(self.update("owner", 350, "gear:bond", 20), 1)
        for bad_tick in ("not-a-time", 21.5, -1):
            self.db.execute("UPDATE item_owner_affinity SET updated_world_tick=?", (bad_tick,))
            self.assertEqual(self.update("owner", 0, None, 30), 0)
            self.assertEqual(self.read(), (350, "gear:bond", bad_tick, "{}"))


    def test_affinity_does_not_predate_item_or_historical_owner(self):
        born = 9007199254740993
        self.db.execute("UPDATE entities SET created_world_tick=4 WHERE id='item'")
        self.db.execute("UPDATE entities SET created_world_tick=? WHERE id='other'", (born,))
        self.assertEqual(self.update("owner", 12, None, 3), 0)
        self.assertEqual(self.update("other", 12, None, born - 1), 0)
        self.assertEqual(self.update("other", 12, None, born), 1)
        self.assertEqual(self.read("other"), (12, None, born, "{}"))

    def test_exact_value_cannot_be_repaired_by_overwriting_historical_affinity(self):
        self.assertEqual(self.update("owner", 10, None, 3), 1)
        self.db.execute("UPDATE item_owner_affinity SET affinity_value=10.75")
        self.assertEqual(self.update("owner", 11, None, 4), 0)
        self.assertEqual(self.read(), (10.75, None, 3, "{}"))


if __name__ == "__main__":
    unittest.main()
