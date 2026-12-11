"""Actual SQLite issuance plus ordinary strategic Army command custody."""
from pathlib import Path
import re
import sqlite3
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"
TICK = 2**53 + 1


class WarOrderActorCustodyTests(unittest.TestCase):
    def test_strategic_command_can_only_order_selected_army_under_direct_faction_authority(self):
        src = (SRC / "Runtime/OGFoundationStrategicRuntime.cpp").read_text()
        execution = src.split("Result.bChanged = true;", 1)[1]
        branch = execution.split("case EOGFoundationStrategicAction::IssueWarOrder:", 1)[1].split(
            "case EOGFoundationStrategicAction::RecordWarOrderOutcome:", 1)[0]
        for proof in ("CheckWar(Store, Context", "C.TargetId != Context.ArmyId",
                      "Store.TryReadArmy(Context.ArmyId", "Army.FactionId != Context.FactionId"):
            self.assertLess(branch.index(proof), branch.index(".IssueWarOrder("))

    def test_actual_sql_requires_participants_born_when_order_was_issued(self):
        src = (SRC / "Persistence/OGSQLiteWorldStore.StrategyExpansion.cpp").read_text()
        writer = src.split("::UpsertWarOrder(", 1)[1].split("const char* Sql =", 1)[1].split(
            "sqlite3_prepare_v2", 1)[0]
        sql = "".join(re.findall(r'"([^"]*)"', writer))
        with sqlite3.connect(":memory:") as db:
            db.executescript("""
                CREATE TABLE entities(id TEXT PRIMARY KEY, created_world_tick);
                CREATE TABLE war_orders(order_entity_id TEXT PRIMARY KEY, war_entity_id TEXT,
                    front_entity_id TEXT, issuer_entity_id TEXT, recipient_entity_id TEXT,
                    intent_content_id TEXT, constraints_json TEXT, issued_world_tick INTEGER,
                    outcome_state TEXT, outcome_json TEXT);
            """)
            db.executemany("INSERT INTO entities VALUES (?,?)", (("issuer", TICK), ("receiver", TICK+1)))
            def issue(id, tick, status="pending"):
                return db.execute(sql, (id,"war",None,"issuer","receiver","intent","{}",tick,status,"{}")).rowcount
            self.assertEqual(issue("future-receiver", TICK), 0)
            self.assertEqual(issue("real", TICK+1), 1)
            db.execute("UPDATE entities SET created_world_tick=? WHERE id='issuer'", (TICK+2,))
            self.assertEqual(issue("future-issuer", TICK+1), 0)
            self.assertEqual(issue("real", TICK+1, "resolved"), 1)  # retained imported order can still settle
            db.execute("UPDATE entities SET created_world_tick='not-a-tick' WHERE id='issuer'")
            self.assertEqual(issue("bad", TICK+9), 0)


if __name__ == "__main__":
    unittest.main()
