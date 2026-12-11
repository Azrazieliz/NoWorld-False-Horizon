"""Portable exact chronology for War declaration and canonical participant joins."""
from pathlib import Path
import re
import sqlite3
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"
TICK = 2**53 + 1


def actual_sql(file, method):
    cpp = (SRC / "Persistence" / file).read_text()
    writer = cpp.split(f"::{method}(", 1)[1].split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
    return "".join(re.findall(r'"([^"]*)"', writer))


class WarBeginCausalWorldTests(unittest.TestCase):
    def test_future_or_invalid_facts_cannot_authorize_initial_targets_and_join_dates(self):
        war = actual_sql("OGSQLiteWorldStore.Strategy.cpp", "UpsertWar")
        join = actual_sql("OGSQLiteWorldStore.StrategyExpansion.cpp", "UpsertWarParticipantHistory")
        body = (SRC / "Persistence/OGSQLiteWorldStore.Strategy.cpp").read_text().split("::UpsertWar(", 1)[1]
        roster = "".join(re.findall(r'"([^"]*)"', body.split("const char* InsertSql =", 1)[1].split(
            "sqlite3_prepare_v2", 1)[0]))
        with sqlite3.connect(":memory:") as db:
            db.executescript("""
                CREATE TABLE entities(id TEXT PRIMARY KEY, created_world_tick);
                CREATE TABLE factions(faction_entity_id TEXT PRIMARY KEY);
                CREATE TABLE war_participants(war_entity_id TEXT, faction_entity_id TEXT,
                    side_index INTEGER, primary_participant INTEGER);
                CREATE TABLE wars(war_entity_id TEXT PRIMARY KEY,status INTEGER,objective_type TEXT,
                    objective_target_entity_id TEXT,start_world_tick INTEGER,end_world_tick INTEGER,resolution_json TEXT);
                CREATE TABLE war_participant_history(war_entity_id TEXT,faction_entity_id TEXT,
                    side_index INTEGER,joined_world_tick INTEGER,left_world_tick INTEGER,reason TEXT,
                    PRIMARY KEY(war_entity_id,faction_entity_id,joined_world_tick));
                CREATE TABLE war_fronts(war_entity_id TEXT,start_world_tick INTEGER,end_world_tick INTEGER);
                CREATE TABLE war_orders(war_entity_id TEXT,issued_world_tick INTEGER);
                INSERT INTO factions VALUES ('faction');
            """)
            db.executemany("INSERT INTO entities VALUES (?,?)", (("target", TICK+1),("faction", TICK+2)))
            self.assertEqual(db.execute(war, ("early",0,"hold","target",TICK,0,"{}")).rowcount, 0)
            self.assertEqual(db.execute(war, ("native",0,"hold","target",TICK+1,0,"{}")).rowcount, 1)
            self.assertEqual(db.execute(war, ("open",0,"pressure",None,TICK,0,"{}")).rowcount, 1)
            self.assertEqual(db.execute(roster, ("native","faction",0,1,1,TICK+1)).rowcount, 0)
            self.assertEqual(db.execute(roster, ("native","faction",0,1,1,TICK+2)).rowcount, 1)
            self.assertEqual(db.execute(join, ("native","faction",0,TICK+1,None,None)).rowcount, 0)
            self.assertEqual(db.execute(join, ("native","faction",0,TICK+2,None,None)).rowcount, 1)
            db.execute("UPDATE entities SET created_world_tick='retained-bad' WHERE id='faction'")
            self.assertEqual(db.execute(join, ("native","faction",0,TICK+2,TICK+3,"withdraw")).rowcount, 1)
            self.assertEqual(db.execute(join, ("native","faction",0,TICK+4,None,None)).rowcount, 0)

    def test_live_declaration_cannot_rely_on_newer_alliance_even_if_inactive(self):
        cpp = (SRC / "World/OGFactionWarService.cpp").read_text()
        issue = cpp.split("::DeclareWar(", 1)[1].split("::ResolveWar(", 1)[0]
        self.assertLess(issue.index("bAllianceKnown && ExistingAlliance.UpdatedWorldTick > WorldTick"),
                        issue.index("bAllianceKnown &&\n        ExistingAlliance.bActive"))
        self.assertLess(issue.index("Store.UpsertWarParticipantHistory("), issue.index("Store.AppendWorldEvent("))
        self.assertLess(issue.index("Store.AppendWorldEvent("), issue.index("Store.CommitTransaction("))


if __name__ == "__main__":
    unittest.main()
