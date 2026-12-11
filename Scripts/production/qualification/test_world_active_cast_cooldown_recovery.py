"""Portable save admission contract for an active accepted World cast's cooldown."""
from pathlib import Path
import unittest


class WorldActiveCastCooldownRecovery(unittest.TestCase):
    def test_exact_ready_at_is_required_for_modern_active_casts(self):
        cpp = (Path(__file__).resolve().parents[3] /
               "Source/OfflineGame/Private/Combat/OGNativeCombatCheckpoint.cpp").read_text()
        cast = cpp.split("for (const auto& Pair:B.WorldCasts)", 1)[1]
        cast = cast.split("Casters.Add", 1)[0].split("if (Version>=ExactWorldCastContactVersion)", 1)[1]
        self.assertIn('C.Root.SourceUnitId.ToString()+TEXT("|")+C.Root.SkillId.ToString()', cast)
        self.assertIn("B.WorldAbilityReadyAt.Find(CooldownKey)", cast)
        self.assertIn("!ReadyAt || !OGCheckedCombatClock::TryAdd(C.StartedAt,C.Specification.CooldownMilliseconds,ExpectedReadyAt)", cast)
        self.assertIn("*ReadyAt!=ExpectedReadyAt", cast)

    def test_later_world_reaction_can_legitimately_rearm_held_skill(self):
        cpp = (Path(__file__).resolve().parents[3] /
               "Source/OfflineGame/Private/Combat/OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("RearmedAt>=ExpectedReadyAt && RearmedAt<=S.WorldElapsedMilliseconds", cpp)
        self.assertIn("E.Type==EOGCombatLogEventType::ActionResolved && E.bInterrupt", cpp)
        self.assertIn("bRearmedByReaction=bHistoryTrimmed", cpp)
        self.assertIn("E.Type==EOGCombatLogEventType::ActionDeclared && !E.bInterrupt", cpp)

    def test_zero_endpoint_and_inconsistent_remaining_cooldown(self):
        maximum = (1 << 63) - 1
        admits = lambda start, cooldown, saved: start + cooldown <= maximum and saved == start + cooldown
        self.assertTrue(admits(0, 0, 0))
        self.assertFalse(admits(0, 0, None))
        self.assertTrue(admits(maximum-2, 2, maximum))
        self.assertFalse(admits(maximum-2, 3, maximum))
        self.assertFalse(admits(30, 5, 33))
        self.assertFalse(admits(30, 5, 36))


if __name__ == "__main__":
    unittest.main()
