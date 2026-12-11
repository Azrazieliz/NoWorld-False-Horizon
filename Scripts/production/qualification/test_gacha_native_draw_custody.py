"""Portable wiring for pinned production Gacha command authority."""
from pathlib import Path
import unittest

WORLD = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class GachaNativeDrawCustodyTests(unittest.TestCase):
    def test_both_paid_routes_pin_owner_exact_banner_tick_and_seed_through_lease(self):
        canvas = (WORLD / "OGStartingRegionPresentation.cpp").read_text(encoding="utf-8")
        canvas = canvas.split("bool AOGWorldPresentationHud::ExecuteActiveGachaDraw(",1)[1].split(
            "bool AOGWorldPresentationHud::",1)[0]
        reviewed = (WORLD / "OGNativeGachaReview.cpp").read_text(encoding="utf-8")
        for text, draw in ((canvas, "PullBatch(DrawBanner,DrawRuler"),
                           (reviewed, "PullBatchReviewed(DrawBanner,DrawRuler")):
            self.assertLess(text.index("TGuardValue<bool> Guard(bReviewedGachaDrawInFlight,true)"),
                            text.index("SelectInstalledGachaBanner("))
            self.assertLess(text.index("const FOGEntityId DrawRuler"),text.index("SelectInstalledGachaBanner("))
            self.assertLess(text.index("const FOGGachaBannerDefinition DrawBanner"),text.index("AcquireDrawSource(DrawBanner"))
            final = text.split("AcquireDrawSource(DrawBanner",1)[1].split(draw,1)[0]
            self.assertIn("Session->BoundRulerId!=DrawRuler",final)
            self.assertIn("Core->GetCanonicalWorldTick()!=Tick",final)
            self.assertIn("GachaCommandSeed!=DrawSeed",final)
            self.assertIn("CompareScriptStruct(&ActiveGachaBanner,&DrawBanner,0)",final)
            self.assertIn("Tick,DrawSeed,Count",text.split(draw,1)[1])
            self.assertIn("GachaSeedsByBanner.Add(DrawBanner.BannerId,GachaCommandSeed)",text)


if __name__ == "__main__":
    unittest.main()
