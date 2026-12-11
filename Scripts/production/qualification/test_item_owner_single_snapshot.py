"""Portable SQLite tests of one-snapshot typed item ownership reads."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Items.cpp"
)


class ItemOwnerSingleSnapshot(unittest.TestCase):
    def test_exact_native_list_sql_returns_full_rows_from_the_requested_owner(self):
        src = SOURCE.read_text().split("::ListItemInstancesByOwner(", 1)[1]
        listing = src.split("::UpsertItemModifier(", 1)[0]
        self.assertIn("DecodeItemInstanceRow(Statement, Id, 1", listing)
        self.assertNotIn("TryReadItemInstance(", listing)
        self.assertIn("Item.OwnerEntityId != OwnerId", listing)
        query = listing.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        sql = "".join(json.loads(chunk) for chunk in re.findall(r'"[^"]+"', query))
        with sqlite3.connect(":memory:") as db:
            db.executescript(
                "CREATE TABLE entities(id TEXT PRIMARY KEY, created_world_tick INTEGER, kind TEXT);"
                "CREATE TABLE item_instances(item_entity_id TEXT, definition_content_id TEXT, owner_entity_id TEXT, "
                "current_rank_content_id TEXT, quality_content_id TEXT, durability_state_json TEXT, "
                "evolution_state_json TEXT, history_state_json TEXT);"
                "INSERT INTO entities VALUES ('b',17,'item'),('a',16,'item'),('c',18,'item');"
                "INSERT INTO item_instances VALUES ('b','test:wood','owner',NULL,NULL,'{}','{}','{}'), "
                "('a','test:stone','other',NULL,NULL,'{}','{}','{}'),('c','test:silver','owner',NULL,NULL,'{}','{}','{}');"
            )
            rows = db.execute(sql, ("owner",)).fetchall()
            self.assertEqual([(row[0], row[1], row[2], row[8], row[9]) for row in rows],
                             [("b", "test:wood", "owner", 17, "item"),
                              ("c", "test:silver", "owner", 18, "item")])
