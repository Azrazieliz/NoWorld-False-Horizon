"""Portable SQLite tests of restored shared World presence proof."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.World.cpp"
)


class WorldPresenceExactRestoredRead(unittest.TestCase):
    def test_exact_native_presence_query_returns_required_historical_anchors(self):
        cpp = SOURCE.read_text().split("::TryReadWorldPresence(", 1)[1]
        literal = cpp.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        sql = "".join(json.loads(chunk) for chunk in re.findall(r'"[^"]+"', literal))
        with sqlite3.connect(":memory:") as db:
            db.executescript(
                "CREATE TABLE entities(id TEXT PRIMARY KEY, created_world_tick INTEGER);"
                "CREATE TABLE locations(location_entity_id TEXT PRIMARY KEY);"
                "CREATE TABLE character_manifestations(manifestation_entity_id TEXT, acquisition_world_tick INTEGER);"
                "CREATE TABLE world_presence(entity_id TEXT,location_entity_id TEXT,local_x REAL,local_y REAL,local_z REAL,"
                "movement_context TEXT,updated_world_tick INTEGER);"
                "INSERT INTO entities VALUES ('actor',5),('region',3); INSERT INTO locations VALUES ('region');"
                "INSERT INTO character_manifestations VALUES ('actor',12);"
                "INSERT INTO world_presence VALUES ('actor','region','unreadable',1,2,'idle',10);"
            )
            row = db.execute(sql, ("actor",)).fetchone()
            self.assertEqual((row[1], row[5], *row[6:]), ("unreadable", 10, 5, 3, "actor", 12))

    def test_presence_reader_checks_anchor_birth_and_storage_type_before_publication(self):
        reader = SOURCE.read_text().split("::TryReadWorldPresence(", 1)[1]
        validated = reader.split("bOutFound = true;", 1)[0]
        self.assertIn("XType != SQLITE_FLOAT && XType != SQLITE_INTEGER", validated)
        for marker in ("InRange(Statement, 6, 0, UpdatedTick)", "InRange(Statement, 7, 0, UpdatedTick)",
                       "InRange(Statement, 9, 0, UpdatedTick)"):
            self.assertIn(marker, validated)
