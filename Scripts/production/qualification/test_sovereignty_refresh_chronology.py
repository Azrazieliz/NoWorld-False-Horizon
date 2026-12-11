"""Portable source contract for rejecting unanswerable sovereignty refreshes."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SERVICE = ROOT / "Source/OfflineGame/Private/World/OGSovereigntyService.cpp"


class SovereigntyRefreshChronologyTests(unittest.TestCase):
    def test_refuses_to_persist_a_title_from_future_current_claim_state(self):
        body = SERVICE.read_text(encoding="utf-8").split("::RefreshSovereigntyState(", 1)[1]
        history_guard = body.split("const bool bEffective", 1)[0].split(
            "for (const FOGTerritoryClaimRecord& Claim", 1
        )[1]
        self.assertIn("Claim.ClaimStartWorldTick > WorldTick", history_guard)
        self.assertIn("Claim.UpdatedWorldTick > WorldTick", history_guard)
        self.assertIn("Claim.EffectiveControlStartWorldTick > WorldTick", history_guard)
        self.assertIn("Claim.DisplacedWorldTick > WorldTick", history_guard)
        self.assertIn("return false;", history_guard)
        self.assertLess(body.index("return false;", body.index(history_guard)),
                        body.index("Store.UpsertRulerSovereigntyState"))


if __name__ == "__main__":
    unittest.main()
