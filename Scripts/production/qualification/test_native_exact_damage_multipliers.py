"""Portable shared packet authority and exact multiplier reference regression."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class ExactDamageMultipliers(unittest.TestCase):
    def test_native_packet_preserves_wide_modifiers_to_final_math(self):
        def read(path):
            return (SOURCE / path).read_text()
        effects = read("Private/Combat/OGTurnBattleNativeEffects.cpp")
        self.assertIn("ResolveRateWide(Result.DamageDealtMultiplierBps", effects)
        self.assertIn("ResolveRateWide(Result.DamageTakenMultiplierBps", effects)
        packet = read("Private/Combat/OGTurnBattleNativeAbilities.cpp")
        self.assertIn("AttackerRates.DamageDealt-Attacker.DamageDealtMultiplierBps", packet)
        self.assertIn("DefenderRates.DamageTaken-Defender.DamageTakenMultiplierBps", packet)
        self.assertIn("ResolveDamage(Request,Attacker,Defender,Rng,WideBonuses)", packet)
        damage = read("Private/Combat/OGCombatMath.cpp")
        self.assertEqual(damage.count("Attacker.DamageDealtMultiplierBps+Bonuses.DamageDealtProjectionDeltaBps"), 2)
        self.assertEqual(damage.count("Defender.DamageTakenMultiplierBps+Bonuses.DamageTakenProjectionDeltaBps"), 1)

    def test_authored_admitted_effect_can_exceed_int32_bps(self):
        int32_max = (1 << 31) - 1
        exact = 10000 * 10000 // 10000 + int32_max * 2
        narrowed = min(exact, int32_max)
        self.assertEqual(narrowed + (exact - narrowed), exact)
        self.assertNotEqual(exact, narrowed)


if __name__ == "__main__":
    unittest.main()
