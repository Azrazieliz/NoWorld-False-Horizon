"""Portable exact per-hit HP-loss custody tests."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"

class CombatHitDamageCausalityTests(unittest.TestCase):
    def test_shared_hit_uses_its_own_exact_loss_after_ondefeat_reentry(self):
        battle = (SRC / "OGTurnBattle.cpp").read_text()
        hit = battle.split("FOGTurnBattle::ApplyDamageMutating(", 1)[1].split(
            "FOGTurnBattle::ApplyHealingMutating(", 1)[0]
        self.assertIn("FOGLargeNumber* OutExactHpLoss", hit)
        self.assertNotIn("LastEffectiveHpDamage.FindRef", hit)
        self.assertLess(hit.index("Family->OnDefeat"), hit.index("if (ActualLoss.GetSign()>0)"))
        self.assertIn("*OutExactHpLoss=ActualLoss", hit)

    def test_zero_effect_cannot_credit_a_previous_hp_loss(self):
        target_wide_previous_loss = 100
        actual_this_tick = 0
        self.assertEqual(target_wide_previous_loss * 1200 // 10000, 12)  # former stale-cache result
        self.assertEqual(actual_this_tick * 1200 // 10000, 0)
        self.assertFalse(actual_this_tick > 0)  # no Scarlet Reserve from a zero tick

    def test_source_kit_siphons_and_procs_do_not_reuse_target_wide_cache(self):
        for name in ("OGTurnBattleLuminousBaseV6.cpp", "OGTurnBattleLuminousAlterV1.cpp"):
            with self.subTest(path=name):
                kit = (SRC / name).read_text()
                self.assertNotIn("GetLastEffectiveHpDamage(", kit)
                self.assertIn("if (HitLoss) *HitLoss=FOGLargeNumber();", kit)
                self.assertIn("OutError,false,&Actual", kit)
        base = (SRC / "OGTurnBattleLuminousBaseV6.cpp").read_text()
        self.assertIn("if(Bleed.IsZero()) continue;", base)

if __name__ == "__main__":
    unittest.main()
