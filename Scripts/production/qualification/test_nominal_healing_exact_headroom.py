"""Portable exact arithmetic boundary for capped healing at the final sparse power."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class NominalHealingExactHeadroom(unittest.TestCase):
    def test_exact_capacity_does_not_require_an_unrepresentable_uncapped_sum(self):
        base, hp, maximum, heal = 10**9, 300_000_000, 400_000_000, 300_000_000
        # Coefficients multiply the same final signed-int64 sparse decimal power.
        self.assertGreaterEqual(hp + heal, base // 2)
        restored = min(heal, maximum - hp)
        self.assertEqual(restored, 100_000_000)
        self.assertEqual(hp + restored, maximum)
        healing = (SOURCE / "OGTurnBattle.cpp").read_text().split("bool FOGTurnBattle::ApplyHealingMutating", 1)[1]
        self.assertLess(healing.index("TrySubtract(MaxHp,HpBefore,Headroom)"),
                        healing.index("TryAccumulate(HpBefore,Received,NewHp)"))
        self.assertIn("NormalRestored=Headroom; NewHp=MaxHp;", healing)

    def test_unrepresentable_excess_is_only_material_when_a_layer_can_receive_it(self):
        effects = (SOURCE / "OGTurnBattleNativeEffects.cpp").read_text().split(
            "bool FOGTurnBattle::AllocateNativeOverhealing", 1)[1]
        self.assertLess(effects.index("if (Layers.IsEmpty()) return true;"),
                        effects.index("TrySubtract(Received,NormalRestored,Excess)"))


if __name__ == "__main__":
    unittest.main()
