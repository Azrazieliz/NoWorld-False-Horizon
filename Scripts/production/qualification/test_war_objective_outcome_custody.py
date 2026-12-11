"""Portable SQLite tests against the production War objective upsert."""
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]


class WarObjectiveOutcomeCustody(unittest.TestCase):
    def test_terminal_war_permits_exact_replay_but_no_new_or_rewritten_objective(self):
        cpp = (ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.StrategyExpansion.cpp").read_text()
        writer = cpp.split("::UpsertWarObjective(", 1)[1].split("::ListWarObjectives(", 1)[0]
        sql = "".join(re.findall(r'"([^"]*)"', writer.split("const char* Sql =", 1)[1].split(
            "if (sqlite3_prepare_v2", 1)[0]))
        migration = (ROOT / "Database/Migrations/0012_strategy.sql").read_text()
        prefix = "CREATE TABLE IF NOT EXISTS war_objectives"
        with sqlite3.connect(":memory:") as db:
            db.executescript("CREATE TABLE wars(war_entity_id TEXT PRIMARY KEY, status INTEGER);"
                             "INSERT INTO wars VALUES ('war', 0);"
                             + prefix + migration.split(prefix, 1)[1].split(";", 1)[0] + ";")
            def save(objective="capture", target=None, priority=1, status="active", state="{}"):
                return db.execute(sql, ("war", "", objective, target, priority, status, state)).rowcount

            self.assertEqual(save(), 1)
            self.assertEqual(save(status="completed", state='{"evidence":"actual"}'), 1)
            db.execute("UPDATE wars SET status=1")
            self.assertEqual(save(status="completed", state='{"evidence":"actual"}'), 1)
            self.assertEqual(save("late"), 0)
            self.assertEqual(save(target="replacement"), 0)
            self.assertEqual(save(priority=2), 0)
            self.assertEqual(save(status="active", state='{"evidence":"actual"}'), 0)
            self.assertEqual(save(status="completed", state='{"evidence":"changed"}'), 0)
            self.assertEqual(db.execute("SELECT objective_content_id, target_entity_id, priority, "
                                        "status, state_json FROM war_objectives").fetchall(),
                             [("capture", None, 1, "completed", '{"evidence":"actual"}')])
        self.assertIn("sqlite3_changes(Database) == 1", writer)


if __name__ == "__main__":
    unittest.main()
