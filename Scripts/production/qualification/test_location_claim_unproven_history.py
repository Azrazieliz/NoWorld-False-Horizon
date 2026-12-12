"""Real SQLite checks for covered but historically unprovable claims."""
from pathlib import Path
import json
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
SRC = ROOT / "Source/OfflineGame/Private"
TICK = 2**53 + 1


class LocationClaimUnprovenHistoryTests(unittest.TestCase):
    def setUp(self):
        cpp = (SRC / "Persistence/OGSQLiteWorldStore.Sovereignty.cpp").read_text()
        body = cpp.split("bool FOGSQLiteWorldStore::HasUnprovenLocationClaimState(", 1)[1]
        snippet = body.split("ReadClaimIds(", 1)[1].split("{LocationId.ToString(),", 1)[0]
        self.sql = "".join(json.loads(s) for s in re.findall(r'"[^"\n]*"', snippet))
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        for path in sorted((ROOT / "Database/Migrations").glob("*.sql")):
            self.db.executescript(path.read_text())
        for entity, kind in (("l","location"),("u","location"),("a","ruler"),("b","ruler"),
                             ("t","territory"),("p","territory"),("ac","territory_claim"),("bc","territory_claim")):
            self.db.execute("INSERT INTO entities(id,kind,created_world_tick) VALUES (?,?,?)", (entity,kind,TICK-1))
        self.db.execute("INSERT INTO locations(location_entity_id,kind) VALUES ('l','region'),('u','region')")
        for territory, ruler, site, claim in (("t","a","l","ac"),("p","b","u","bc")):
            self.db.execute("INSERT INTO territories(territory_entity_id,ruler_entity_id,root_location_entity_id) "
                            "VALUES (?,?,?)",(territory,ruler,site))
            self.db.execute("INSERT INTO territory_claims(claim_entity_id,territory_entity_id,ruler_entity_id,"
                            "claim_kind,control_state,claim_start_world_tick,updated_world_tick) "
                            "VALUES (?,?,?,'control','lost',?,?)", (claim,territory,ruler,TICK-1,TICK+1))
            self.db.execute("INSERT INTO location_territories(location_entity_id,territory_entity_id,coverage_bps) "
                            "VALUES ('l',?,?)", (territory,1))

    def uncertain(self, at, ruler="a", owned=False, required="t"):
        return bool(self.db.execute(self.sql, ("l", str(at), ruler, str(int(owned)), required)).fetchall())

    def test_future_lost_rival_cannot_be_treated_as_historically_absent(self):
        self.assertTrue(self.uncertain(TICK, owned=True))
        self.assertFalse(self.uncertain(TICK+1, owned=True))
        self.db.execute("UPDATE entities SET created_world_tick=? WHERE id='bc'",(TICK+1,))
        self.assertFalse(self.uncertain(TICK, owned=True))

    def test_unknown_own_claim_is_needed_only_without_known_qualifying_claim(self):
        self.db.execute("UPDATE location_territories SET coverage_bps=0 WHERE territory_entity_id='p'")
        self.assertTrue(self.uncertain(TICK))
        self.assertFalse(self.uncertain(TICK, owned=True))
        self.assertFalse(self.uncertain(TICK, required="p"))
        self.assertTrue(self.uncertain(TICK, ruler="", required=""))  # unique first-return cannot assume one claim
        self.db.execute("UPDATE territory_claims SET claim_start_world_tick=? WHERE claim_entity_id='ac'",(TICK+1,))
        self.assertFalse(self.uncertain(TICK))

    def test_exact_consumers_do_not_convert_relevant_unknown_to_success_or_failure(self):
        cpp = (SRC / "World/OGTerritoryControlService.cpp").read_text()
        secured, anchor = cpp.split("bool FOGTerritoryControlService::HasSecuredControlAtLocation(", 1)[1].split(
            "bool FOGTerritoryControlService::FindUniqueEffectiveTerritoryAtLocation(", 1)
        self.assertIn("if (Claim.RulerId != RulerId)", secured)
        self.assertLess(secured.index("!JointSovereignties.Contains(Joint)) return true;"),
                        secured.index("Store.HasUnprovenLocationClaimState("))
        self.assertLess(secured.index("if (bUnproven)"), secured.index("bOutSecured = bHasOwnedClaim;"))
        self.assertLess(anchor.index("HasSecuredControlAtLocation("), anchor.index("Store.HasUnprovenLocationClaimState("))
        self.assertLess(anchor.index("if (bUnproven) return true;"), anchor.index("OutTerritoryId = Effective->TerritoryId;"))
        self.assertLess(anchor.index("Store.HasUnprovenLocationClaimState("),
                        anchor.index("OutTerritoryId = Effective->TerritoryId;"))


if __name__ == "__main__":
    unittest.main()
