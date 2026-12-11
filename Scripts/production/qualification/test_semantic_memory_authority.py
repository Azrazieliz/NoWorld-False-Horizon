"""Portable SQLite tests for canonical semantic-memory identity and mutable evidence."""
import ast
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.CharacterKnowledge.cpp"


class SemanticMemoryAuthorityTests(unittest.TestCase):
    def setUp(self):
        self.writer = SOURCE.read_text().split("::UpsertSemanticMemory(", 1)[1].split("::TryReadSemanticMemory(", 1)[0]
        block = self.writer.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        self.sql = "".join(ast.literal_eval(s) for s in re.findall(r'"[^"\n]*"', block))
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("""CREATE TABLE semantic_memories(memory_entity_id TEXT PRIMARY KEY, owner_entity_id TEXT,
            subject_entity_id TEXT, source_event_id TEXT, memory_type_content_id TEXT, salience_bps INTEGER, state_json TEXT)""")

    def record(self, owner, event):
        return self.db.execute(self.sql, ("memory", owner, None, event, "memory:kind", 4000, "{}")).rowcount

    def test_existing_memory_cannot_be_reassigned_but_owner_can_refresh_evidence(self):
        self.assertEqual(self.record("owner", None), 1)
        self.assertEqual(self.record("other", "foreign"), 0)
        self.assertEqual(self.db.execute("SELECT owner_entity_id, source_event_id FROM semantic_memories").fetchone(),
                         ("owner", None))
        self.assertEqual(self.record("owner", "new evidence"), 1)
        self.assertEqual(self.db.execute("SELECT owner_entity_id, source_event_id FROM semantic_memories").fetchone(),
                         ("owner", "new evidence"))

    def test_rejected_typed_write_rolls_back_its_own_scope(self):
        writer = self.writer
        self.assertIn("if (!BeginTransaction(OutError))", writer)
        self.assertIn("if (!RollbackTransaction(RollbackError))", writer)
        self.assertLess(writer.index("TryReadEntity("), writer.index("UpsertEntity("))
        self.assertIn('ExistingKind != TEXT("semantic_memory")', writer)
        self.assertIn("sqlite3_changes(Database) == 1", writer)
        self.assertIn("if (!bApplied)", writer)
        self.assertNotIn("bOwnTransaction", writer)

    def test_outer_can_commit_unrelated_work_after_rejected_reassignment(self):
        self.db.execute("CREATE TABLE entities(id TEXT PRIMARY KEY, revision INTEGER)")
        self.db.execute("INSERT INTO entities VALUES ('memory',0),('unrelated',0)")
        self.assertEqual(self.record("owner", None), 1)
        self.db.commit()
        self.db.execute("BEGIN")
        self.db.execute("UPDATE entities SET revision=1 WHERE id='unrelated'")
        self.db.execute("SAVEPOINT typed_memory")
        self.db.execute("UPDATE entities SET revision=1 WHERE id='memory'")
        self.assertEqual(self.record("other", "foreign"), 0)
        self.db.execute("ROLLBACK TO typed_memory")
        self.db.execute("RELEASE typed_memory")
        self.db.commit()
        self.assertEqual(self.db.execute("SELECT id, revision FROM entities ORDER BY id").fetchall(),
                         [("memory", 0), ("unrelated", 1)])
