"""Portable actual-settlement check for the shared authored lifesteal allowance."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class DirectAndPeriodicSiphonActualAllowance(unittest.TestCase):
    def test_limit_is_applied_after_healing_modifiers_and_before_vitality_allocation(self):
        cpp = (SOURCE / "OGTurnBattle.cpp").read_text()
        heal = cpp.split("bool FOGTurnBattle::ApplyHealingMutating", 1)[1]
        cap = heal.index("Received=*AuthoredRestorationLimit")
        self.assertLess(heal.index("Family->ModifyIncomingHealing"), cap)
        self.assertLess(cap, heal.index("AllocateNativeOverhealing"))
        self.assertIn("if (OutExactHpRestored) *OutExactHpRestored=ActuallyRestored;", heal)

    def test_alter_debits_one_allowance_with_actual_nominal_and_overflow_result(self):
        cpp = (SOURCE / "OGTurnBattleLuminousAlterV1.cpp").read_text()
        gate = cpp.split("auto SiphonWithinAllowance", 1)[1].split("// P4 Pursuit", 1)[0]
        self.assertIn("Heal,Action.SkillId,OutError,&Remaining,&Actual", gate)
        self.assertIn("TryAccumulate(ActualSiphonRestored,Actual,ActualSiphonRestored)", gate)
        self.assertNotIn("BeforeHeal", gate)
        self.assertGreaterEqual(cpp.count("SiphonWithinAllowance("), 2)


if __name__ == "__main__":
    unittest.main()
