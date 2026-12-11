"""Portable compatibility check for wide native rates in existing optional strikes."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class SpecializedLuminousWideStrike(unittest.TestCase):
    def test_existing_strikes_feed_wide_native_rate_deltas(self):
        for file in ("OGTurnBattleLuminousBaseV6.cpp", "OGTurnBattleLuminousAlterV1.cpp"):
            with self.subTest(file=file):
                cpp = (SOURCE / file).read_text()
                self.assertIn("GetNativeEffectiveStatsWithRates(Source.UnitEntityId,AttackerRates)", cpp)
                self.assertIn("StrikeRates.HitProjectionDeltaBps=AttackerRates.Hit-", cpp)
                self.assertIn("StrikeRates.DodgeProjectionDeltaBps=DefenderRates.Dodge-Defender.DodgeBps", cpp)
                self.assertIn("StrikeRates.DamageDealtProjectionDeltaBps=AttackerRates.DamageDealt-", cpp)
                self.assertIn("StrikeRates.DamageTakenProjectionDeltaBps=DefenderRates.DamageTaken-Defender.DamageTakenMultiplierBps", cpp)
                self.assertIn("Defender,Rng,StrikeRates", cpp)
                self.assertIn("bAllowHitOverflowReplication=false", cpp)


if __name__ == "__main__":
    unittest.main()
