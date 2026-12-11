"""Portable SQLite tests of exact scoped inventory-compartment reads."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Items.cpp"
)


class InventoryCompartmentReadSnapshot(unittest.TestCase):
    def test_compartment_owner_query_keeps_complete_row_and_kind_in_same_view(self):
        cpp = SOURCE.read_text()
        listing = cpp.split("::ListInventoryContainersByOwner(", 1)[1]
        listing = listing.split("::UpsertContainerContent(", 1)[0]
        self.assertIn("DecodeInventoryContainerRow(Statement, Id, 1", listing)
        self.assertNotIn("TryReadInventoryContainer(", listing)
        self.assertIn("Container.OwnerEntityId != OwnerId", listing)
        raw = listing.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        sql = "".join(json.loads(chunk) for chunk in re.findall(r'"[^"]+"', raw))
        with sqlite3.connect(":memory:") as db:
            db.executescript(
                "CREATE TABLE entities(id TEXT PRIMARY KEY,kind TEXT);"
                "CREATE TABLE inventory_containers(container_entity_id TEXT PRIMARY KEY,"
                "owner_entity_id TEXT,container_type_content_id TEXT,capacity_state_json TEXT);"
                "INSERT INTO entities VALUES ('b','inventory_container'), ('c','item');"
                "INSERT INTO inventory_containers VALUES ('b','owner','test:bag','{}'), "
                "('a','other','test:bag','{}'),('c','owner','test:bag','{}');"
            )
            self.assertEqual(db.execute(sql, ("owner",)).fetchall(),
                             [("b", "owner", "test:bag", "{}", "inventory_container"),
                              ("c", "owner", "test:bag", "{}", "item")])

    def test_typed_point_and_list_reject_non_compartment_anchors(self):
        cpp = SOURCE.read_text()
        decoder = cpp.split("bool DecodeInventoryContainerRow(", 1)[1]
        self.assertIn('FName(*ItemColumnText(Statement, FirstColumn + 3)) != TEXT("inventory_container")', decoder)
        point = cpp.split("::TryReadInventoryContainer(", 1)[1].split("::ListInventoryContainersByOwner(", 1)[0]
        self.assertIn("bOutFound = DecodeInventoryContainerRow(Statement, ContainerId, 0", point)
