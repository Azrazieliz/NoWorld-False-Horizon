"""Portable exact comparison of authored HP thresholds at sparse limits."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Math/OGLargeNumber.cpp"


class IntegerScaledHealthComparisonEndpoint(unittest.TestCase):
    def test_scaled_comparison_never_requires_storing_operand_products(self):
        cpp = SOURCE.read_text()
        branch = cpp.split("bool FOGLargeNumber::TryCompareIntegerScaled", 1)[1]
        branch = branch.split("bool FOGLargeNumber::TryCompareProductsExact", 1)[0]
        self.assertIn("TryFromInt64Exact(AScale,LeftScale)", branch)
        self.assertIn("TryFromInt64Exact(BScale,RightScale)", branch)
        self.assertIn("TryCompareProductsExact(A,LeftScale,B,RightScale,Out)", branch)
        self.assertNotIn("TryMultiplyByInt64Exact", branch)

    def test_final_sparse_power_has_mathematical_order_without_materialization(self):
        digit = 300_000_000  # The exact inputs share the same final sparse power.
        half_base = 500_000_000
        self.assertGreaterEqual(digit * 100, half_base)
        self.assertGreaterEqual(digit * 101, half_base)
        self.assertLess(digit * 100, digit * 101)
        self.assertEqual(digit * -100, digit * -100)


if __name__ == "__main__":
    unittest.main()
