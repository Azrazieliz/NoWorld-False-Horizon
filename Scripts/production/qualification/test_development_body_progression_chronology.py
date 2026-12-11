from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Progression/OGCharacterDevelopmentService.cpp"


class DevelopmentBodyProgressionChronologyTests(unittest.TestCase):
    def test_scoped_quote_proves_body_rank_and_reinforcement_before_cost_and_grants(self):
        cpp = SOURCE.read_text(encoding="utf-8")
        preview, apply = cpp.split("::Preview(", 1)[1].split("::Apply(", 1)
        markers = ("RequireCanonicalDevelopmentBody(", "ValidateCurrentVersionAt(",
                   "R.UpdatedWorldTick>AsOfWorldTick.GetValue()", "ValidateObservationTick(Rank,",
                   "const int32 AttainedLevel", "Out.Result = M")
        locations = [preview.index(marker) for marker in markers]
        self.assertEqual(locations, sorted(locations))
        self.assertIn("Store,M,AsOfWorldTick.GetValue(),Error", preview)
        self.assertIn("Preview(RulerId, ManifestationId, D, Quote, Error, Tick)", apply)
