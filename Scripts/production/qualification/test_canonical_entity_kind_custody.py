"""Portable SQLite tests of the exact native generic canonical writer SQL."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.cpp"
)


class CanonicalEntityKindCustody(unittest.TestCase):
    def setUp(self):
        src = SOURCE.read_text().split("::UpsertEntity(", 1)[1]
        sql = src.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        self.sql = "".join(json.loads(chunk) for chunk in re.findall(r'"[^"]+"', sql))
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("CREATE TABLE entities(id TEXT PRIMARY KEY, kind TEXT, created_world_tick INTEGER, "
                        "revision INTEGER, state_json TEXT)")

    def test_existing_identity_cannot_be_rebound_across_typed_writers(self):
        self.db.execute(self.sql, ("shared-id", "ruler", 3, '{"owner":1}'))
        cross_kind = self.db.execute(self.sql, ("shared-id", "faction", 4, '{"leader":2}'))
        self.assertEqual(cross_kind.rowcount, 0)
        self.assertEqual(self.db.execute("SELECT * FROM entities").fetchone(),
                         ("shared-id", "ruler", 3, 0, '{"owner":1}'))

    def test_same_kind_can_update_state_but_not_birth_or_kind_spelling(self):
        self.db.execute(self.sql, ("same-id", "npc", 4, "{}"))
        update = self.db.execute(self.sql, ("same-id", "NPC", 7, '{"published":1}'))
        self.assertEqual(update.rowcount, 1)
        self.assertEqual(self.db.execute("SELECT * FROM entities").fetchone(),
                         ("same-id", "npc", 4, 1, '{"published":1}'))
