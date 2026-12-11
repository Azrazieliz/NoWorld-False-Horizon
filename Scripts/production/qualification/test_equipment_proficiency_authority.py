"""Exercise exact stored proficiency SQL without invoking Unreal."""
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Items.cpp"
ACTION = ROOT / "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp"
DDL = ROOT / "Database/Migrations/0013_items_knowledge_characters.sql"


class EquipmentProficiencyAuthorityTests(unittest.TestCase):
    def setUp(self):
        cpp = STORE.read_text(encoding="utf-8")
        self.write, self.read = cpp.split("::UpsertEquipmentProficiency(", 1)[1].split(
            "::TryReadEquipmentProficiency(", 1)
        literal = self.write.split("const char* Sql =", 1)[1].split('";', 1)[0] + '"'
        self.sql = "".join(re.findall(r'"([^"]*)"', literal))
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        self.db.execute("CREATE TABLE entities(id TEXT PRIMARY KEY, created_world_tick INTEGER)")
        self.db.execute("INSERT INTO entities(id, created_world_tick) VALUES('wearer',0)")
        ddl = "CREATE TABLE IF NOT EXISTS entity_equipment_proficiency (" + (
            DDL.read_text(encoding="utf-8").split(
                "CREATE TABLE IF NOT EXISTS entity_equipment_proficiency (", 1)[1].split(";", 1)[0])
        self.db.execute(ddl)

    def put(self, value, tick):
        return self.db.execute(self.sql, ("wearer", "test:skill", value, "test:grade", tick, "{}")).rowcount

    def test_exact_value_same_tick_and_future_change_without_backdating(self):
        self.assertEqual(self.put((1 << 63) - 2, 20), 1)
        self.assertEqual(self.put((1 << 63) - 1, 20), 1)
        self.assertEqual(self.put(100, 19), 0)
        self.assertEqual(self.db.execute("SELECT proficiency_value, updated_world_tick FROM entity_equipment_proficiency").fetchone(),
                         ((1 << 63) - 1, 20))
        self.assertEqual(self.put(100, 21), 1)

    def test_does_not_replace_malformed_prior_storage_and_read_checks_storage_class(self):
        self.assertEqual(self.put(200, 15), 1)
        self.db.execute("UPDATE entity_equipment_proficiency SET proficiency_value=0.25")
        self.assertEqual(self.put(201, 16), 0)
        self.db.execute("UPDATE entity_equipment_proficiency SET proficiency_value=200, updated_world_tick=14.75")
        self.assertEqual(self.put(201, 16), 0)
        self.assertIn("OGSQLiteExactInteger::InRange(Statement, 0, 0, MAX_int64)", self.read)
        self.assertIn("OGSQLiteExactInteger::InRange(Statement, 2, 0, MAX_int64)", self.read)
        self.assertIn("sqlite3_changes(Database) == 1", self.write)
        self.assertIn("Out.PracticeBefore.UpdatedWorldTick>Tick", ACTION.read_text(encoding="utf-8"))


    def test_exact_owner_birth_is_a_write_lower_bound(self):
        born = 9007199254740993
        self.db.execute("UPDATE entities SET created_world_tick=?", (born,))
        self.assertEqual(self.put(1, born - 1), 0)
        self.assertEqual(self.put(1, born), 1)
        self.db.execute("UPDATE entities SET created_world_tick=14.75")
        self.assertEqual(self.put(2, born + 1), 0)

    def test_bulk_projection_rejects_nonexact_value_and_chronology(self):
        listing = self.read.split("::ListEquipmentProficienciesByOwner(", 1)[1]
        listing = listing.split("::UpsertManifestationPresentationState(", 1)[0]
        self.assertIn("OGSQLiteExactInteger::InRange(Statement, 1, 0, MAX_int64)", listing)
        self.assertIn("OGSQLiteExactInteger::InRange(Statement, 3, 0, MAX_int64)", listing)
        self.assertIn("Row.UpdatedWorldTick < sqlite3_column_int64(Statement, 5)", listing)


if __name__ == "__main__":
    unittest.main()
