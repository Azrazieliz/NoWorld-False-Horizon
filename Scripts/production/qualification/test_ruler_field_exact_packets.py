"""Portable field-command packet authority contract."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat/OGRulerTurnCommand.cpp"


class RulerFieldExactPackets(unittest.TestCase):
    def test_existing_authored_packet_values_reach_damage_math(self):
        field = SOURCE.read_text().split("bool FOGTurnBattle::ApplyRulerFieldAttack", 1)[1]
        self.assertIn("Packet.ResolveDefenseReference(Attacker)", field)
        self.assertIn("Request.NegativeDefenseBase = Packet.NegativeDefenseBase", field)
        self.assertIn("Packet.RankDamageBypassSourceReference.IsEmpty() &&", field)

    def test_unimplemented_special_scaling_is_not_silently_applied_as_atk(self):
        validation, _ = SOURCE.read_text().split("bool FOGTurnBattle::ApplyRulerFieldAttack", 1)
        self.assertIn("Packet.DamageConversionSourceEffectId.IsEmpty()", validation)
        for stat in ("Attack", "Defense", "MaxHp"):
            self.assertIn(f"Scale.Stat!=EOGNativeScaleStat::{stat}", validation)


if __name__ == "__main__":
    unittest.main()
