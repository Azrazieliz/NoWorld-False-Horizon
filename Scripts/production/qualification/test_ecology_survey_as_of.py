"""Portable wiring guard for time-effective survey proof on production paths."""
from pathlib import Path
import unittest

WORLD = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class EcologySurveyAsOfTests(unittest.TestCase):
    def test_consumers_use_their_canonical_world_tick_not_future_receipts(self):
        source = (WORLD / "OGEcologySourceState.cpp").read_text(encoding="utf-8")
        self.assertIn("Receipt.WorldTick <= AsOfWorldTick", source)
        self.assertIn("Prior.UpdatedWorldTick > Tick", source)
        for file, markers in {
            "OGEcologyHarvest.cpp": ("Owner, Core->GetCanonicalWorldTick(), bKnown",),
            "OGPackagedEcologySource.cpp": ("Store,Ruler,Tick,Known",),
            "OGGatheringDispatch.cpp": ("Order.OwnerEntityId, Order.ResolveWorldTick, bKnown", "Store, Ruler, Tick, bKnown"),
            "OGProjectService.cpp": ("Destination.IsKnownTo(Store, Project.OwnerEntityId, Phase.ResolveWorldTick",
                                     "Donor.IsKnownTo(Store, Project.OwnerEntityId, Phase.ResolveWorldTick"),
        }.items():
            text = (WORLD / file).read_text(encoding="utf-8")
            for marker in markers:
                self.assertIn(marker, text)


if __name__ == "__main__":
    unittest.main()
