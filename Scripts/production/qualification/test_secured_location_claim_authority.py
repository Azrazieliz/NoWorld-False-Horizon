"""Portable source contract for shared tactical/strategic secured Location proof."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class SecuredLocationClaimsTests(unittest.TestCase):
    def test_consumers_use_the_same_location_level_control_proof(self):
        for file in ("World/OGGatheringDispatch.cpp", "World/OGProjectService.cpp",
                     "Runtime/OGGameCoreRulerTurnCommands.cpp"):
            with self.subTest(file=file):
                self.assertIn(".HasSecuredControlAtLocation(", (ROOT / file).read_text(encoding="utf-8"))

    def test_foreign_claim_checked_across_all_live_territories(self):
        source = (ROOT / "World/OGTerritoryControlService.cpp").read_text(encoding="utf-8")
        self.assertIn("::HasSecuredControlAtLocation(", source)
        body = source.split("::HasSecuredControlAtLocation(", 1)[1].split(
            "\nbool FOGTerritoryControlService::", 1)[0]
        self.assertIn("ListActiveClaimsForLocation(LocationId, Claims, OutError, WorldTick)", body)
        self.assertIn("!IsEffectiveState(Claim.ControlState) || !CurrentClaimCanProveAt(Claim, WorldTick)", body)
        self.assertLess(body.index("if (Claim.RulerId != RulerId) return true;"),
                        body.index("Claim.TerritoryId == RequiredTerritoryId"))
        self.assertIn("bOutSecured = bHasOwnedClaim;", body)


if __name__ == "__main__":
    unittest.main()
