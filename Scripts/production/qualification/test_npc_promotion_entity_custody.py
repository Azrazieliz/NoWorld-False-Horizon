"""Portable SQLite tests for the NPC promotion identity boundary."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class NpcPromotionEntityCustody(unittest.TestCase):
    def setUp(self):
        cpp = (SOURCE / "Persistence/OGSQLiteWorldStore.CharacterKnowledge.cpp").read_text()
        writer, self.reader = cpp.split("::UpsertNpcPromotionState(", 1)[1].split("::TryReadNpcPromotionState(", 1)
        statement = writer.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        self.sql = "".join(json.loads(text) for text in re.findall(r'"[^"]+"', statement))
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.executescript(
            "CREATE TABLE entities(id TEXT PRIMARY KEY,kind TEXT,created_world_tick INTEGER);"
            "CREATE TABLE world_events(event_id TEXT PRIMARY KEY,world_tick INTEGER);"
            "CREATE TABLE npc_promotion_state(entity_id TEXT PRIMARY KEY,simulation_tier_content_id TEXT,"
            "promoted_world_tick INTEGER,reason_event_id TEXT,presentation_package_state_json TEXT);"
            "INSERT INTO entities VALUES ('resident','npc',8),('asset','item_instance',8);"
        )

    def test_only_canonical_npc_may_acquire_or_refresh_promotion_tier(self):
        self.assertEqual(self.db.execute(self.sql, ("asset", "test:tier", 8, None, "{}")).rowcount, 0)
        self.assertEqual(self.db.execute(self.sql, ("resident", "test:tier", 8, None, "{}")).rowcount, 1)
        self.assertEqual(self.db.execute(self.sql, ("resident", "test:next", 9, None, "{}")).rowcount, 1)
        self.assertEqual(self.db.execute("SELECT kind,created_world_tick FROM entities WHERE id='resident'").fetchone(),
                         ("npc", 8))

    def test_promotion_read_rejects_malformed_stored_authority_before_projection(self):
        self.assertIn("sqlite3_column_type(Statement, 1) != SQLITE_INTEGER", self.reader)
        self.assertIn("ExistingKind != TEXT(\"npc\")", (SOURCE / "World/OGCharacterWorldStateService.cpp").read_text())
        self.assertIn('FROM npc_promotion_state AS p JOIN entities AS n ON n.id = p.entity_id', self.reader)
