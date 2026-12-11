"""Portable exact paid and conditional HP boundaries from approved Alter v1."""
from fractions import Fraction
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class AlterExactApprovedHealthGates(unittest.TestCase):
    def test_preflight_execution_and_authored_one_hp_floor(self):
        cpp = (SOURCE / "OGTurnBattleLuminousAlterV1.cpp").read_text()
        preflight = (SOURCE / "OGTurnBattleLuminousPreflight.cpp").read_text()
        helper = (SOURCE / "OGLegacyLuminousCombatState.h").read_text()
        self.assertIn("AlterSelfPaymentAllowed(Source,PostPayment,bA1,bA2,bA3)", cpp)
        self.assertIn("AlterSelfPaymentAllowed(Source,Remaining,bA1,bA2,bA3)", preflight)
        self.assertIn("CompareAlterNominalHp(Source.CurrentHp,Source.Stats.MaxHp,1500,Order)", helper)
        self.assertIn("FOGLargeNumber::FromInt64(bA3?1:0))>0", helper)
        before, maximum = Fraction(18, 10), 10
        self.assertGreater(before, maximum * Fraction(15, 100))
        self.assertEqual(before - maximum * Fraction(8, 100), 1)

    def test_existing_two_40_percent_conditions_both_use_exact_comparison(self):
        cpp = (SOURCE / "OGTurnBattleLuminousAlterV1.cpp").read_text()
        self.assertEqual(cpp.count("CompareAlterNominalHp(Source.CurrentHp,Source.Stats.MaxHp,4000,Order)"), 2)
        self.assertNotIn("ScaleByBasisPoints(Source.Stats.MaxHp,4000)", cpp)
        maximum = 5 * 10**20 - 1
        self.assertGreater(Fraction(2 * 10**20, maximum), Fraction(2, 5))


if __name__ == "__main__":
    unittest.main()
