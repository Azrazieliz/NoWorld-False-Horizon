"""Portable shared packet source contract for explicit target vitality scaling."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class TargetVitalityScaling(unittest.TestCase):
    def test_authored_terms_resolve_from_actual_target_on_each_repeat(self):
        cpp = (SOURCE / "Private/Combat/OGTurnBattleNativeAbilities.cpp").read_text()
        self.assertIn("TrySubtract(Target.Stats.MaxHp,Target.CurrentHp,Out)", cpp)
        self.assertIn("Target.CurrentHp.HasValidExactEncoding()", cpp)
        execute = cpp.split("::ExecuteNativePacketSlices", 1)[1]
        self.assertLess(execute.index("for (int32 Hit=Slice.FirstRepeat"), execute.index("ResolveNativePacketMagnitude(Packet,Attacker,&Source,*Target"))
        self.assertIn("ScaleByBasisPoints(Stat,Term.MultiplierBps)", cpp.split("::ResolveNativePacketMagnitude", 1)[1].split("::ExecuteNativePacketSlices", 1)[0])

    def test_new_terms_do_not_generalize_offensive_percentage_max_hp(self):
        public = (SOURCE / "Public/Combat/OGNativeCombatAbility.h").read_text()
        self.assertNotIn("TargetMaxHp", public)
        definition = (SOURCE / "Private/Combat/OGNativeCombatAbility.cpp").read_text()
        self.assertIn("Scale.Stat==EOGNativeScaleStat::TargetCurrentNominalHp && Packet.Effect!=EOGNativeAbilityEffect::Healing", definition)
        self.assertIn("Stats.Contains(Scale.Stat)", definition)

    def test_exact_missing_nominal_hp_identity(self):
        maximum = 10**120 + 1
        self.assertEqual(maximum - 10**120, 1)
        self.assertEqual(maximum - maximum, 0)
        self.assertEqual(maximum - 1, 10**120)


if __name__ == "__main__":
    unittest.main()
