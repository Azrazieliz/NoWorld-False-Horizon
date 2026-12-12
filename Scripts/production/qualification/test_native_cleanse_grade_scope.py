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
        self.assertIn("!bDispel && !bComposed && bHasDispelScope", definition)
        self.assertIn("const bool bComposed=IsComposedApplication();", definition)
        self.assertIn("FOGRulePriority::Compare(RemovalPriority,D.Effect.RulePriority)>=0", definition)
        runtime = (SOURCE / "Private/Combat/OGTurnBattleNativeEffects.cpp").read_text()
        selection = runtime.split("TArray<FOGEntityId> Eligible;", 1)[1]
        roll = selection.index("FOGCombatMath::RollBasisPoints")
        for gate in ("D->Effect.PotencyTier<Op.MinimumDispelPotencyTier",
                     "D->Effect.PotencyTier>Op.MaximumDispelPotencyTier",
                     "!Op.AllowedDispelMechanics.Contains(D->Mechanic)",
                     "!Op.CanRemoveEffect(*D)"):
            self.assertLess(selection.index(gate), roll)
        # Composition and detonation have independent executors; grade/mechanic
        # restrictions must still be evaluated before their application roll.
        for path, target in (("OGTurnBattleEffectComposition.cpp", "Original"),
                             ("OGTurnBattleEffectDetonation.cpp", "D")):
            executor = (SOURCE / "Private/Combat" / path).read_text()
            for gate in (f"Op.MinimumDispelPotencyTier>=0 && {target}->Effect.PotencyTier<Op.MinimumDispelPotencyTier",
                         f"Op.MaximumDispelPotencyTier>=0 && {target}->Effect.PotencyTier>Op.MaximumDispelPotencyTier",
                         f"!Op.AllowedDispelMechanics.Contains({target}->Mechanic)",
                         f"!Op.CanRemoveEffect(*{target})"):
                self.assertLess(executor.index(gate), executor.index("FOGCombatMath::RollBasisPoints"))

    def test_reference_unrestricted_and_inclusive_authored_selection(self):
        def permits(tier, mechanic, low=-1, high=-1, allowed=()):
            return (low < 0 or tier >= low) and (high < 0 or tier <= high) and (not allowed or mechanic in allowed)
        self.assertTrue(permits(7, "barrier"))
        self.assertTrue(permits(2, "barrier", 1, 2, ["barrier"]))
        self.assertFalse(permits(3, "barrier", 1, 2, ["barrier"]))
        self.assertFalse(permits(2, "periodic", 1, 2, ["barrier"]))


if __name__ == "__main__":
    unittest.main()
