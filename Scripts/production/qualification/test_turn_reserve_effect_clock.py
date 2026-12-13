"""Portable source contract for Q.3's reserve freeze and authored exception."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class TurnReserveEffectClock(unittest.TestCase):
    def test_reserve_effects_freeze_without_changing_their_saved_balance(self):
        def read(path):
            return (SOURCE / path).read_text()
        self.assertIn("bAdvanceInTurnReserve=false", read("Public/Effects/OGNativeEffectTypes.h"))
        self.assertIn("bAdvanceInTurnReserve==V.bAdvanceInTurnReserve",
                      read("Private/Effects/OGNativeCombatEffect.cpp"))
        clock = read("Private/Combat/OGTurnBattleNativeEffects.cpp").split(
            "bool FOGTurnBattle::ProcessNativeEffectOwnerAction", 1)[1]
        self.assertIn("if (State.ExecutionMode==EOGCombatExecutionMode::World) return true;", clock)
        guard = clock.index("Target->Presence==EOGCombatPresence::Reserve && !D->bAdvanceInTurnReserve")
        self.assertLess(guard, clock.index("ApplyNativeDamageWithRules"))
        self.assertLess(guard, clock.index("--I.RemainingActions"))
        self.assertIn("D->Effect.RulePriority,Error,true,nullptr,true,Instance.EffectId", clock)


if __name__ == "__main__":
    unittest.main()
