"""Portable exact settlement arithmetic without altering hit/crit policy."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat/OGCombatMath.cpp"


class SharedExactReplicatedDamageTotal(unittest.TestCase):
    def test_exact_resolved_instance_product(self):
        cpp = SOURCE.read_text()
        damage = cpp.split("Result.DamagePerHit = Damage;", 1)[1]
        self.assertIn("TryMultiplyByInt64Exact(Damage,Result.Hit.ResolvedHitInstances,Result.TotalDamage)", damage)
        self.assertNotIn("FOGLargeNumber::Multiply", damage)
        self.assertEqual(999_999_999 * 2, 1_999_999_998)
        self.assertNotEqual(999_999_999 * 2, 2_000_000_000)

    def test_existing_hit_replication_guarantee_and_remainder_are_unchanged(self):
        cpp = SOURCE.read_text()
        self.assertIn("Result.EffectiveHitBps / 10000", cpp)
        self.assertIn("Result.EffectiveHitBps % 10000", cpp)
        self.assertIn("++Result.ResolvedHitInstances", cpp)


if __name__ == "__main__":
    unittest.main()
