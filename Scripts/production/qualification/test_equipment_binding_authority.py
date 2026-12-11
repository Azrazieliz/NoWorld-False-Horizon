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

    def test_stowed_stock_cannot_bind_without_exact_transactional_handoff(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGOwnedEquipmentService.cpp").read_text(encoding="utf-8")
        apply = src.split("bool FOGOwnedEquipmentService::Apply(", 1)[1]
        apply = apply.split("bool FOGOwnedEquipmentService::ProjectCombatUnit(", 1)[0]
        self.assertIn("Store.RollbackTransaction", apply)
        self.assertLess(apply.index("Store.DeleteContainerContentsForItem("),
                        apply.index("FOGInventoryEquipmentService(Store).EquipItem("))
        self.db.execute("INSERT INTO entities(id,kind,created_world_tick) VALUES('bag','inventory_container',0)")
        self.db.execute("INSERT INTO inventory_containers VALUES('bag','ruler','test:bag','{}')")
        for amount in (2, 1):
            self.db.execute("INSERT OR REPLACE INTO container_contents VALUES('bag','held',?)", (amount,))
            self.assertEqual(self.bind("copy", "held"), 0)
            self.assertEqual(self.db.execute("SELECT amount FROM container_contents").fetchone(), (amount,))
        self.db.execute("SAVEPOINT confirmed")
        self.db.execute("DELETE FROM container_contents WHERE item_entity_id='held'")
        self.assertEqual(self.bind("retired", "held"), 0)
        self.db.execute("ROLLBACK TO confirmed")
        self.assertEqual(self.db.execute("SELECT amount FROM container_contents").fetchone(), (1,))
        self.db.execute("DELETE FROM container_contents WHERE item_entity_id='held'")
        self.assertEqual(self.bind("copy", "held"), 1)
        self.db.execute("RELEASE confirmed")
        self.assertEqual(self.db.execute("SELECT amount FROM container_contents").fetchall(), [])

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
