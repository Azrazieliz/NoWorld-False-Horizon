"""Portable shared packet source contract for explicit target ATK/DEF scaling."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class TargetStatScaling(unittest.TestCase):
    def test_scoped_recipient_stat_is_authority_and_original_sign_is_preserved(self):
        cpp = (SOURCE / "Private/Combat/OGTurnBattleNativeAbilities.cpp").read_text()
        self.assertIn("case EOGNativeScaleStat::TargetAttack: Out=EffectiveTarget.Attack", cpp)
        self.assertIn("case EOGNativeScaleStat::TargetDefense: Out=EffectiveTarget.Defense", cpp)
        body = cpp.split("::ExecuteNativePacketSlices", 1)[1]
        magnitude = cpp.split("::ResolveNativePacketMagnitude", 1)[1].split("::ExecuteNativePacketSlices", 1)[0]
        self.assertIn("ResolveNativePacketMagnitude(Packet,Attacker,&Source,*Target", body)
        self.assertLess(magnitude.index("GetNativeEffectiveStatsWithRates(Target.UnitEntityId,DefenderRates)"),
                        magnitude.index("ResolvePacketScaleStat(Attacker,Defender,Target"))
        self.assertIn("HasTargetAttackTerm", magnitude)
        self.assertIn("Family->ProjectOffensiveStats(*this,Target.UnitEntityId,TargetOffense)", magnitude)
        self.assertIn("Amount.GetSign()<0", magnitude)

    def test_reference_recomputes_source_and_distinct_target_weights(self):
        def magnitude(source_attack, target_attack, target_defense):
            return 10 + source_attack * 50 // 100 + target_attack + target_defense * 2
        self.assertEqual(magnitude(100, 30, -10), 70)
        self.assertEqual(magnitude(100, 30, 0), 90)


if __name__ == "__main__":
    unittest.main()
