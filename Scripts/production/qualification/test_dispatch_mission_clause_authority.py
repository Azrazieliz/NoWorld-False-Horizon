"""Portable SQLite tests of saved Dispatch mission-clause immutability."""
import ast
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame"
SOURCE = ROOT / "Private/Persistence/OGSQLiteWorldStore.StrategyExpansion.cpp"


def query(source, method):
    block = source.split(f"::{method}(", 1)[1].split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
    return "".join(ast.literal_eval(s) for s in re.findall(r'"[^"\n]*"', block))


class DispatchMissionClauseAuthorityTests(unittest.TestCase):
    def setUp(self):
        self.source = SOURCE.read_text()
        self.o = query(self.source, "UpsertDispatchObjective")
        self.c = query(self.source, "UpsertDispatchConstraint")
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.executescript("""CREATE TABLE dispatch_objectives(dispatch_entity_id TEXT, objective_content_id TEXT,
            priority INTEGER, mandatory INTEGER, target_entity_id TEXT, state_json TEXT,
            PRIMARY KEY(dispatch_entity_id,objective_content_id));
            CREATE TABLE dispatch_constraints(dispatch_entity_id TEXT, constraint_content_id TEXT, state_json TEXT,
            PRIMARY KEY(dispatch_entity_id,constraint_content_id));""")

    def test_existing_objective_cannot_be_demoted_retargeted_or_rewritten(self):
        authentic = ("d", "mission:rescue", 30, 1, "survivor", '{"reason":"rescue"}')
        for row in (authentic, authentic):
            self.assertEqual(self.db.execute(self.o, row).rowcount, 1)
        for changed in (("d","mission:rescue",30,0,"survivor",authentic[-1]),
                        ("d","mission:rescue",20,1,"survivor",authentic[-1]),
                        ("d","mission:rescue",30,1,None,authentic[-1]),
                        ("d","mission:rescue",30,1,"survivor",'{}')):
            self.assertEqual(self.db.execute(self.o, changed).rowcount, 0)
        self.assertEqual(self.db.execute("SELECT * FROM dispatch_objectives").fetchone(), authentic)

    def test_hard_constraint_cannot_be_replaced_without_new_mission(self):
        exact = ("d", "mission:survival", '{"abort":true}')
        self.assertEqual(self.db.execute(self.c, exact).rowcount, 1)
        self.assertEqual(self.db.execute(self.c, exact).rowcount, 1)
        self.assertEqual(self.db.execute(self.c, ("d", exact[1], '{"abort":false}')).rowcount, 0)
        self.assertEqual(self.db.execute("SELECT * FROM dispatch_constraints").fetchone(), exact)

    def test_live_reader_and_store_interface_prove_exact_authority(self):
        read = self.source.split("::ListDispatchObjectives(", 1)[1].split("::UpsertDispatchConstraint(", 1)[0]
        self.assertIn("OGSQLiteExactInteger::InRange(Statement, 1, MIN_int32, MAX_int32)", read)
        self.assertIn("OGSQLiteExactInteger::InRange(Statement, 2, 0, 1)", read)
        self.assertIn("sqlite3_column_type(Statement, 3) != SQLITE_NULL", read)
        interface = (ROOT / "Public/Persistence/OGWorldStore.h").read_text().split("private:", 1)
        self.assertIn("friend class FOGDispatchService", interface[1])
        for method in ("UpsertDispatchObjective(", "UpsertDispatchConstraint("):
            self.assertNotIn(method, interface[0])
            self.assertIn(method, interface[1])
