"""Portable SQLite regression for physical Location/Territory coverage proof."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Sovereignty.cpp"


class LocationClaimCoverageTests(unittest.TestCase):
    def test_explicit_zero_coverage_does_not_confer_or_contest_control(self):
        source = SOURCE.read_text(encoding="utf-8").split("::ListActiveClaimsForLocation(", 1)[1]
        literals = source.split("ReadClaimIds(", 1)[1].split("{LocationId.ToString(),", 1)[0]
        sql = "".join(json.loads(t) for t in re.findall(r'"[^"\n]*"', literals))
        with sqlite3.connect(":memory:") as db:
            db.execute("PRAGMA foreign_keys=ON")
            for migration in sorted((ROOT / "Database/Migrations").glob("*.sql")):
                db.executescript(migration.read_text(encoding="utf-8"))
            for key, kind in (("l","location"),("u","location"),("a","ruler"),("b","ruler"),
                              ("t1","territory"),("t2","territory"),("c1","territory_claim"),("c2","territory_claim")):
                db.execute("INSERT INTO entities(id,kind) VALUES (?,?)", (key, kind))
            db.executemany("INSERT INTO locations(location_entity_id,kind) VALUES (?,'region')", (("l",),("u",)))
            for territory, ruler, site, claim, coverage in (("t1","a","l","c1",10000),("t2","b","u","c2",0)):
                db.execute("INSERT INTO territories(territory_entity_id,ruler_entity_id,root_location_entity_id) "
                           "VALUES (?,?,?)", (territory,ruler,site))
                db.execute("INSERT INTO territory_claims(claim_entity_id,territory_entity_id,ruler_entity_id,"
                           "claim_kind,control_state,claim_start_world_tick,updated_world_tick) VALUES (?,?,?,'control','controlled',1,1)", (claim,territory,ruler))
                db.execute("INSERT INTO location_territories(location_entity_id,territory_entity_id,coverage_bps) "
                           "VALUES ('l',?,?)", (territory,coverage))
            self.assertEqual(db.execute(sql, ("l", "99")).fetchall(), [("c1",)])
            # A genuinely positive partial overlap remains recognized.
            db.execute("UPDATE location_territories SET coverage_bps=1 WHERE territory_entity_id='t2'")
            self.assertEqual(db.execute(sql, ("l", "99")).fetchall(), [("c1",), ("c2",)])
            db.execute("UPDATE location_territories SET coverage_bps=0 WHERE territory_entity_id='t1'")
            self.assertEqual(db.execute(sql, ("l", "99")).fetchall(), [("c2",)])
            # Current geography cannot prove a Location, Territory or claim before its birth.
            db.execute("UPDATE entities SET created_world_tick=4 WHERE id='l'")
            db.execute("UPDATE entities SET created_world_tick=8 WHERE id='t2'")
            db.execute("UPDATE entities SET created_world_tick=10 WHERE id='c2'")
            for tick in (3, 5, 9):
                self.assertEqual(db.execute(sql, ("l", str(tick))).fetchall(), [])
            self.assertEqual(db.execute(sql, ("l", "10")).fetchall(), [("c2",)])
            db.execute("UPDATE territory_claims SET updated_world_tick=11 WHERE claim_entity_id='c2'")
            self.assertEqual(db.execute(sql, ("l", "10")).fetchall(), [])
            self.assertEqual(db.execute(sql, ("l", "11")).fetchall(), [("c2",)])
            db.execute("UPDATE entities SET created_world_tick=12 WHERE id='b'")
            self.assertEqual(db.execute(sql, ("l", "11")).fetchall(), [])
            self.assertEqual(db.execute(sql, ("l", "12")).fetchall(), [("c2",)])
            self.assertEqual(db.execute("SELECT COUNT(*) FROM location_territories").fetchone()[0], 2)

    def test_exact_claim_timestamps_are_checked_before_projection(self):
        reader = SOURCE.read_text().split("::TryReadTerritoryClaim(",1)[1]
        timeline = reader.split("bOutFound = true",1)[0].split("using OGSQLiteExactInteger::InRange;",1)[1]
        for field in ("InRange(Statement, 5, 0, MAX_int64)", "InRange(Statement, 9, Start, MAX_int64)",
                      "InRange(Statement, 6, Start, Updated)", "InRange(Statement, 7,",
                      "bDeadline && (!bDisplaced || !InRange(Statement, 8"):
            self.assertIn(field, timeline)



if __name__ == "__main__":
    unittest.main()
