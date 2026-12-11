"""Portable exact threshold oracle and native opponent/passive wiring check."""
from decimal import Decimal, ROUND_HALF_UP
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"

class AuthoredCombatHealthWindowTests(unittest.TestCase):
    def test_exact_inclusive_threshold_boundaries(self):
        for maximum, current, expected in (
                (1234567890, 407407404, 1),
                (1234567890, 407407403, -1),
                (400, 132, 0),
                (1234567880, 407407400, -1)):
            with self.subTest(maximum=maximum, current=current):
                delta = current * 10000 - maximum * 3300
                self.assertEqual((delta > 0) - (delta < 0), expected)
        raw = Decimal(1234567890) * Decimal(3300) / Decimal(10000)
        projected = raw.quantize(Decimal(1), rounding=ROUND_HALF_UP)
        self.assertEqual(projected, Decimal(407407404))
        self.assertGreater(Decimal(407407404), raw)
        raw = Decimal(1234567880) * Decimal(3300) / Decimal(10000)
        self.assertEqual(raw.quantize(Decimal(1), rounding=ROUND_HALF_UP), Decimal(407407400))
        self.assertLess(Decimal(407407400), raw)

    def test_native_health_windows_use_exact_bps_without_rounding_or_inverted_failure(self):
        policy = (SRC / "OGNativeTurnPolicy.cpp").read_text()
        self.assertNotIn("ScaleByBasisPoints", policy)
        self.assertEqual(policy.count("TryCompareIntegerScaled"), 2)
        self.assertIn("MinimumOrder<0 || MaximumOrder>0", policy)
        passive = (SRC / "OGTurnBattleNativePassives.cpp").read_text()
        condition = passive.split("FOGTurnBattle::EvaluateNativePassiveCondition", 1)[1].split(
            "FOGTurnBattle::HasAdmittedReactionExecutor", 1)[0]
        self.assertNotIn("ScaleByBasisPoints", condition)
        self.assertIn("TryCompareIntegerScaled", condition)
        self.assertIn("return C.bInvert", condition)
        self.assertIn("AtMost ? Order<=0 : Order>=0", condition)
        trigger = (SRC / "OGCombatTriggerRuntime.cpp").read_text()
        self.assertIn("bResult = !bResult;", trigger)

if __name__ == "__main__":
    unittest.main()
