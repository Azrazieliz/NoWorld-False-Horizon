"""Run the canonical physical placement SQL against the unchanged migration."""
import re
import sqlite3
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Items.cpp"
MIGRATION = ROOT / "Database/Migrations/0013_items_knowledge_characters.sql"


class InventoryPlacementAuthorityTests(unittest.TestCase):
    def setUp(self):
        cpp = STORE.read_text(encoding="utf-8").split("::UpsertContainerContent(", 1)[1]
        cpp = cpp.split("bool FOGSQLiteWorldStore::ListContainerContents", 1)[0]
        self.assertIn("sqlite3_changes(Database) == 1", cpp)
        literal = cpp.split("const char* Sql =", 1)[1].split('";', 1)[0] + '"'
        self.sql = "".join(re.findall(r'"([^"]*)"', literal))
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys = ON")
        self.db.execute("CREATE TABLE entities(id TEXT PRIMARY KEY)")
        inventory_ddl = MIGRATION.read_text(encoding="utf-8").split(
            "CREATE TABLE IF NOT EXISTS item_owner_affinity", 1)[0]
        self.db.executescript(inventory_ddl)
        self.db.executemany("INSERT INTO entities(id) VALUES(?)",
                            [(key,) for key in ("owner", "other", "bag", "second", "alien", "item", "loose")])
        self.db.executemany(
            "INSERT INTO inventory_containers(container_entity_id, owner_entity_id, container_type_content_id)"
            " VALUES (?, ?, 'test:bag')",
            [("bag", "owner"), ("second", "owner"), ("alien", "other")])
        self.db.executemany(
            "INSERT INTO item_instances(item_entity_id, definition_content_id, owner_entity_id) VALUES (?, 'test:item', ?)",
            [("item", "owner"), ("loose", None)])

    def test_denies_foreign_owner_unowned_and_double_placement_without_writing(self):
        for placement in [("alien", "item", 1), ("bag", "loose", 1), ("absent", "item", 1)]:
            self.assertEqual(self.db.execute(self.sql, placement).rowcount, 0)
        self.assertEqual(self.db.execute(self.sql, ("bag", "item", 5)).rowcount, 1)
        self.assertEqual(self.db.execute(self.sql, ("second", "item", 3)).rowcount, 0)
        self.assertEqual(self.db.execute("SELECT * FROM container_contents").fetchall(),
                         [("bag", "item", 5)])

    def test_equipped_identity_cannot_also_acquire_storage_placement(self):
        self.db.execute("INSERT INTO equipment_bindings(wearer_entity_id,slot_content_id,item_entity_id) "
                        "VALUES('owner','test:main','item')")
        self.assertEqual(self.db.execute(self.sql, ("bag", "item", 1)).rowcount, 0)
        self.db.execute("DELETE FROM equipment_bindings WHERE item_entity_id='item'")
        self.assertEqual(self.db.execute(self.sql, ("bag", "item", 1)).rowcount, 1)

    def test_same_location_quantity_update_and_explicit_relocation_preserve_one_row(self):
        self.assertEqual(self.db.execute(self.sql, ("bag", "item", 5)).rowcount, 1)
        largest = (1 << 63) - 1
        self.assertEqual(self.db.execute(self.sql, ("bag", "item", largest)).rowcount, 1)
        self.assertEqual(self.db.execute("SELECT amount FROM container_contents").fetchone(), (largest,))
        self.db.execute("DELETE FROM container_contents WHERE item_entity_id='item'")
        self.assertEqual(self.db.execute(self.sql, ("second", "item", largest)).rowcount, 1)
        self.assertEqual(self.db.execute("SELECT * FROM container_contents").fetchall(),
                         [("second", "item", largest)])


if __name__ == "__main__":
    unittest.main()
