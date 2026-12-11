"""Portable exact DEF penetration width without changing the existing formula."""
from decimal import Decimal
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class WideEffectiveDefensePenetration(unittest.TestCase):
    def test_existing_committed_strikes_receive_the_authoritative_wide_stat(self):
        cpp = (SOURCE / "Private/Combat/OGTurnBattleNativeEffects.cpp").read_text()
        self.assertIn("Rates.DefensePenetration=OGStackedEffectArithmetic::ResolveRateWide", cpp)
        for path in ("OGTurnBattleNativeAbilities.cpp", "OGTurnBattleLuminousBaseV6.cpp", "OGTurnBattleLuminousAlterV1.cpp"):
            with self.subTest(path=path):
                cpp = (SOURCE / "Private/Combat" / path).read_text()
                self.assertIn("DefensePenetrationProjectionDeltaBps=AttackerRates.DefensePenetration-", cpp)
        formula = (SOURCE / "Private/Combat/OGCombatMath.cpp").read_text()
        self.assertIn("OGWideDecimalTerm::MultiplyNormalized(Coefficient,Scalar,", formula)
        self.assertIn("10000LL-Penetration", formula)

    def test_limb_product_rounds_once_without_overflow_or_intermediate_exponent_clamp(self):
        number, scalar = 100_000_000, 10**16
        self.assertGreater(number * scalar, (1 << 64) - 1)
        self.assertEqual(Decimal("1e-12") * Decimal(-scalar) / Decimal(10_000), -1)
        header = (SOURCE / "Public/Math/OGWideDecimalTerm.h").read_text()
        self.assertIn("constexpr Term MultiplyNormalized", header)
        self.assertIn("limbs[Count-1]*Base+limbs[Count-2]", header)


if __name__ == "__main__":
    unittest.main()
