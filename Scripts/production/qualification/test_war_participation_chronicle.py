"""Portable SQLite tests against the actual saved War participant interval writer."""
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]


class WarParticipationChronicle(unittest.TestCase):
    def test_settlement_does_not_allow_inserting_or_closing_a_historical_interval(self):
        cpp = (ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.StrategyExpansion.cpp").read_text()
        writer = cpp.split("::UpsertWarParticipantHistory(", 1)[1].split("::ListWarParticipantHistory(", 1)[0]
        sql = "".join(re.findall(r'"([^"]*)"', writer.split("const char* Sql =", 1)[1].split(
            "if (sqlite3_prepare_v2", 1)[0]))
        expected = "CREATE TABLE IF NOT EXISTS war_participant_history"
        migration = (ROOT / "Database/Migrations/0012_strategy.sql").read_text()
        with sqlite3.connect(":memory:") as db:
            db.executescript("CREATE TABLE wars(war_entity_id TEXT PRIMARY KEY, status INTEGER,"
                             "start_world_tick INTEGER,end_world_tick INTEGER);"
                             "INSERT INTO wars VALUES ('war',0,10,0);"
                             "CREATE TABLE entities(id TEXT PRIMARY KEY, created_world_tick INTEGER);"
                             "CREATE TABLE factions(faction_entity_id TEXT PRIMARY KEY);"
                             "INSERT INTO entities VALUES ('arrived',0),('departed',0),('late',0);"
                             "INSERT INTO factions VALUES ('arrived'),('departed'),('late');"
                             + expected + migration.split(expected, 1)[1].split(";", 1)[0] + ";")

            def save(faction, side=1, start=11, end=None, reason=""):
                return db.execute(sql, ("war", faction, side, start, end, reason)).rowcount

            self.assertEqual(save("arrived"), 1)
            self.assertEqual(save("departed"), 1)
            self.assertEqual(save("departed", end=15, reason="explicit exit"), 1)
            db.execute("UPDATE wars SET status=1,end_world_tick=20")
            self.assertEqual(save("arrived"), 1)
            self.assertEqual(save("departed", end=15, reason="explicit exit"), 1)
            self.assertEqual(save("late", start=12), 0)
            self.assertEqual(save("arrived", end=19, reason="fabricated exit"), 0)
            self.assertEqual(save("arrived", reason="fabricated reason"), 0)
            self.assertEqual(save("arrived", side=0), 0)
            self.assertEqual(db.execute("SELECT left_world_tick FROM war_participant_history "
                                        "WHERE faction_entity_id='arrived'").fetchone(), (None,))
        self.assertIn("sqlite3_changes(Database) == 1", writer)


if __name__ == "__main__":
    unittest.main()
