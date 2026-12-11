"""Portable SQLite/source coverage of exact Dispatch geographic and discovery chronology."""
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class DispatchGeographyAsOfTests(unittest.TestCase):
    def test_persisted_location_birth_is_read_as_an_exact_tick(self):
        src = (ROOT / "Persistence/OGSQLiteWorldStore.World.cpp").read_text()
        body = src.split("bool FOGSQLiteWorldStore::TryReadLocation(", 1)[1]
        sql = "".join(re.findall(r'"([^"]*)"', body.split("const char* Sql =", 1)[1].split(
            "if (sqlite3_prepare_v2", 1)[0]))
        db = sqlite3.connect(":memory:")
        self.addCleanup(db.close)
        db.executescript("""
            CREATE TABLE entities(id TEXT PRIMARY KEY, created_world_tick INTEGER, state_json TEXT DEFAULT '{}');
            CREATE TABLE locations(location_entity_id TEXT, parent_location_entity_id TEXT, kind TEXT,
                territory_entity_id TEXT, physically_accessible INTEGER);
            INSERT INTO entities(id, created_world_tick) VALUES ('site', 9007199254740993);
            INSERT INTO locations VALUES ('site',NULL,'site',NULL,1);
        """)
        self.assertEqual(db.execute(sql, ("site",)).fetchone()[4], 9007199254740993)
        self.assertIn("sqlite3_column_type(Statement, 4) != SQLITE_INTEGER", body)

    def test_live_quote_does_not_borrow_future_geography_or_knowledge(self):
        plan = (ROOT / "World/OGDispatchAuthored.cpp").read_text()
        self.assertIn("TryReadLocationKnowledge(Quote.RulerId,D.TargetLocationId,bKnown,Level,Error,Tick)", plan)
        self.assertIn("Target.CreatedWorldTick>Tick", plan)
        self.assertIn("Location.CreatedWorldTick <= Order.ResolveWorldTick", plan)
        reader = (ROOT / "World/OGSharedWorldStateService.cpp").read_text()
        self.assertIn("Fact.UpdatedWorldTick > AsOfWorldTick", reader)
        self.assertIn("Fact.EvidenceWorldTick > AsOfWorldTick", reader)

    def test_only_objectives_requiring_access_consume_as_of_geometry(self):
        plan = (ROOT / "World/OGDispatchAuthored.cpp").read_text()
        objectives = plan.split("bool EvaluateDispatchObjectives(",1)[1].split("bool OGDispatchAuthored::Validate(",1)[0]
        self.assertIn("TOptional<bool> Accessible",objectives)
        self.assertLess(objectives.index("FindDispatchEvidence("),
                        objectives.index("bHasRequiredEvidence && bNeedsAccess && !Accessible.IsSet()"))
        self.assertIn("bHasRequiredEvidence && (!bNeedsAccess || Accessible.Get(false))",objectives)
        resolver = plan.split("bool OGDispatchAuthored::Evaluate(",1)[1]
        self.assertIn("Location.LatestGeometryWorldTick <= Order.ResolveWorldTick",resolver)
        self.assertIn("Policy.MandatoryObjectives,Accessible",resolver)
        self.assertIn("Accessible,bSecondary,ObjectiveResults,Error",resolver)
        self.assertLess(resolver.index("Policy.MandatoryObjectives,Accessible"),
                        resolver.index("Store.SetResourceBalance("))



if __name__ == "__main__":
    unittest.main()
