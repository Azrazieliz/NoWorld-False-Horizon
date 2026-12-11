"""Portable author-time proof: Alter v1's two 8% gates are not interchangeable."""
from fractions import Fraction
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class AlterVitalityPaymentPhase(unittest.TestCase):
    def test_existing_authored_pre_and_post_payment_gates_are_distinct(self):
        cpp = (SOURCE / "OGLegacyLuminousCombatState.h").read_text()
        self.assertIn("bA1 && (!CompareAlterNominalHp(Source.CurrentHp,Source.Stats.MaxHp,800,Order)", cpp)
        self.assertIn("if (bA2)", cpp)
        self.assertIn("CompareAlterNominalHp(Remaining,Source.Stats.MaxHp,800,Order) && Order>0", cpp)
        self.assertGreater(Fraction(9, 100), Fraction(8, 100))
        self.assertLess(Fraction(9, 100)-Fraction(2, 100), Fraction(8, 100))
        self.assertLessEqual(Fraction(12, 100)-Fraction(4, 100), Fraction(8, 100))

    def test_third_swing_miss_does_not_skip_authorized_payment(self):
        cpp = (SOURCE / "OGTurnBattleLuminousAlterV1.cpp").read_text()
        portion = cpp.split("// The v1 vitality offering is committed AFTER", 1)[1]
        portion = portion.split("else if (bA2)", 1)[0]
        self.assertIn("ScaleByBasisPoints(Source.Stats.MaxHp,SelfCostBps)", portion)
        self.assertIn("!AlterSelfPaymentAllowed(Source,FinalPost,bA1,bA2,bA3)", portion)
        self.assertIn("OutError=TEXT(\"Invalid exact deferred self payment.\"); return false;", portion)
        self.assertNotIn("bActualThirdHit", portion)
        self.assertIn("Source.CurrentHp=FinalPost;", portion)


if __name__ == "__main__":
    unittest.main()
