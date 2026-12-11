"""Portable call-path evidence for ordinary Gacha discovery and exact package choice."""
from pathlib import Path
import unittest

SOURCE=Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class GachaDiscoveryPublishedClosure(unittest.TestCase):
    def test_only_live_published_or_proven_legacy_sources_enter_discovery(self):
        src=(SOURCE/"Gacha/OGSharedGachaBannerDefinition.cpp").read_text()
        collect=src.split("::CollectWithSources(",1)[1].split("::FilterSchedules(",1)[0]
        self.assertLess(collect.index("Library->AcquireAssetConsumer(Asset,Host,SourceError)"),
                        collect.index("Schedules.Add(Definition->Schedule)"))
        self.assertLess(collect.index("ForBase(Host,LegacyPath,LegacyError)"),collect.index("LoadObject<"))
        self.assertIn("IsScheduleActive(Definition->Schedule,Tick)",collect)
        draw=src.split("::AcquireDrawSource(",1)[1]
        self.assertIn("CollectWithSources(Tick,Current,Error,nullptr,Host,&Sources)",draw)
        self.assertIn("Out=MoveTemp(*Source)",draw)
        self.assertNotIn("Library->Resolve",draw)

    def test_roster_does_not_render_old_cached_banner_without_current_exact_proof(self):
        ui=(SOURCE/"UI/OGGate12NativeRulerGacha.cpp").read_text()
        portrait=ui.split("::BuildGachaPortrait(",1)[1]
        self.assertLess(portrait.index("AcquireDrawSource(*Candidate,BannerWorldTick"),
                        portrait.index("const FOGGachaPoolEntry* Featured="))
        world=(SOURCE/"World/OGStartingRegionPresentation.cpp").read_text()
        self.assertIn("Collect(Core->GetCanonicalWorldTick(),Out,Error,nullptr,Core->GetOptionalPackageHost())",world)


if __name__=="__main__":
    unittest.main()
