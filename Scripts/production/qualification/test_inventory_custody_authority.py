"""Exercise actual native store SQL and migration DDL without running Unreal."""
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Items.cpp"
BOOTSTRAP = ROOT / "Database/Migrations/0001_bootstrap.sql"
MIGRATION = ROOT / "Database/Migrations/0013_items_knowledge_characters.sql"
TRANSFER = ROOT / "Source/OfflineGame/Private/World/OGInventoryEquipmentService.cpp"


def function_source(text, name):
    return text.split("FOGSQLiteWorldStore::" + name + "(", 1)[1].split(
        "\nbool FOGSQLiteWorldStore::", 1)[0]


def statement(body, variable):
    marker = "const char* " + variable + " ="
    if marker not in body:
        return None
    literal = body.split(marker, 1)[1].split('";', 1)[0] + '"'
    return "".join(re.findall(r'"([^"]*)"', literal))


class ItemCustodyAuthorityTests(unittest.TestCase):
    def setUp(self):
        cpp = STORE.read_text(encoding="utf-8")
        self.item = function_source(cpp, "UpsertItemInstance")
        self.container = function_source(cpp, "UpsertInventoryContainer")
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        self.db.executescript(BOOTSTRAP.read_text(encoding="utf-8"))
        ddl = MIGRATION.read_text(encoding="utf-8").split(
            "CREATE TABLE IF NOT EXISTS item_owner_affinity", 1)[0]
        self.db.executescript(ddl)
        self.db.executemany("INSERT INTO entities(id,kind,created_world_tick) VALUES(?,?,0)",
                            [("owner", "character"), ("buyer", "character"),
                             ("bag", "inventory_container"), ("item", "item")])
        self.assertTrue(self.raw_item("owner"))
        self.assertTrue(self.raw_container("owner"))
        self.db.execute("INSERT INTO container_contents VALUES('bag', 'item', 5)")

    def raw(self, body, args, owner_parameter_index):
        # The original genuinely attempted the unguarded write; exercising it
        # records a real behavioral red rather than a missing-token assertion.
        sql = statement(body, "CustodySql")
        if sql and self.db.execute(sql, (args[0], args[owner_parameter_index])).fetchone()[0]:
            return False
        return self.db.execute(statement(body, "Sql"), args).rowcount == 1

    def raw_item(self, new_owner):
        return self.raw(self.item, ("item", "test:item", new_owner, None, None, "{}", "{}", "{}", 0), 2)

    def raw_container(self, new_owner):
        return self.raw(self.container, ("bag", new_owner, "test:bag", "{}"), 1)

    def test_owner_rewrite_rejects_stowed_and_equipped_without_discarding_history(self):
        self.assertTrue(self.raw_item("owner"))
        self.assertFalse(self.raw_item("buyer"))
        self.assertFalse(self.raw_item(None))
        self.assertEqual(self.db.execute("SELECT owner_entity_id FROM item_instances").fetchone(), ("owner",))
        self.assertEqual(self.db.execute("SELECT amount FROM container_contents").fetchone(), (5,))
        self.db.execute("DELETE FROM container_contents WHERE item_entity_id='item'")
        self.db.execute("INSERT INTO equipment_bindings VALUES('owner', 'hand', 'item', '{}')")
        self.assertFalse(self.raw_item("buyer"))
        self.assertEqual(self.db.execute("SELECT item_entity_id FROM equipment_bindings").fetchone(), ("item",))
        self.db.execute("DELETE FROM equipment_bindings WHERE item_entity_id='item'")
        self.assertTrue(self.raw_item("buyer"))
        self.assertEqual(self.db.execute("SELECT owner_entity_id FROM item_instances").fetchone(), ("buyer",))

    def test_occupied_compartment_owner_cannot_change_independently(self):
        self.assertTrue(self.raw_container("owner"))
        self.assertFalse(self.raw_container("buyer"))
        self.assertEqual(self.db.execute("SELECT owner_entity_id FROM inventory_containers").fetchone(), ("owner",))
        self.assertEqual(self.db.execute("SELECT amount FROM container_contents").fetchone(), (5,))
        self.db.execute("DELETE FROM container_contents WHERE container_entity_id='bag'")
        self.assertTrue(self.raw_container("buyer"))
        self.assertEqual(self.db.execute("SELECT owner_entity_id FROM inventory_containers").fetchone(), ("buyer",))

    def test_guards_precede_entity_metadata_write_and_genuine_transfer_detaches(self):
        for body in (self.item, self.container):
            self.assertLess(body.index("if (bCustodyConflict)"), body.index("if (!UpsertEntity("))
        transfer = TRANSFER.read_text(encoding="utf-8").split("::TransferItem(", 1)[1]
        write = transfer.index("!Store.UpsertItemInstance(")
        self.assertLess(transfer.index("!Store.DeleteEquipmentBindingsForItem("), write)
        self.assertLess(transfer.index("!Store.DeleteContainerContentsForItem("), write)


if __name__ == "__main__":
    unittest.main()
