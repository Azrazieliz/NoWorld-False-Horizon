"""Portable source contract for time-qualified effective Territory projections."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SERVICE = ROOT / "Source/OfflineGame/Private/World/OGTerritoryControlService.cpp"


class EffectiveClaimAsOfSourceTests(unittest.TestCase):
    def test_both_effective_projections_qualify_the_current_claim_at_query_tick(self):
        source = SERVICE.read_text(encoding="utf-8")
        for method in ("EvaluateEffectiveControl", "FindPreferredEffectiveTerritoryForRuler"):
            body = source.split(f"bool FOGTerritoryControlService::{method}(", 1)[1].split(
                "\nbool FOGTerritoryControlService::", 1
            )[0]
            self.assertIn("CurrentClaimCanProveAt(Claim, WorldTick)", body)
        self.assertIn("Claim.ClaimStartWorldTick <= WorldTick", source)
        self.assertIn("Claim.UpdatedWorldTick <= WorldTick", source)
        self.assertIn("Claim.EffectiveControlStartWorldTick <= WorldTick", source)


if __name__ == "__main__":
    unittest.main()
