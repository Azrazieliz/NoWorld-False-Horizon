"""Portable SQLite tests of exact equipped inventory projection."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class EquipmentOwnerSnapshot(unittest.TestCase):
    def test_equipment_list_reads_complete_rows_for_the_same_sqlite_view(self):
        cpp = (SOURCE / "Persistence/OGSQLiteWorldStore.Items.cpp").read_text()
        listing = cpp.split("::ListEquipmentBindings(", 1)[1].split("::DeleteEquipmentBindingsForItem(", 1)[0]
        self.assertNotIn("TryReadEquipmentBinding(", listing)
        self.assertIn("Binding.ItemId = ParseItemEntity(ItemColumnText(Statement, 1))", listing)
        query = listing.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        sql = "".join(json.loads(chunk) for chunk in re.findall(r'"[^"]+"', query))
        with sqlite3.connect(":memory:") as db:
            db.executescript(
                "CREATE TABLE equipment_bindings(wearer_entity_id TEXT,slot_content_id TEXT,item_entity_id TEXT,state_json TEXT);"
                "INSERT INTO equipment_bindings VALUES ('copy','glove','2','{}'), "
                "('copy','boot','1','{}'),('other','boot','3','{}');"
            )
            self.assertEqual(db.execute(sql, ("copy",)).fetchall(),
                             [("boot", "1", "{}"), ("glove", "2", "{}")])

    def test_player_inventory_combined_projection_proves_same_committed_scope(self):
        owned = (SOURCE / "World/OGOwnedEquipmentService.cpp").read_text()
        combined = owned.split("::ReadInventory(", 1)[1].split("::Preview(", 1)[0]
        self.assertLess(combined.index("TryGetCanonicalReadStamp(Before)"), combined.index("ValidateRuler("))
        self.assertLess(combined.index("TryGetCanonicalReadStamp(After)"), combined.index("Out = MoveTemp(Snapshot)"))
        self.assertIn("After != Before", combined)
        self.assertIn("!Seen.Contains(Binding.ItemId)", combined)
