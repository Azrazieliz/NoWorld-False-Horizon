"""Portable SQLite/source contracts for physical stock chronology."""
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class PhysicalStockChronologyTests(unittest.TestCase):
    def test_exact_creation_tick_is_read_from_existing_entity_row(self):
        src = (ROOT / "Persistence/OGSQLiteWorldStore.Items.cpp").read_text()
        body = src.split("bool FOGSQLiteWorldStore::TryReadItemInstance(", 1)[1]
        sql = "".join(re.findall(r'"([^"]*)"', body.split("const char* Sql =", 1)[1].split(
            "if (sqlite3_prepare_v2", 1)[0]))
        db = sqlite3.connect(":memory:")
        self.addCleanup(db.close)
        db.executescript("""
            CREATE TABLE entities(id TEXT PRIMARY KEY, created_world_tick INTEGER, kind TEXT);
            CREATE TABLE item_instances(item_entity_id TEXT, definition_content_id TEXT, owner_entity_id TEXT,
                current_rank_content_id TEXT, quality_content_id TEXT, durability_state_json TEXT,
                evolution_state_json TEXT, history_state_json TEXT);
            INSERT INTO entities VALUES ('item', 9007199254740993, 'item');
            INSERT INTO item_instances VALUES ('item','stock','owner',NULL,NULL,'{}','{}','{}');
        """)
        self.assertEqual(db.execute(sql, ("item",)).fetchone()[7], 9007199254740993)
        self.assertIn("DecodeItemInstanceRow(Statement, ItemId, 0", body)
        self.assertIn("sqlite3_column_type(Statement, FirstColumn + 7) != SQLITE_INTEGER", src)

    def test_quote_restock_and_mutation_share_same_timeline_authority(self):
        stack = (ROOT / "World/OGPhysicalItemStack.cpp").read_text()
        self.assertIn("Item.CreatedWorldTick > Tick", stack)
        self.assertIn("Written > Tick", stack)
        self.assertIn("Exact != LexToString(Written)", stack)
        take = stack.split("bool FOGPhysicalItemStack::Take(", 1)[1]
        self.assertLess(take.index("ReadAvailableAt(Current, Tick"), take.index("Store.UpsertContainerContent"))
        self.assertRegex((ROOT.parent / "Public/World/OGPhysicalItemStack.h").read_text(), r'MutationTickField\s*=\s*TEXT\("physical_stack_mutated_world_tick_exact"\)')
        self.assertIn("History->SetStringField(MutationTickField, LexToString(Tick))", take)
        quote = (ROOT / "Objects/OGObjectActionService.cpp").read_text()
        self.assertIn("FOGPhysicalItemStack::ReadAvailableAt(I,Tick", quote)
        restock = (ROOT / "Objects/OGMerchantRestock.cpp").read_text()
        self.assertEqual(restock.count("FOGPhysicalItemStack::ReadAvailableAt(Item,Tick"), 2)


if __name__ == "__main__":
    unittest.main()
