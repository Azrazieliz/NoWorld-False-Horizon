"""Portable SQLite typed item/FK failure fixture and production savepoint checks."""
import ast
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Items.cpp"


class ItemInstanceAtomicityTests(unittest.TestCase):
    def setUp(self):
        self.writer = SOURCE.read_text().split("::UpsertItemInstance(", 1)[1].split("::TryReadItemInstance(", 1)[0]
        block = self.writer.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        self.sql = "".join(ast.literal_eval(s) for s in re.findall(r'"[^"\n]*"', block))

    def test_writer_owns_nested_rollback_and_preserves_exact_generic_state(self):
        writer = self.writer
        self.assertIn("if (!BeginTransaction(OutError))", writer)
        self.assertIn("if (!RollbackTransaction(RollbackError))", writer)
        self.assertLess(writer.index("TryReadEntity("), writer.index("UpsertEntity("))
        self.assertIn('ExistingKind != TEXT("item")', writer)
        self.assertIn('bExisting ? ExistingState : TEXT("{}")', writer)
        self.assertNotIn("bOwnTransaction", writer)

    def test_foreign_key_failure_does_not_have_to_abort_outer_canonical_work(self):
        with sqlite3.connect(":memory:") as db:
            db.executescript("""PRAGMA foreign_keys=ON;
                CREATE TABLE entities(id TEXT PRIMARY KEY, revision INTEGER, state_json TEXT);
                CREATE TABLE item_instances(item_entity_id TEXT PRIMARY KEY REFERENCES entities(id),
                definition_content_id TEXT, owner_entity_id TEXT REFERENCES entities(id),
                current_rank_content_id TEXT, quality_content_id TEXT, durability_state_json TEXT,
                evolution_state_json TEXT, history_state_json TEXT);
                INSERT INTO entities VALUES ('item',0,'{"provenance":"retained"}'),('valid-owner',0,'{}');""")
            db.execute(self.sql, ("item", "test:tool", "valid-owner", None, None, "{}", "{}", "{}"))
            db.commit()
            db.execute("BEGIN")
            db.execute("UPDATE entities SET revision=1 WHERE id='valid-owner'")
            db.execute("SAVEPOINT item_mutation")
            db.execute("UPDATE entities SET revision=1 WHERE id='item'")
            with self.assertRaises(sqlite3.IntegrityError):
                db.execute(self.sql, ("item", "test:evolved", "missing", None, None, "{}", "{}", "{}"))
            db.execute("ROLLBACK TO item_mutation")
            db.execute("RELEASE item_mutation")
            db.commit()
            self.assertEqual(db.execute("SELECT id,revision,state_json FROM entities ORDER BY id").fetchall(),
                             [("item", 0, '{"provenance":"retained"}'), ("valid-owner", 1, '{}')])
            self.assertEqual(db.execute("SELECT definition_content_id,owner_entity_id FROM item_instances").fetchone(),
                             ("test:tool", "valid-owner"))
