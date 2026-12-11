"""Portable SQLite tests for canonical army and commander write atomicity."""
import ast
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Strategy.cpp"


def literals(block):
    return "".join(ast.literal_eval(s) for s in re.findall(r'"[^"\n]*"', block))


class ArmyWriteAtomicityTests(unittest.TestCase):
    def setUp(self):
        self.writer = SOURCE.read_text().split("::UpsertArmy(", 1)[1].split("::TryReadArmy(", 1)[0]
        self.header = literals(self.writer.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0])
        self.reset = re.search(r'"(DELETE FROM army_commanders[^"]*)"', self.writer).group(1)
        self.insert = literals(self.writer.split("const char* InsertSql =", 1)[1].split("sqlite3_prepare_v2", 1)[0])
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.executescript("""PRAGMA foreign_keys=ON;
            CREATE TABLE entities(id TEXT PRIMARY KEY, revision INTEGER, state_json TEXT);
            CREATE TABLE armies(army_entity_id TEXT PRIMARY KEY REFERENCES entities(id),
                faction_entity_id TEXT REFERENCES entities(id), location_entity_id TEXT, headcount INTEGER,
                power_sig INTEGER, power_exp INTEGER, state TEXT);
            CREATE TABLE army_commanders(army_entity_id TEXT REFERENCES armies(army_entity_id),
                commander_entity_id TEXT REFERENCES entities(id), ordinal INTEGER,
                PRIMARY KEY(army_entity_id, commander_entity_id));
            INSERT INTO entities VALUES ('army',0,'{"provenance":"retained"}'),('faction',0,'{}'),
                ('other-faction',0,'{}'),('first',0,'{}'),('second',0,'{}'),('replacement',0,'{}');
        """)
        self.save("faction", 10)
        self.db.execute(self.insert, ("army", "first", 0))
        self.db.execute(self.insert, ("army", "second", 1))
        self.db.commit()

    def save(self, faction, headcount):
        return self.db.execute(self.header, ("army", faction, "place", headcount, 1, 0, "active")).rowcount

    def test_existing_integration_can_still_replace_commander_and_record_faction_change(self):
        self.assertEqual(self.save("other-faction", 6), 1)
        self.db.execute(self.reset, ("army",))
        self.db.execute(self.insert, ("army", "replacement", 0))
        self.assertEqual(self.db.execute("SELECT faction_entity_id,headcount FROM armies").fetchone(), ("other-faction",6))
        self.assertEqual(self.db.execute("SELECT commander_entity_id FROM army_commanders").fetchall(), [("replacement",)])

    def test_nested_failure_restores_old_force_and_ordered_commanders(self):
        self.assertIn("if (!BeginTransaction(OutError))", self.writer)
        self.assertIn("if (!RollbackTransaction(RollbackError))", self.writer)
        self.assertIn('ExistingKind != TEXT("army")', self.writer)
        self.assertIn('bExisting ? ExistingState : TEXT("{}")', self.writer)
        self.assertNotIn("bOwnTransaction", self.writer)
        self.db.execute("BEGIN")
        self.db.execute("UPDATE entities SET revision=1 WHERE id='faction'")
        self.db.execute("SAVEPOINT typed_army")
        self.db.execute("UPDATE entities SET revision=1 WHERE id='army'")
        self.save("other-faction", 6)
        self.db.execute(self.reset, ("army",))
        self.db.execute(self.insert, ("army", "replacement", 0))
        with self.assertRaises(sqlite3.IntegrityError):
            self.db.execute(self.insert, ("army", "missing", 1))
        self.db.execute("ROLLBACK TO typed_army")
        self.db.execute("RELEASE typed_army")
        self.db.commit()
        self.assertEqual(self.db.execute("SELECT faction_entity_id,headcount FROM armies").fetchone(), ("faction",10))
        self.assertEqual(self.db.execute("SELECT commander_entity_id FROM army_commanders ORDER BY ordinal").fetchall(),
                         [("first",), ("second",)])
        self.assertEqual(self.db.execute("SELECT id,revision FROM entities WHERE id IN ('army','faction') ORDER BY id").fetchall(),
                         [("army", 0), ("faction", 1)])
