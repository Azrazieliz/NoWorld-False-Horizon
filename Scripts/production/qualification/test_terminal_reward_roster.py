"""Portable wiring guard for reward-relevant terminal encounter custody."""
from pathlib import Path
import unittest

COMBAT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class TerminalRewardRosterTests(unittest.TestCase):
    def test_terminal_writer_and_economic_consumer_share_exact_roster(self):
        journal = (COMBAT / "OGCombatActionJournal.cpp").read_text(encoding="utf-8")
        self.assertIn('if (State.Status==EOGTurnBattleStatus::Completed)', journal)
        self.assertIn('TEXT("terminal_reward_roster_proof")', journal)
        for field in ("State.ExecutionMode", "Unit.UnitEntityId.ToString()", "Unit.IdentityId.ToString()",
                      "Unit.SkillSet.CurrentForm.ToString()", "Unit.TeamIndex", "Unit.Presence", "Unit.IsAlive()"):
            proof = journal.split("FString FOGCombatActionJournal::TerminalRewardRosterProof(", 1)[1]
            self.assertIn(field, proof)
        self.assertIn("Units.Sort()", proof)
        reward = (COMBAT / "OGCombatRewardDefinition.cpp").read_text(encoding="utf-8")
        apply = reward.split("bool FOGCombatRewardService::ApplyCommittedVictory(", 1)[1]
        self.assertLess(apply.index('TryGetStringField(TEXT("terminal_reward_roster_proof")'),
                        apply.index("Objects.ApplyWithinTransaction("))
        self.assertIn("RosterProof!=FOGCombatActionJournal::TerminalRewardRosterProof(State)", apply)


if __name__ == "__main__":
    unittest.main()
