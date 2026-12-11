"""Portable SQLite tests against the actual Project phase canonical writer."""
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = (ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.StrategyExpansion.cpp").read_text()


class TerminalProjectPhaseCustodyTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        migration = (ROOT / "Database/Migrations/0012_strategy.sql").read_text()
        prefix = "CREATE TABLE IF NOT EXISTS project_phases"
        self.db.executescript(prefix + migration.split(prefix, 1)[1].split(";", 1)[0] + ";")
        writer = SOURCE.split("bool FOGSQLiteWorldStore::UpsertProjectPhase(", 1)[1].split(
            "bool FOGSQLiteWorldStore::ListProjectPhases(", 1)[0]
        self.writer = writer
        self.sql = "".join(re.findall(r'"([^"]*)"', writer.split("const char* Sql =", 1)[1].split(
            "if (sqlite3_prepare_v2", 1)[0]))

    def save(self, status, sequence=0, due=20, progress=0, payload="{}"):
        return self.db.execute(self.sql, ("project", "phase", sequence, status, 10, due, progress, payload)).rowcount

    def test_terminal_success_prevents_replaying_effects(self):
        self.assertEqual(self.save("planned"), 1)
        self.assertEqual(self.save("active", due=21, progress=200), 1)
        self.assertEqual(self.save("completed", due=21, progress=10000, payload='{"output":5}'), 1)
        self.assertEqual(self.save("planned"), 0)
        self.assertEqual(self.save("completed", due=21, progress=10000, payload='{"output":50}'), 0)
        self.assertEqual(self.save("completed", due=21, progress=10000, payload='{"output":5}'), 1)

    def test_other_terminal_outcomes_cannot_reopen_or_move(self):
        for state in ("Failed", "cancelled", "skipped"):
            self.db.execute("DELETE FROM project_phases")
            self.assertEqual(self.save(state), 1)
            self.assertEqual(self.save("active"), 0)
            self.assertEqual(self.save(state, due=22), 0)
            self.assertEqual(self.save(state), 1)
        self.assertIn("sqlite3_changes(Database) == 1", self.writer)


if __name__ == "__main__":
    unittest.main()
