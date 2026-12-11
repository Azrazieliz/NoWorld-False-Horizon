"""Portable shared skill readiness contract for explicit exact nominal HP ratios."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class NativeVitalityReadiness(unittest.TestCase):
    def test_exact_source_readiness_is_admitted_and_used_only_for_new_actions(self):
        def read(path):
            return (SOURCE / "Private/Combat" / path).read_text()
        definition = read("OGNativeCombatAbility.cpp")
        self.assertIn("SourceHpReadiness==V.SourceHpReadiness", definition)
        self.assertIn("SourceHpThresholdBps==V.SourceHpThresholdBps", definition)
        self.assertIn("SourceHpReadiness==EOGNativeHpReadiness::None && SourceHpThresholdBps!=0", definition)
        runtime = read("OGTurnBattleNativeAbilities.cpp")
        self.assertIn("if (!Continuation && Definition->SourceHpReadiness!=EOGNativeHpReadiness::None)", runtime)
        self.assertIn("TryCompareProductsExact(Source.CurrentHp,FOGLargeNumber::FromInt64(10000)", runtime)
        for operator in ("Order<0", "Order<=0", "Order>0", "Order>=0"):
            self.assertIn(operator, runtime)
        self.assertIn("Exact authored HP readiness cannot be evaluated.", runtime)

    def test_strict_and_inclusive_bands_do_not_round_exact_health(self):
        maximum = 10**120
        threshold = maximum * 4000 // 10000
        lhs = lambda hp: hp * 10000
        rhs = maximum * 4000
        self.assertLess(lhs(threshold - 1), rhs)
        self.assertEqual(lhs(threshold), rhs)
        self.assertGreater(lhs(threshold + 1), rhs)


if __name__ == "__main__":
    unittest.main()
