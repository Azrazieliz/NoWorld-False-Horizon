"""Portable SQLite tests of canonical modifier custody when stock splits."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ItemModifierSplitAuthority(unittest.TestCase):
    def test_actual_modifier_sql_rejects_non_item_anchor(self):
        src = (SOURCE / "Persistence/OGSQLiteWorldStore.Items.cpp").read_text()
        writer = src.split("::UpsertItemModifier(", 1)[1]
        literal = writer.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        sql = "".join(json.loads(chunk) for chunk in re.findall(r'"[^"]+"', literal))
        with sqlite3.connect(":memory:") as db:
            db.executescript(
                "CREATE TABLE entities(id TEXT PRIMARY KEY,kind TEXT);"
                "CREATE TABLE item_instances(item_entity_id TEXT PRIMARY KEY);"
                "CREATE TABLE item_modifiers(item_entity_id TEXT, modifier_content_id TEXT, ordinal INTEGER,"
                "state_json TEXT,PRIMARY KEY(item_entity_id,modifier_content_id,ordinal));"
                "INSERT INTO entities VALUES ('item','item'),('false-item','ruler');"
                "INSERT INTO item_instances VALUES ('item'),('false-item');"
            )
            self.assertEqual(db.execute(sql, ("false-item","test:modifier",1,"{}")).rowcount, 0)
            self.assertEqual(db.execute(sql, ("item","test:modifier",2147483647,"{}")).rowcount, 1)

    def test_physical_split_list_checks_exact_ordinal_before_narrowing(self):
        src = (SOURCE / "Persistence/OGSQLiteWorldStore.Items.cpp").read_text()
        listing = src.split("::ListItemModifiers(", 1)[1].split("::UpsertEquipmentBinding(", 1)[0]
        self.assertIn('FName(*ItemColumnText(Statement, 3)) != TEXT("item")', listing)
        self.assertLess(listing.index("OGSQLiteExactInteger::InRange(Statement, 1, 0, MAX_int32)"),
                        listing.index("Modifier.Ordinal = sqlite3_column_int("))
        stack = (SOURCE / "World/OGPhysicalItemStack.cpp").read_text()
        self.assertLess(stack.index("!Store.ListItemModifiers("), stack.index("!Store.UpsertItemModifier("))
