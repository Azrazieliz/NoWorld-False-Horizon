"""Portable exact transient SPD scheduling checks; no game/native build."""
from pathlib import Path
from random import Random
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"
INT32_MAX = (1 << 31) - 1
INT64_MAX = (1 << 63) - 1

class WideEffectSpeedTimelineTests(unittest.TestCase):
    def test_native_timeline_consumes_wide_authority_not_display_projection(self):
        effects = (SRC / "Private/Combat/OGTurnBattleNativeEffects.cpp").read_text()
        delay = effects.split("FOGTurnBattle::NativeEffectActionDelay", 1)[1].split(
            "FOGTurnBattle::HasNativeEffect", 1)[0]
        self.assertIn("GetNativeEffectiveStatsWithRates", delay)
        self.assertIn("TryScaleDelayWide(Delay,Base,Effective", delay)
        self.assertNotIn("GetNativeEffectiveStats(Source.UnitEntityId).Speed", delay)
        self.assertIn("Rates.Speed=OGStackedEffectArithmetic::ResolveRateWide", effects)

    def test_wide_fraction_matches_bigint_floor_without_collapsing_high_speeds(self):
        def wide(delay, numerator, denominator):
            whole, residual = divmod(delay, denominator)
            quotient = remainder = 0
            for bit in range(30, -1, -1):
                quotient *= 2
                if remainder >= denominator - remainder:
                    remainder -= denominator - remainder
                    quotient += 1
                else:
                    remainder += remainder
                if numerator & (1 << bit):
                    if remainder >= denominator - residual:
                        remainder -= denominator - residual
                        quotient += 1
                    else:
                        remainder += residual
            return max(1, whole * numerator + quotient)

        delay = (1 << 53) + 1
        effective = 100 + 2 * INT32_MAX
        self.assertNotEqual(wide(delay, 100, effective), (delay * 100) // INT32_MAX)
        self.assertEqual(wide(delay, 100, effective), (delay * 100) // effective)
        rng = Random(807)
        for _ in range(512):
            d = rng.randint(1, INT64_MAX)
            n = rng.randint(1, INT32_MAX)
            v = rng.randint(INT32_MAX + 1, INT64_MAX)
            self.assertEqual(wide(d, n, v), max(1, d * n // v))
        self.assertEqual(wide(INT64_MAX, INT32_MAX, INT32_MAX + 1),
                         INT64_MAX * INT32_MAX // (INT32_MAX + 1))
        self.assertEqual(wide(INT64_MAX, 1, INT64_MAX), 1)

if __name__ == "__main__":
    unittest.main()
