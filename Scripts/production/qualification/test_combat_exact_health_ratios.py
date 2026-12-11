"""Portable exact ratio oracle and production wiring checks; not Unreal execution."""
from decimal import Decimal
from fractions import Fraction
from pathlib import Path
from random import Random
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"

class CombatExactHealthRatioTests(unittest.TestCase):
    def test_exact_ratio_oracle_distinguishes_projected_ties(self):
        a, b = 1600000001, 1600000000
        maximum = 2222222222
        self.assertEqual(format(Decimal(a * maximum), ".9g"),
                         format(Decimal(b * maximum), ".9g"))
        self.assertGreater(Fraction(a, maximum), Fraction(b, maximum))
        self.assertEqual(Fraction(123456789, 987654312), Fraction(1, 8))
        self.assertLess(Fraction(7, 9), Fraction(8, 10))

    def test_balanced_product_difference_matches_integer_oracle(self):
        base, half = 10**9, 5*10**8
        rng = Random(310317)
        mask = (1 << 64) - 1
        bias = (1 << 31) // 9 + 1

        def sparse_compare(a, b, c, d):
            terms = {}
            for left, right, sign in ((a, b, 1), (c, d, -1)):
                for p, x in left.items():
                    for q, y in right.items():
                        power = p + q + 2 * bias
                        bucket = int(power > mask)
                        key = power & mask
                        coefficient = sign * x * y
                        while coefficient:
                            term = terms.get((bucket, key), 0) + coefficient
                            coefficient, digit = divmod(term + half, base)
                            digit -= half
                            if digit:
                                terms[bucket, key] = digit
                            else:
                                terms.pop((bucket, key), None)
                            key = (key + 1) & mask
                            if key == 0:
                                bucket = 1
            top = terms[max(terms)] if terms else 0
            return (top > 0) - (top < 0)

        def value(digits):
            return sum(c * base**p for p, c in digits.items())

        for _ in range(300):
            a, b, c, d = [
                {p: rng.randrange(-half, half) for p in rng.sample(range(8), rng.randrange(9))}
                for _ in range(4)]
            difference = value(a) * value(b) - value(c) * value(d)
            self.assertEqual(sparse_compare(a, b, c, d), (difference > 0) - (difference < 0))
            self.assertEqual(sparse_compare(a, b, b, a), 0)

        # Cross the unsigned word boundary at a power whose origin is still a
        # valid signed 64-bit stored exponent. The balanced carry reaches the
        # high bucket, without materializing the intervening zero digits.
        maximum = (1 << 63) - 1
        edge = maximum - bias + 1
        self.assertEqual(sparse_compare({edge: -half}, {edge-1: -half},
                                        {edge: 499999999}, {edge-1: 499999999}), 1)
        self.assertEqual(sparse_compare({maximum: 1}, {maximum: 1},
                                        {maximum: 1}, {maximum-1: 1}), 1)

    def test_live_paths_use_exact_products_and_no_projected_fallback(self):
        for name in ("OGNativeTurnPolicy.cpp", "OGTurnBattleNativePassives.cpp"):
            with self.subTest(path=name):
                source = (SRC / "Combat" / name).read_text()
                self.assertIn("TryCompareProductsExact", source)
                self.assertNotIn("Multiply(A.CurrentHp", source)
                self.assertNotIn("Multiply(B.CurrentHp", source)
        math = (SRC / "Math/OGLargeNumber.cpp").read_text()
        body = math.split("FOGLargeNumber::TryCompareProductsExact", 1)[1].split(
            "FOGLargeNumber::TryToInt32Exact", 1)[0]
        self.assertIn("ReadDigits", body)
        self.assertNotIn("BuildExact", body)
        self.assertNotIn("RoundedProjection", body)
        self.assertIn("LowPower<LeftPower", body)
        self.assertIn("++LowPower == 0", body)

if __name__ == "__main__":
    unittest.main()
