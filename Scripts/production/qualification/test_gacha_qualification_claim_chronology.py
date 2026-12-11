"""Portable authority contract for irreversible Gacha access projection."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Gacha/OGRulerGachaAccessService.cpp"


class GachaQualificationClaimChronologyTests(unittest.TestCase):
    def test_future_claim_snapshots_neither_qualify_nor_reset_existing_continuity(self):
        body = SOURCE.read_text(encoding="utf-8").split("::RefreshGachaQualification(", 1)[1]
        admission = body.split("for (const FOGTerritoryClaimRecord& Claim", 1)[1].split(
            "const bool bEffective", 1)[0]
        self.assertIn("Claim.ClaimStartWorldTick > WorldTick", admission)
        self.assertIn("Claim.UpdatedWorldTick > WorldTick", admission)
        self.assertIn("Claim.EffectiveControlStartWorldTick > WorldTick", admission)
        self.assertIn("Claim.DisplacedWorldTick > WorldTick", admission)
        self.assertIn("return Rollback();", admission)
        self.assertLess(body.index("if (Access.bPermanentlyUnlocked)"), body.index(admission))
        self.assertLess(body.index(admission), body.index("WorldTime.HasStrictlyMoreThanCalendarDuration("))
        self.assertLess(body.index(admission), body.index("Store.UpsertRulerGachaAccess("))


if __name__ == "__main__":
    unittest.main()
