"""Portable Junction chronology regression against the production SQLite UPSERT."""
from pathlib import Path
import sqlite3
import unittest

from test_territory_authority_atomicity import statement, writer

ROOT = Path(__file__).resolve().parents[3]
SERVICE = ROOT / "Source/OfflineGame/Private/World/OGRealityGraphService.cpp"


class JunctionHistoryTests(unittest.TestCase):
    def test_reopen_and_close_cannot_rewrite_later_transition(self):
        with sqlite3.connect(":memory:") as db:
            db.execute("PRAGMA foreign_keys=ON")
            for path in sorted((ROOT / "Database" / "Migrations").glob("*.sql")):
                db.executescript(path.read_text(encoding="utf-8"))
            db.executemany("INSERT INTO entities(id,kind) VALUES (?,?)",
                           (("a", "world"), ("b", "world"), ("j", "junction")))
            db.executemany("INSERT INTO reality_nodes(reality_entity_id,kind) VALUES (?,'world')",
                           (("a",), ("b",)))
            sql = statement(writer("OGSQLiteWorldStore.RealityTime.cpp", "UpsertJunction"))
            def save(state, opened, closed):
                return db.execute(sql, ("j", "a", "b", state, 9000, opened, closed, "{}")).rowcount
            self.assertEqual(save("open", 10, None), 1)
            self.assertEqual(save("closed", 10, 20), 1)
            self.assertEqual(save("open", 19, None), 0)
            self.assertEqual(save("closed", None, None), 0)
            self.assertEqual(save("open", 21, None), 1)
            self.assertEqual(save("closed", 10, 20), 0)
            self.assertEqual(save("closed", 21, 21), 1)
            self.assertEqual(db.execute("SELECT state,opened_world_tick,closed_world_tick FROM junctions")
                             .fetchone(), ("closed", 21, 21))

    def test_service_checks_chronology_before_retry_and_writer_rejects_reversed_interval(self):
        source = SERVICE.read_text(encoding="utf-8")
        for method in ("OpenJunction", "CloseJunction"):
            body = source.split(f"::{method}(", 1)[1].split("\nbool FOGRealityGraphService::", 1)[0]
            self.assertLess(body.index("Store.BeginTransaction("), body.index("Store.TryReadJunction("))
            self.assertLess(body.index("IsBeforeJunctionTransition(Junction, WorldTick)"),
                            body.index("Junction.State =="))
        body = writer("OGSQLiteWorldStore.RealityTime.cpp", "UpsertJunction")
        self.assertIn("Junction.ClosedWorldTick < Junction.OpenedWorldTick", body)
        self.assertIn("if (!BeginTransaction(OutError))", body)
        self.assertIn("sqlite3_changes(Database) == 1", body)


if __name__ == "__main__":
    unittest.main()
