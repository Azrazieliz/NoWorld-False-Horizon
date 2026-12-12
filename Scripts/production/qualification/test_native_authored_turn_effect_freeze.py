"""Portable shared Turn duration contract for exact co-resident freezing effects."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class AuthoredTurnEffectFreeze(unittest.TestCase):
    def test_exact_frozen_effects_do_not_enter_the_boundary_tick_queue(self):
        definition = (SOURCE / "Private/Effects/OGNativeCombatEffect.cpp").read_text()
        self.assertIn("FreezeOtherTurnEffectIds==V.FreezeOtherTurnEffectIds", definition)
        self.assertIn("!Id.IsValid() || Id==Effect.EffectId || SeenFreezeTargets.Contains(Id)", definition)
        self.assertIn('Ref.System=TEXT("effect"); Ref.Id=Id; Out.Add(Ref);', definition)
        self.assertIn("Target->Specification.Effect.EffectId!=Id", definition)
        cpp = (SOURCE / "Private/Combat/OGTurnBattleNativeEffects.cpp").read_text()
        clock = cpp.split("::ProcessNativeEffectOwnerAction", 1)[1]
        self.assertIn("if (State.ExecutionMode==EOGCombatExecutionMode::World) return true;", clock)
        self.assertLess(clock.index("Freeze->FreezeOtherTurnEffectIds"), clock.index("Due.Sort"))
        self.assertLess(clock.index("!Frozen.Contains(I.EffectId)"), clock.index("Due.Sort"))
        self.assertLess(clock.index("Due.Sort"), clock.index("ApplyNativeDamageWithRules"))
        self.assertLess(clock.index("Due.Sort"), clock.index("--I.RemainingActions"))
        self.assertIn("D->Effect.RulePriority,Error,true,nullptr,true,Instance.EffectId", clock)


if __name__ == "__main__":
    unittest.main()
