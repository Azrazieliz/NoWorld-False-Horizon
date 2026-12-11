"""Portable wiring contract for actual Ruler territory observation."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class TerritoryProjectionObservation(unittest.TestCase):
    def test_control_projection_uses_one_observation_across_rulers(self):
        src = (SRC / "UI/OGUiViewModelService.cpp").read_text()
        projection = src.split("::BuildTerritory(", 1)[1].split("::BuildRecordsHub(", 1)[0]
        self.assertIn("Claim.UpdatedWorldTick > ObservationWorldTick", projection)
        evaluator = projection.split("TerritoryControl.EvaluateEffectiveControl(", 1)[1]
        self.assertLess(evaluator.index("ObservationWorldTick"), evaluator.index("Effective,"))
        self.assertNotIn("Claim.UpdatedWorldTick", evaluator)

    def test_both_live_ruler_projection_callers_supply_canonical_clock(self):
        for file in ("Runtime/OGGate12RulerSessionSubsystem.cpp", "World/OGStartingRegionPresentation.cpp"):
            call = (SRC / file).read_text().split("Ui.BuildTerritory(", 1)[1]
            self.assertIn("Core->GetCanonicalWorldTick()", call[:450])


if __name__ == "__main__":
    unittest.main()
