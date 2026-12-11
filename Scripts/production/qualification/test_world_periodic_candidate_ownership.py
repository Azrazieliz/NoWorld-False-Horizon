"""Portable call-path guard for due World effect ticks and expiration."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class WorldPeriodicCandidateOwnership(unittest.TestCase):
    def test_due_world_effect_settles_without_nested_candidate(self):
        clock = (SOURCE / "OGWorldAbilityRuntime.cpp").read_text()
        advance = clock.split("bool FOGTurnBattle::AdvanceWorldCombatClock", 1)[1]
        self.assertLess(advance.index("Candidate.bCombatMutationCandidate,true"), advance.index("Candidate.ProcessNativeWorldEffectClock"))
        effect = (SOURCE / "OGTurnBattleWorldEffects.cpp").read_text()
        self.assertIn("return ResolveNativeReactions(Error) && ResolvePendingReplacementsMutating(Error);", effect)
        self.assertNotIn("ResolvePendingReplacements(Error)", effect)
        self.assertLess(advance.index("Candidate.ProcessNativeWorldEffectClock"), advance.index("CommitCombatCandidate"))

    def test_existing_root_guard_remains_strict(self):
        battle = (SOURCE / "OGTurnBattle.cpp").read_text()
        self.assertIn("if (!bCombatMutationCandidate && !bExternalCombatStateBorrowed) return true;", battle)
        self.assertIn("if (!CanBeginRootCombatMutation(OutError)) return false;", battle.split("bool FOGTurnBattle::ResolvePendingReplacements(", 1)[1])


if __name__ == "__main__":
    unittest.main()
