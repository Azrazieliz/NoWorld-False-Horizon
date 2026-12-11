from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Progression"


class GrandMRBreakthroughChronologyTests(unittest.TestCase):
    def test_exact_grand_and_development_sources_restrict_backdated_breakthrough(self):
        cpp = (SOURCE / "OGHigherOrderProgressionService.cpp").read_text()
        proof = cpp.split("bool CheckAuthoredMRChronology(", 1)[1]
        proof = proof.split("bool CheckOwnedProgression(", 1)[0]
        self.assertIn('FName Grand(TEXT("character.grand_convergence"))', proof)
        self.assertIn('FName(TEXT("character.development_applied")),Grand', proof)
        self.assertIn("Event.WorldTick <= Tick) { ReachedTick=true; break; }", proof)
        self.assertNotIn("Event.WorldTick <= Tick) return true", proof)
        self.assertIn("Row.ResultManifestationId==Copy.ManifestationId", proof)
        self.assertIn("Row.RuleId==FOGContentId(Rule) && Row.WorldTick==Event.WorldTick", proof)
        self.assertIn("CheckAuthoredMRChronology(Store,Copy,State.BreakthroughWorldTick", cpp)
        event = (SOURCE / "OGGrandConvergenceService.cpp").read_text()
        self.assertIn('SetStringField(TEXT("previous_rarity"),bResultFound?ExistingResult.CurrentRarity', event)
        self.assertIn('SetStringField(TEXT("result_rarity"),ResultManifestation.CurrentRarity', event)
