"""Run the actual canonical Factor-lineage write against the real migration DDL."""
from pathlib import Path
import json
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Progression.cpp"
MIGRATIONS = ROOT / "Database/Migrations"

def lineage_sql():
    body = STORE.read_text(encoding="utf-8").split(
        "bool FOGSQLiteWorldStore::UpsertFactorLineage(", 1)[1].split(
        "bool FOGSQLiteWorldStore::ListFactorLineageForChild(", 1)[0]
    literals = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body, re.S).group(1)
    return "".join(json.loads(x) for x in re.findall(r'"(?:[^"\\]|\\.)*"', literals))

class FactorLineageTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        for path in sorted(MIGRATIONS.glob("*.sql")):
            self.db.executescript(path.read_text(encoding="utf-8"))
        self.write = lineage_sql()
        self.db.execute("INSERT INTO entities(id,kind,created_world_tick) VALUES('owner','character',0)")
        for name in ("a","b","c","d","e","f"):
            self.db.execute("INSERT INTO entities(id,kind,created_world_tick) VALUES(?,'factor_instance',0)", (name,))
            self.db.execute("INSERT INTO factor_instances(factor_instance_id,owner_entity_id,factor_content_id,acquired_world_tick) VALUES(?,'owner',?,0)", (name,name))

    def edge(self, child, parent, kind="synthesis_parent", ordinal=0):
        self.db.execute(self.write, (child,parent,kind,ordinal))
        return self.db.execute("SELECT changes()").fetchone()[0]

    def test_multi_parent_dag_and_cycle_rejection(self):
        for child,parent in (("b","a"),("c","b"),("c","a"),("d","c"),("d","b")):
            self.assertEqual(self.edge(child,parent),1)
        before = self.db.execute("SELECT * FROM factor_lineage ORDER BY 1,2").fetchall()
        for child,parent in (("a","d"),("b","d"),("c","d"),("e","e")):
            self.assertEqual(self.edge(child,parent),0)
        self.assertEqual(self.db.execute("SELECT * FROM factor_lineage ORDER BY 1,2").fetchall(),before)
        self.assertEqual(self.edge("c","b",ordinal=7),1)
        self.assertEqual(self.db.execute("SELECT ordinal FROM factor_lineage WHERE child_factor_instance_id='c' AND parent_factor_instance_id='b'").fetchone(),(7,))
        self.assertEqual(self.edge("f","d"),1)

    def test_malformed_historical_cycle_does_not_loop_or_delete_history(self):
        self.db.executemany("INSERT INTO factor_lineage VALUES(?,?,'legacy',0)", [("a","b"),("b","a")])
        self.assertEqual(self.edge("a","b"),0)
        self.assertEqual(self.edge("b","a"),0)
        self.assertEqual(self.edge("d","c"),1)
        self.assertEqual(self.db.execute("SELECT COUNT(*) FROM factor_lineage").fetchone(),(3,))

    def test_legacy_corruption_stays_readable_but_cannot_authorize_new_lineage(self):
        self.db.executemany("INSERT INTO factor_lineage VALUES(?,?,'legacy',0)", [("a","b"),("b","a"),("c","d")])
        self.db.execute("UPDATE factor_instances SET acquired_world_tick = 2 WHERE factor_instance_id = 'd'")
        before = self.db.execute("SELECT * FROM factor_lineage ORDER BY 1,2").fetchall()
        self.assertEqual(self.edge("e", "a"), 0)  # parent leads into a retained cycle
        self.assertEqual(self.edge("a", "e"), 0)  # child already has a retained cycle
        self.assertEqual(self.edge("e", "c"), 0)  # parent's retained edge goes forward in time
        self.assertEqual(self.edge("c", "e"), 0)  # child's retained edge goes forward in time
        self.assertEqual(self.db.execute("SELECT * FROM factor_lineage ORDER BY 1,2").fetchall(), before)
        self.assertEqual(self.edge("e", "f"), 1)  # unrelated healthy Factors still work

    def test_chronology_requires_both_factors_and_a_nonfuture_parent(self):
        self.db.execute("UPDATE factor_instances SET acquired_world_tick = 2 WHERE factor_instance_id = 'b'")
        self.assertEqual(self.edge("a", "b"), 0)
        self.assertEqual(self.edge("b", "a"), 1)
        self.assertEqual(self.edge("d", "c"), 1)
        self.assertEqual(self.edge("e", "missing"), 0)
        self.assertEqual(self.edge("missing", "a"), 0)
        self.assertEqual(self.db.execute("SELECT COUNT(*) FROM factor_lineage").fetchone(), (2,))

    def test_caller_transaction_rolls_back_partial_acquisition(self):
        self.db.commit()
        self.db.execute("BEGIN")
        self.assertEqual(self.edge("b","a"),1)
        self.assertEqual(self.edge("a","b"),0)
        self.db.rollback()
        self.assertEqual(self.db.execute("SELECT COUNT(*) FROM factor_lineage").fetchone(),(0,))

if __name__ == "__main__":
    unittest.main()
