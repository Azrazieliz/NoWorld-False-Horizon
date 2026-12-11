"""Portable exact War front endpoint chronology and actual opening ownership."""
from pathlib import Path
import re
import sqlite3
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"
TICK = 2**53 + 1


class WarFrontSiteChronologyTests(unittest.TestCase):
    def test_new_front_must_use_real_existing_typed_geo_without_inferred_mapping(self):
        cpp = (SRC / "Persistence/OGSQLiteWorldStore.StrategyExpansion.cpp").read_text()
        writer = cpp.split("::UpsertWarFront(", 1)[1].split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        sql = "".join(re.findall(r'"([^"]*)"', writer))
        with sqlite3.connect(":memory:") as db:
            db.executescript("""
                CREATE TABLE entities(id TEXT PRIMARY KEY, created_world_tick);
                CREATE TABLE locations(location_entity_id TEXT PRIMARY KEY);
                CREATE TABLE reality_nodes(reality_entity_id TEXT PRIMARY KEY);
                CREATE TABLE war_fronts(front_entity_id TEXT PRIMARY KEY, war_entity_id TEXT,
                    location_entity_id TEXT, reality_entity_id TEXT, state TEXT,
                    start_world_tick INTEGER, end_world_tick INTEGER, state_json TEXT);
                INSERT INTO locations VALUES ('location');
                INSERT INTO reality_nodes VALUES ('reality');
            """)
            db.executemany("INSERT INTO entities VALUES (?,?)",
                           (("location", TICK), ("reality", TICK+1), ("wrong_kind", TICK)))
            def open_at(key, tick, location, reality):
                return db.execute(sql, (key,"war",location,reality,"active",tick,None,"{}")).rowcount
            self.assertEqual(open_at("wrong", TICK, "wrong_kind", None), 0)
            self.assertEqual(open_at("too_soon", TICK-1, "location", None), 0)
            self.assertEqual(open_at("exact", TICK, "location", None), 1)
            self.assertEqual(open_at("unborn_reality", TICK, "location", "reality"), 0)
            self.assertEqual(open_at("reality_only", TICK+1, None, "reality"), 1)
            self.assertEqual(open_at("both", TICK+1, "location", "reality"), 1)

    def test_native_service_records_actual_opening_and_never_issues_to_ended_front(self):
        cpp = (SRC / "World/OGFactionWarService.cpp").read_text()
        issue = cpp.split("::CreateWarFront(", 1)[1].split("::SetWarObjective(", 1)[0]
        self.assertIn('Event.EventType = TEXT("war.front_opened")', issue)
        self.assertLess(issue.index("Store.UpsertWarFront("), issue.index("Store.AppendWorldEvent("))
        self.assertLess(issue.index("Store.AppendWorldEvent("), issue.index("Store.CommitTransaction("))
        order = cpp.split("::IssueWarOrder(", 1)[1].split("::RecordWarOrderOutcome(", 1)[0]
        self.assertLess(order.index("Front.bHasEndWorldTick && WorldTick >= Front.EndWorldTick"),
                        order.index("Store.UpsertWarOrder("))


if __name__ == "__main__":
    unittest.main()
