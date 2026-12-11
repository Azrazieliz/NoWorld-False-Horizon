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

    def test_exact_custody_cannot_predate_item_or_recipient(self):
        born = 9007199254740993
        with sqlite3.connect(":memory:") as db:
            db.executescript(
                "CREATE TABLE entities(id TEXT PRIMARY KEY, created_world_tick INTEGER);"
                "CREATE TABLE item_instances(item_entity_id TEXT PRIMARY KEY,definition_content_id TEXT, "
                "owner_entity_id TEXT,current_rank_content_id TEXT,quality_content_id TEXT,durability_state_json TEXT, "
                "evolution_state_json TEXT,history_state_json TEXT);"
                "INSERT INTO entities VALUES ('item',5),('prior',0),('late',9007199254740993);"
            )
            base = ("item", "test:tool", "prior", None, None, "{}", "{}", "{}")
            late = ("item", "test:tool", "late", None, None, "{}", "{}", "{}")
            self.assertEqual(db.execute(self.sql, (*base, 4)).rowcount, 0)
            self.assertEqual(db.execute(self.sql, (*base, 5)).rowcount, 1)
            self.assertEqual(db.execute(self.sql, (*late, born - 1)).rowcount, 0)
            self.assertEqual(db.execute(self.sql, (*late, born)).rowcount, 1)
            self.assertEqual(db.execute(self.sql, ("item", "test:tool", None, None, None, "{}", "{}", "{}", born)).rowcount, 1)

    def test_rejected_owner_change_does_not_have_to_abort_outer_canonical_work(self):
        with sqlite3.connect(":memory:") as db:
            db.executescript("""PRAGMA foreign_keys=ON;
                CREATE TABLE entities(id TEXT PRIMARY KEY, created_world_tick INTEGER, revision INTEGER, state_json TEXT);
                CREATE TABLE item_instances(item_entity_id TEXT PRIMARY KEY REFERENCES entities(id),
                definition_content_id TEXT, owner_entity_id TEXT REFERENCES entities(id),
                current_rank_content_id TEXT, quality_content_id TEXT, durability_state_json TEXT,
                evolution_state_json TEXT, history_state_json TEXT);
                INSERT INTO entities VALUES ('item',0,0,'{"provenance":"retained"}'),('valid-owner',0,0,'{}');""")
            db.execute(self.sql, ("item", "test:tool", "valid-owner", None, None, "{}", "{}", "{}", 0))
            db.commit()
            db.execute("BEGIN")
            db.execute("UPDATE entities SET revision=1 WHERE id='valid-owner'")
            db.execute("SAVEPOINT item_mutation")
            db.execute("UPDATE entities SET revision=1 WHERE id='item'")
            refused = db.execute(self.sql, ("item", "test:evolved", "missing", None, None, "{}", "{}", "{}", 1))
            self.assertEqual(refused.rowcount, 0)
            db.execute("ROLLBACK TO item_mutation")
            db.execute("RELEASE item_mutation")
            db.commit()
            self.assertEqual(db.execute("SELECT id,revision,state_json FROM entities ORDER BY id").fetchall(),
                             [("item", 0, '{"provenance":"retained"}'), ("valid-owner", 1, '{}')])
            self.assertEqual(db.execute("SELECT definition_content_id,owner_entity_id FROM item_instances").fetchone(),
                             ("test:tool", "valid-owner"))
