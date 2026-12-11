"""Portable SQLite regression for atomic Dispatch state and ordered party retention."""
import ast
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Strategy.cpp"


def string_literals(block):
    return "".join(ast.literal_eval(s) for s in re.findall(r'"[^"\n]*"', block))


class DispatchWriteAtomicityTests(unittest.TestCase):
    def setUp(self):
        self.writer = SOURCE.read_text().split("::UpsertDispatch(", 1)[1].split("::TryReadDispatch(", 1)[0]
        self.header = string_literals(self.writer.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0])
        self.reset = re.search(r'"(DELETE FROM dispatch_participants[^"]*)"', self.writer).group(1)
        self.insert = string_literals(self.writer.split("const char* InsertSql =", 1)[1].split("sqlite3_prepare_v2", 1)[0])
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.executescript("""PRAGMA foreign_keys=ON;
            CREATE TABLE entities(id TEXT PRIMARY KEY, revision INTEGER, state_json TEXT);
            CREATE TABLE dispatches(dispatch_entity_id TEXT PRIMARY KEY REFERENCES entities(id),
                owner_entity_id TEXT REFERENCES entities(id), target_entity_id TEXT, dispatch_type INTEGER, status INTEGER,
                start_world_tick INTEGER, resolve_world_tick INTEGER, risk_bps INTEGER, risk_tolerance_bps INTEGER,
                abort_policy_json TEXT, outcome_state TEXT, delay_until_world_tick INTEGER,
                resolution_seed INTEGER, result_json TEXT);
            CREATE TABLE dispatch_participants(dispatch_entity_id TEXT REFERENCES dispatches(dispatch_entity_id),
                participant_entity_id TEXT REFERENCES entities(id), ordinal INTEGER,
                PRIMARY KEY(dispatch_entity_id, participant_entity_id));
            INSERT INTO entities VALUES ('dispatch',0,'{"provenance":"retained"}'),('owner',0,'{}'),
                ('other-owner',0,'{}'),('first',0,'{}'),('second',0,'{}'),('replacement',0,'{}');
        """)
        self.save_header("owner", 1)
        self.db.execute(self.insert, ("dispatch", "first", 0))
        self.db.execute(self.insert, ("dispatch", "second", 1))
        self.db.commit()

    def save_header(self, owner, status):
        return self.db.execute(self.header, ("dispatch", owner, None, 1, status, 1, 5, 0,
            5000, "{}", "", None, 123, "{}")).rowcount

    def test_existing_dispatch_owner_cannot_be_reassigned(self):
        self.assertEqual(self.save_header("other-owner", 2), 0)
        self.assertEqual(self.db.execute("SELECT owner_entity_id,status FROM dispatches").fetchone(), ("owner",1))
        self.assertEqual(self.save_header("owner", 2), 1)

    def test_party_failure_rolls_back_header_revision_and_partial_replacement(self):
        self.assertIn("if (!BeginTransaction(OutError))", self.writer)
        self.assertIn("if (!RollbackTransaction(RollbackError))", self.writer)
        self.assertIn('ExistingKind != TEXT("dispatch")', self.writer)
        self.assertIn('bExisting ? ExistingState : TEXT("{}")', self.writer)
        self.assertNotIn("bOwnTransaction", self.writer)
        self.db.execute("BEGIN")
        self.db.execute("UPDATE entities SET revision=1 WHERE id='owner'")
        self.db.execute("SAVEPOINT dispatch_mutation")
        self.db.execute("UPDATE entities SET revision=1 WHERE id='dispatch'")
        self.assertEqual(self.save_header("owner", 2), 1)
        self.db.execute(self.reset, ("dispatch",))
        self.db.execute(self.insert, ("dispatch", "replacement", 0))
        with self.assertRaises(sqlite3.IntegrityError):
            self.db.execute(self.insert, ("dispatch", "unknown", 1))
        self.db.execute("ROLLBACK TO dispatch_mutation")
        self.db.execute("RELEASE dispatch_mutation")
        self.db.commit()
        self.assertEqual(self.db.execute("SELECT status FROM dispatches").fetchone(), (1,))
        self.assertEqual(self.db.execute("SELECT participant_entity_id FROM dispatch_participants ORDER BY ordinal").fetchall(),
                         [("first",), ("second",)])
        self.assertEqual(self.db.execute("SELECT id, revision FROM entities WHERE id IN ('dispatch','owner') ORDER BY id").fetchall(),
                         [("dispatch", 0), ("owner", 1)])
