"""Portable shared cleanse contract for exact grade and mechanic constraints."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class NativeCleanseGradeScope(unittest.TestCase):
    def test_exact_filters_are_admitted_preserved_and_consulted_before_roll(self):
        definition = (SOURCE / "Private/Effects/OGNativeCombatEffect.cpp").read_text()
        self.assertIn("bDispel=Operation==EOGNativeEffectOperation::DispelEffect || Operation==EOGNativeEffectOperation::DispelFamily", definition)
        self.assertIn("AllowedDispelMechanics==V.AllowedDispelMechanics", definition)
        self.assertIn("MinimumDispelPotencyTier==V.MinimumDispelPotencyTier", definition)
        self.assertIn("MaximumDispelPotencyTier==V.MaximumDispelPotencyTier", definition)
        self.assertIn("!bDispel && bHasDispelScope", definition)
        runtime = (SOURCE / "Private/Combat/OGTurnBattleNativeEffects.cpp").read_text()
        selection = runtime.split("TArray<FOGEntityId> Eligible;", 1)[1]
        roll = selection.index("FOGCombatMath::RollBasisPoints")
        for gate in ("D->Effect.PotencyTier<Op.MinimumDispelPotencyTier",
                     "D->Effect.PotencyTier>Op.MaximumDispelPotencyTier",
                     "!Op.AllowedDispelMechanics.Contains(D->Mechanic)",
                     "FOGRulePriority::Compare(Op.RemovalPriority,D->Effect.RulePriority)<0"):
            self.assertLess(selection.index(gate), roll)

    def test_reference_unrestricted_and_inclusive_authored_selection(self):
        def permits(tier, mechanic, low=-1, high=-1, allowed=()):
            return (low < 0 or tier >= low) and (high < 0 or tier <= high) and (not allowed or mechanic in allowed)
        self.assertTrue(permits(7, "barrier"))
        self.assertTrue(permits(2, "barrier", 1, 2, ["barrier"]))
        self.assertFalse(permits(3, "barrier", 1, 2, ["barrier"]))
        self.assertFalse(permits(2, "periodic", 1, 2, ["barrier"]))


if __name__ == "__main__":
    unittest.main()
