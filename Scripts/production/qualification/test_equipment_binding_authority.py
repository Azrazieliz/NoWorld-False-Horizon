"""Exercise the actual canonical equipment binding statement."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Items.cpp"


class EquipmentBindingAuthorityTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        for path in sorted((ROOT / "Database/Migrations").glob("*.sql")):
            self.db.executescript(path.read_text(encoding="utf-8"))
        self.db.executemany("INSERT INTO entities(id,kind,created_world_tick) VALUES(?,?,0)",
                            [(x, "ruler") for x in ("ruler", "other")] +
                            [(x, "character_manifestation") for x in ("copy", "retired", "grand", "orphan")] +
                            [("wrong-kind", "npc")] +
                            [(x, "item") for x in ("held", "owned", "foreign", "personal", "orphan-item", "wrong-item")])
        self.db.executemany(
            "INSERT INTO character_manifestations(manifestation_entity_id, owning_ruler_entity_id, "
            "identity_content_id, active_version_content_id, lifecycle_state) VALUES(?,'ruler','char:id','char:version',?)",
            [("copy", "active"), ("retired", "converged"), ("grand", "Grand"), ("wrong-kind", "active")])
        self.db.executemany(
            "INSERT INTO item_instances(item_entity_id, definition_content_id, owner_entity_id) VALUES(?,'test:item',?)",
            [("held", "ruler"), ("owned", "copy"), ("foreign", "other"), ("personal", "retired"), ("orphan-item", "orphan"), ("wrong-item", "wrong-kind")])
        body = STORE.read_text(encoding="utf-8").split(
            "bool FOGSQLiteWorldStore::UpsertEquipmentBinding(", 1)[1]
        definition = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body, re.S).group(1)
        self.upsert = "".join(json.loads(value) for value in re.findall(r'"(?:[^"\\]|\\.)*"', definition))

    def bind(self, wearer, item, slot="test:main"):
        self.db.execute(self.upsert, (wearer, slot, item, "{}"))
        return self.db.execute("SELECT changes()").fetchone()[0]

    def test_body_and_canonical_entity_kind_must_agree(self):
        self.assertEqual(self.bind("orphan", "orphan-item"), 0)
        self.assertEqual(self.bind("wrong-kind", "wrong-item"), 0)
        self.assertEqual(self.bind("wrong-kind", "held"), 0)
        self.assertEqual(self.bind("other", "foreign"), 1)
        self.assertEqual(self.bind("copy", "owned"), 1)

    def test_exact_live_owner_and_unique_binding(self):
        self.assertEqual(self.bind("copy", "held"), 1)
        self.assertEqual(self.bind("copy", "held"), 1)
        self.assertEqual(self.bind("grand", "held"), 0)
        self.assertEqual(self.bind("copy", "held", "test:off"), 0)
        self.assertEqual(self.bind("copy", "foreign"), 0)
        self.assertEqual(self.bind("retired", "personal"), 0)
        self.assertEqual(self.bind("copy", "owned"), 1)
        self.assertEqual(self.bind("grand", "held"), 1)
        self.assertEqual(self.bind("other", "foreign"), 1)
        self.assertEqual(self.bind("ruler", "foreign"), 0)


if __name__ == "__main__":
    unittest.main()
