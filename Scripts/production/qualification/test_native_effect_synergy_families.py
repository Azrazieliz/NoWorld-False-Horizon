"""Portable contract for atomic native variants with explicitly exposed synergy families."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class NativeEffectSynergyFamilies(unittest.TestCase):
    def test_explicit_compatibility_is_not_stack_or_cleanse_identity(self):
        definition = (SOURCE / "Private/Effects/OGNativeCombatEffect.cpp").read_text()
        self.assertIn("Family==Effect.FamilyId || SynergyFamilies.Contains(Family)", definition)
        self.assertIn("!Family.IsValid() || Family==Effect.FamilyId || SeenFamilies.Contains(Family)", definition)
        self.assertIn("SynergyFamilies==V.SynergyFamilies", definition)
        battle = (SOURCE / "Private/Combat/OGTurnBattleNativeEffects.cpp").read_text()
        self.assertIn("Family?D->MatchesSynergyFamily(Id):I.EffectId==Id", battle)
        self.assertIn("I.EffectId==D.Effect.EffectId && (!D.bPerSource", battle)
        self.assertIn("DispelEffect?I.EffectId!=Op.Id:D->Effect.FamilyId!=Op.Id", battle)


if __name__ == "__main__":
    unittest.main()
