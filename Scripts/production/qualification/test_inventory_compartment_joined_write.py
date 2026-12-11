"""Portable SQLite evidence for the joined inventory compartment writer."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Items.cpp"
)


class InventoryCompartmentJoinedWrite(unittest.TestCase):
    def test_generic_and_typed_rows_always_own_a_local_sqlite_frame(self):
        src = SOURCE.read_text().split("::UpsertInventoryContainer(", 1)[1]
        src = src.split("::TryReadInventoryContainer(", 1)[0]
        self.assertNotIn("bOwnTransaction", src)
        self.assertLess(src.index("!BeginTransaction("), src.index("TryReadEntity("))
        self.assertLess(src.index("TryReadEntity("), src.index("!UpsertEntity("))
        self.assertIn('bExisting ? ExistingState : TEXT("{}")', src)
        self.assertIn("return Fail(FString(OutError))", src)

    def test_sqlite_constraint_refusal_does_not_itself_rewind_other_statements(self):
        src = SOURCE.read_text().split("::UpsertInventoryContainer(", 1)[1]
        raw = src.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        sql = "".join(json.loads(chunk) for chunk in re.findall(r'"[^"]+"', raw))
        with sqlite3.connect(":memory:") as db:
            db.executescript(
                "PRAGMA foreign_keys=ON;"
                "CREATE TABLE entities(id TEXT PRIMARY KEY,revision INTEGER);"
                "CREATE TABLE inventory_containers(container_entity_id TEXT PRIMARY KEY,"
                "owner_entity_id TEXT REFERENCES entities(id), container_type_content_id TEXT,capacity_state_json TEXT);"
                "INSERT INTO entities VALUES ('container',7),('owner',0);"
                "INSERT INTO inventory_containers VALUES ('container','owner','test:bag','{}');"
            )
            db.execute("BEGIN")
            db.execute("SAVEPOINT compartment")
            db.execute("UPDATE entities SET revision=8 WHERE id='container'")
            with self.assertRaises(sqlite3.IntegrityError):
                db.execute(sql, ("container", "missing-owner", "test:bag", "{}"))
            self.assertEqual(db.execute("SELECT revision FROM entities WHERE id='container'").fetchone(), (8,))
            db.execute("ROLLBACK TO compartment")
            db.execute("RELEASE compartment")
            self.assertEqual(db.execute("SELECT revision FROM entities WHERE id='container'").fetchone(), (7,))
