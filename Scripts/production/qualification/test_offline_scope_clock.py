"""Portable SQLite tests for exact retained offline scope-clock admission."""
import ast
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Director.cpp"


class OfflineScopeClockTests(unittest.TestCase):
    def setUp(self):
        self.writer, self.reader = SOURCE.read_text().split("::UpsertOfflineSimulationState(",1)[1].split("::TryReadOfflineSimulationState(",1)
        block = self.writer.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        self.sql = "".join(ast.literal_eval(s) for s in re.findall(r'"[^"\n]*"', block))
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("""CREATE TABLE offline_simulation_state(scope_entity_id TEXT PRIMARY KEY,
            last_active_world_tick INTEGER, last_catchup_world_tick INTEGER, governor_state_json TEXT)""")

        self.db.executescript("""
            CREATE TABLE entities(id TEXT PRIMARY KEY, created_world_tick INTEGER);
            INSERT INTO entities VALUES ('valid',0),('fractional',0),('negative',0),('catchup_fractional',0);
        """)

    def record(self, scope, active, catchup):
        return self.db.execute(self.sql, (scope, active, catchup, "{}")).rowcount

    def test_fractional_or_negative_legacy_boundary_cannot_be_overwritten(self):
        self.db.executescript("INSERT INTO offline_simulation_state VALUES ('fractional',1.25,4,'{}'),"
                              "('negative',0,-1,'{}'),('catchup_fractional',1,4.25,'{}');")
        for scope in ("fractional", "negative", "catchup_fractional"):
            self.assertEqual(self.record(scope, 5, 6), 0)

    def test_independent_exact_boundaries_can_advance_and_refresh(self):
        self.assertEqual(self.record("valid", 0, 0), 1)
        self.assertEqual(self.record("valid", 0, 5), 1)
        self.assertEqual(self.record("valid", 8, 5), 1)
        self.assertEqual(self.record("valid", 8, 5), 1)
        self.assertEqual(self.record("valid", 7, 6), 0)
        self.assertEqual(self.record("valid", 8, 4), 0)

    def test_actual_scope_must_exist_at_both_persisted_boundaries(self):
        born = 2**53 + 1
        self.db.execute("INSERT INTO entities VALUES ('late', ?)", (born,))
        self.assertEqual(self.record("missing", born, born), 0)
        self.assertEqual(self.record("late", born - 1, born), 0)
        self.assertEqual(self.record("late", born, born - 1), 0)
        self.assertEqual(self.record("late", born, born), 1)
        self.assertEqual(self.record("late", born + 1, born), 1)

    def test_reader_validates_both_storage_domains_before_exposing_found(self):
        proof = self.reader.split("bOutFound = true", 1)[0]
        self.assertIn("OGSQLiteExactInteger::InRange(Statement, 0, 0, MAX_int64)", proof)
        self.assertIn("OGSQLiteExactInteger::InRange(Statement, 1, 0, MAX_int64)", proof)
