"""Portable shared battle outcome projection checks; no native execution."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"

class BattleOutcomeTeamProjectionTests(unittest.TestCase):
    def test_journal_and_real_completion_share_one_mode_sensitive_rule(self):
        journal = (SRC / "Private/Combat/OGCombatActionJournal.cpp").read_text()
        battle = (SRC / "Private/Combat/OGTurnBattle.cpp").read_text()
        types = (SRC / "Public/Combat/OGTurnBattle.h").read_text()
        projection = journal.split("void AddOutcomeState", 1)[1].split("bool AddUnitDelta", 1)[0]
        completion = battle.split("void FOGTurnBattle::EvaluateBattleCompletion", 1)[1]
        self.assertIn("State.KeepsTeamInContention(Unit)", projection)
        self.assertIn("State.KeepsTeamInContention(Unit)", completion)
        self.assertIn("ExecutionMode==EOGCombatExecutionMode::World ?", types)
        self.assertIn("Unit.IsLivingFieldTarget() ||", types)
        self.assertIn("!(bWorldPartyRulerDefeatTerminal && WorldPartyMembers.Contains(Unit.UnitEntityId))", types)
        self.assertIn("WorldPartyMembers.Contains(Unit.UnitEntityId) && Unit.Presence!=EOGCombatPresence::Removed && Unit.IsAlive()", types)
        self.assertIn(": (Unit.Presence!=EOGCombatPresence::Removed && Unit.IsAlive())", types)

if __name__ == "__main__":
    unittest.main()
