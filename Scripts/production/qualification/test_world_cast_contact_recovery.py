"""Portable custody checks for persisted World cast payment and contact state."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"

class WorldCastContactRecoveryTests(unittest.TestCase):
    def test_bookkeeping_matches_the_existing_live_producers(self):
        execute = (SRC / "OGWorldAbilityRuntime.cpp").read_text()
        self.assertIn("Spec->CostTiming==EOGWorldAbilityCostTiming::AcceptedStart", execute)
        self.assertEqual(execute.count("Cast.bCostsPaid=true"), 2)
        self.assertIn("Cast.ContactTargets.AddUnique(Target)", execute)
        self.assertIn("Cast.BeforeEffectTargets.Add(Target)", execute)
        self.assertIn("Cast.bHadContact=true", execute)
        self.assertIn("Cast.CompletedSteps.Add(StepIndex)", execute)
        codec = (SRC / "OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("C.bCostsPaid!=ExpectedPaid", codec)
        self.assertIn("C.bHadContact!=(!C.ContactTargets.IsEmpty() || !C.TransferredContactTargets.IsEmpty())", codec)
        delivery = (SRC / "OGWorldProjectileRuntime.cpp").read_text()
        self.assertIn("Candidate.SpendNativeAbilityCosts(Action,*Source,Error)", delivery)
        self.assertIn("Cast->TransferredContactTargets.AddUnique(Target)", delivery)
        self.assertIn("Candidate.ExecuteNativePacketSlices(Action,*Controller,", delivery)
        self.assertIn("Cast->ContactTargets.AddUnique(Target)", delivery)
        self.assertIn("C.BeforeEffectTargets.Num()!=C.ContactTargets.Num()", codec)
        self.assertIn("Contacted.Contains(Target)", codec)
        self.assertIn("!C.BeforeEffectTargets.Contains(Target)", codec)
        self.assertIn("C.bHadContact && C.CompletedSteps.IsEmpty() && C.DispatchedProjectileSteps.IsEmpty()", codec)

    def test_miss_may_complete_a_step_but_cannot_complete_it_before_open(self):
        codec = (SRC / "OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("C.Specification.Steps[Step].OpensAtMilliseconds>S.WorldElapsedMilliseconds-C.StartedAt", codec)
        # One or more completed-but-empty steps is a legitimate miss state.
        self.assertNotIn("!C.bHadContact && !C.CompletedSteps.IsEmpty()", codec)

if __name__ == "__main__":
    unittest.main()
