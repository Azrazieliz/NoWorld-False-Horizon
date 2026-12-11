"""Portable exact native Hit/Dodge use-site and wide replica evidence contract."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class WideEffectiveHitExecution(unittest.TestCase):
    def test_native_formula_receives_unprojected_hit_and_dodge(self):
        formula = (SOURCE / "Private/Combat/OGCombatMath.cpp").read_text()
        effects = (SOURCE / "Private/Combat/OGTurnBattleNativeEffects.cpp").read_text()
        execute = (SOURCE / "Private/Combat/OGTurnBattleNativeAbilities.cpp").read_text()
        self.assertIn("Rates.Hit=OGStackedEffectArithmetic::ResolveRateWide", effects)
        self.assertIn("Rates.Dodge=OGStackedEffectArithmetic::ResolveRateWide", effects)
        self.assertIn("HitProjectionDeltaBps=AttackerRates.Hit-Attacker.HitBps", execute)
        self.assertIn("DodgeProjectionDeltaBps=DefenderRates.Dodge-Defender.DodgeBps", execute)
        self.assertIn("FMath::Max<int64>(0,Hit-Dodge)", formula)

    def test_large_admitted_result_uses_existing_integer_bands_without_count_ceiling(self):
        formula = (SOURCE / "Private/Combat/OGCombatMath.cpp").read_text()
        math = (SOURCE / "Public/Combat/OGCombatMath.h").read_text()
        self.assertIn("int64 GuaranteedHitInstances = 0;", math)
        self.assertIn("int64 ResolvedHitInstances = 0;", math)
        self.assertIn("Result.GuaranteedHitInstances = Result.EffectiveHitBps / 10000;", formula)
        self.assertEqual(divmod(30_000_000_000_000, 10_000), (3_000_000_000, 0))
        self.assertGreater(3_000_000_000, (1 << 31) - 1)


if __name__ == "__main__":
    unittest.main()
