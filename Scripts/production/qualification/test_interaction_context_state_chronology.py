"""Portable SQLite tests of canonical character interaction-context state."""
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.CharacterKnowledge.cpp"


class InteractionContextStateChronologyTests(unittest.TestCase):
    def setUp(self):
        cpp = STORE.read_text(encoding="utf-8")
        self.write, self.read = cpp.split("::UpsertCharacterAdultRuntimeState(", 1)[1].split(
            "::TryReadCharacterAdultRuntimeState(", 1)
        literal = self.write.split("const char* Sql =", 1)[1].split('";', 1)[0] + '"'
        self.sql = "".join(re.findall(r'"([^"]*)"', literal))
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        self.db.execute("CREATE TABLE entities(id TEXT PRIMARY KEY)")
        self.db.execute("INSERT INTO entities(id) VALUES('character')")
        ddl = (ROOT / "Database/Migrations/0013_items_knowledge_characters.sql").read_text()
        match = re.search(r"CREATE TABLE IF NOT EXISTS character_adult_runtime_state\b.*?;", ddl, re.S)
        self.db.execute(match.group())

    def put(self, profile, context, tick):
        return self.db.execute(self.sql, ("character", profile, context, tick)).rowcount

    def current(self):
        return self.db.execute("SELECT current_profile_variant_content_id,mutable_context_state_json,"
                               "updated_world_tick FROM character_adult_runtime_state").fetchone()

    def test_older_effect_cannot_replace_current_context_or_profile(self):
        self.assertEqual(self.put("test:context.new",'{"key":"latest"}',32),1)
        self.assertEqual(self.put("test:context.old",'{"key":"old"}',31),0)
        self.assertEqual(self.current(),("test:context.new",'{"key":"latest"}',32))

    def test_same_tick_update_and_forward_update_remain_supported_exactly(self):
        last = (1 << 63) - 1
        self.assertEqual(self.put(None,"{}",last-1),1)
        self.assertEqual(self.put("test:context.same","{}",last-1),1)
        self.assertEqual(self.put(None,'{"key":1}',last),1)
        self.assertEqual(self.current(),(None,'{"key":1}',last))

    def test_malformed_retained_fraction_is_neither_rounded_nor_replaced(self):
        self.assertEqual(self.put(None,"{}",20),1)
        self.db.execute("UPDATE character_adult_runtime_state SET updated_world_tick=20.25")
        self.assertEqual(self.put(None,"{}",22),0)
        self.assertIn("OGSQLiteExactInteger::InRange(Statement, 2, 0, MAX_int64)",self.read)
        self.assertIn("sqlite3_changes(Database) == 1",self.write)


if __name__ == "__main__":
    unittest.main()
