"""Portable contract for recovering physical melee socket sweep history."""
from pathlib import Path
import unittest


class WorldSweepRecovery(unittest.TestCase):
    def test_exact_paired_original_open_step_is_validated_before_hydration(self):
        cpp = (Path(__file__).resolve().parents[3] /
               "Source/OfflineGame/Private/Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        preflight = cpp.split("bool UOGWorldAbilityExecutionComponent::CanRecoverAcceptedCast(", 1)[1]
        preflight, hydration = preflight.split("bool UOGWorldAbilityExecutionComponent::ResumePreparedRecoveredCast(", 1)
        self.assertIn("Saved.PreviousStarts.Num()!=Saved.PreviousEnds.Num()", preflight)
        self.assertIn("Saved.PreviousEnds.Find(Sample.Key)", preflight)
        self.assertIn("Spec.Steps.IsValidIndex(Sample.Key)", preflight)
        self.assertIn("Spec.Steps[Sample.Key].Delivery!=EOGWorldAbilityDelivery::MeleeSweep", preflight)
        self.assertIn("Spec.Steps[Sample.Key].OpensAtMilliseconds>ElapsedMilliseconds", preflight)
        self.assertIn("!End || End->ContainsNaN() || Sample.Value.ContainsNaN()", preflight)
        self.assertLess(hydration.index("CanRecoverAcceptedCast(Saved,Error)"),
                        hydration.index("PreviousStarts=Saved.PreviousStarts"))


if __name__ == "__main__":
    unittest.main()
