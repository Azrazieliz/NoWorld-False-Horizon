"""Portable regressions for canonical Reality and Time Domain parent integrity."""
from pathlib import Path
import sqlite3
import unittest

from test_territory_authority_atomicity import statement, writer

ROOT = Path(__file__).resolve().parents[3]


class RealityTimeTopologyTests(unittest.TestCase):
    def exercise(self, table, column, kind, method, values):
        with sqlite3.connect(":memory:") as db:
            db.execute("PRAGMA foreign_keys=ON")
            for path in sorted((ROOT / "Database" / "Migrations").glob("*.sql")):
                db.executescript(path.read_text(encoding="utf-8"))
            body = writer("OGSQLiteWorldStore.RealityTime.cpp", method)
            sql = statement(body)
            write_entity = statement(writer("OGSQLiteWorldStore.cpp", "UpsertEntity"))

            def save(identifier, parent):
                db.execute(sql, (identifier, parent, *values))
                return db.execute("SELECT changes()").fetchone()[0]

            for child, parent in (("root", None), ("leaf", "root"), ("mount", None)):
                db.execute(write_entity, (child, kind, 0, "{}"))
                self.assertEqual(save(child, parent), 1)
            db.commit()
            db.execute("BEGIN")
            db.execute(write_entity, ("unrelated", kind, 1, "{}"))
            local_frame = "if (!BeginTransaction(OutError))" in body
            if local_frame:
                db.execute("SAVEPOINT attempted_reparent")
            db.execute(write_entity, ("root", kind, 1, "{}"))
            applied = save("root", "leaf")
            if local_frame and not applied:
                db.execute("ROLLBACK TO attempted_reparent")
                db.execute("RELEASE attempted_reparent")
            self.assertEqual(applied, 0)
            db.commit()
            self.assertEqual(db.execute("SELECT id, revision FROM entities WHERE id IN ('root','unrelated') "
                                        "ORDER BY id").fetchall(), [("root", 0), ("unrelated", 0)])

            # Old malformed ancestry must not accept another attachment; detaching
            # one edge restores the chain without deleting its nodes or history.
            db.execute(f"UPDATE {table} SET parent_{column}='leaf' WHERE {column}='root'")
            self.assertEqual(save("mount", "leaf"), 0)
            self.assertEqual(save("root", None), 1)
            self.assertEqual(save("mount", "leaf"), 1)
            self.assertEqual(save("mount", "missing"), 0)

    def test_time_domain(self):
        self.exercise("time_domains", "time_domain_entity_id", "time_domain", "UpsertTimeDomain",
                      (1, 1, 0, 0, None, "{}"))

    def test_reality(self):
        self.exercise("reality_nodes", "reality_entity_id", "reality_node", "UpsertRealityNode",
                      ("world", None, None, None, "{}"))


if __name__ == "__main__":
    unittest.main()
