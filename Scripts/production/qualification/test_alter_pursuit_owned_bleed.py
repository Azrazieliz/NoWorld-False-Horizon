"""Portable causal proof for the authored Alter Pursuit and wound recap."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class AlterPursuitOwnedBleed(unittest.TestCase):
    def test_native_bleed_requires_positive_unambiguous_pre_hit_ownership(self):
        cpp = (SOURCE / "OGTurnBattleLuminousAlterV1.cpp").read_text()
        strike = cpp.split("auto Strike=", 1)[1]
        self.assertIn("D->Mechanic!=EOGNativeEffectMechanic::PeriodicDamage", strike)
        self.assertIn("IsNativeEffectExclusivelyOwned(*D,I,Source.UnitEntityId)", strike)
        self.assertLess(strike.index("bHadOwnedBleed="), strike.index("ApplyNativeDamageWithRules"))
        self.assertIn("RegisterPursuitOnDefeat(Id,Actual,bHadOwnedBleed)", strike)
        self.assertIn("!bHadOwnedBleed || Actual.GetSign()<=0", cpp)

    def test_existing_wound_tick_uses_periodic_contribution_channel(self):
        cpp = (SOURCE / "OGTurnBattleLuminousAlterV1.cpp").read_text()
        start = cpp.split("// Registered Severing Wound ticks.", 1)[1].split("auto Strike=", 1)[0]
        self.assertIn("Tick,EOGBaseDamageType::Physical,{},OutError,true,&Actual", start)
        self.assertIn("RegisterPursuitOnDefeat(T->UnitEntityId,Actual,true)", start)
        self.assertLess(start.index("ApplyNativeDamageWithRules"), start.index("RegisterPursuitOnDefeat"))


if __name__ == "__main__":
    unittest.main()
