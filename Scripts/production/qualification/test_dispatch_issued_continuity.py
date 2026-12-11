"""Portable SQLite verification of the production Dispatch conflict predicate."""
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = (ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Strategy.cpp").read_text()
METHOD = SOURCE.split("bool FOGSQLiteWorldStore::UpsertDispatch(", 1)[1]
SQL = "".join(re.findall(r'"([^"]*)"', METHOD.split("const char* Sql =", 1)[1].split(
    "if (sqlite3_prepare_v2", 1)[0]))


class DispatchContinuityTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys = ON")
        for p in sorted((ROOT / "Database/Migrations").glob("*.sql")):
            self.db.executescript(p.read_text())
        self.db.executemany("INSERT INTO entities(id, kind, created_world_tick) VALUES(?, 'test', 0)",
                            [(x,) for x in ("dispatch", "owner", "target", "other")])

    def persist(self, status, tick=20, target="target", seed=1, result="{}", delay=None):
        return self.db.execute(SQL, ("dispatch", "owner", target, 1, status, 10, tick,
                                     100, 5000, "{}", "", delay, seed, result)).rowcount

    def test_active_plan_can_refresh_before_terminal_commit(self):
        self.assertEqual(self.persist(1), 1)
        self.assertEqual(self.persist(1, target="other"), 1)
        self.assertEqual(self.persist(1, tick=23, delay=23), 1)
        self.assertEqual(self.persist(2, tick=23), 1)

    def test_terminal_row_cannot_reopen_or_rewrite_outcome(self):
        self.assertEqual(self.persist(1), 1)
        self.assertEqual(self.persist(2, result='{"event":"delivered"}'), 1)
        self.assertEqual(self.persist(1), 0)
        self.assertEqual(self.persist(3), 0)
        self.assertEqual(self.persist(2, target="other", result='{"event":"delivered"}'), 0)
        self.assertEqual(self.persist(2, tick=21, result='{"event":"delivered"}'), 0)
        self.assertEqual(self.persist(2, result='{"event":"rewritten"}'), 0)
        self.assertEqual(self.persist(2, result='{"event":"delivered"}'), 1)

    def test_typed_ordered_party_is_locked_before_first_mutation(self):
        self.assertIn("ExistingDispatch.ParticipantEntityIds != Dispatch.ParticipantEntityIds", METHOD)
        self.assertLess(METHOD.index("ExistingDispatch.ParticipantEntityIds != Dispatch.ParticipantEntityIds"),
                        METHOD.index("if (!UpsertEntity("))


if __name__ == "__main__":
    unittest.main()
