"""Portable call-path check for dormant shared Gacha source opacity."""
from pathlib import Path
import unittest

PRIVATE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class GachaDormantSourceOpacityTests(unittest.TestCase):
    def test_inactive_shared_banner_cannot_disclose_or_veto_an_active_legacy_one(self):
        source = (PRIVATE / "Gacha/OGSharedGachaBannerDefinition.cpp").read_text()
        filter_, tail = source.split("::FilterSchedules(", 1)[1].split("::DisplayName(", 1)
        name, acquire = tail.split("::AcquireDrawSource(", 1)
        self.assertIn("IsScheduleActive(S,Tick)", filter_)
        self.assertIn("IsScheduleActive(Definition->Schedule,Tick)", name)
        self.assertIn("CompareScriptStruct(&Definition->Schedule.Banner,&Banner,0)", name)
        self.assertIn("if (!Collect(Tick,Current,Error)) return false;", acquire)
        self.assertIn("if (!IsScheduleActive(Shared->Schedule,Tick)) return true;", acquire)
        self.assertLess(acquire.index("if (!Collect"), acquire.index("return true;"))
        self.assertLess(acquire.index("IsScheduleActive"), acquire.index("AcquireConsumer"))
        ui = (PRIVATE / "UI/OGGate12NativeRulerGacha.cpp").read_text()
        self.assertEqual(ui.count("::DisplayName(*Banner,BannerWorldTick)"), 2)


if __name__ == "__main__":
    unittest.main()
