"""Portable contract for the ordinary Turn clock of a committed Ruler Command."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class RulerCommandClockWitness(unittest.TestCase):
    def test_writer_uses_turn_phase_and_preserves_ordinary_turn(self):
        source = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        branch = source.split("if (bRulerCommand &&", 1)[1]
        self.assertIn("Before.ExecutionMode!=EOGCombatExecutionMode::Turn || After.ExecutionMode!=EOGCombatExecutionMode::Turn", branch)
        self.assertIn("Before.ResolvedOrdinaryTurns!=After.ResolvedOrdinaryTurns", branch)
        self.assertIn('Payload->SetObjectField(TEXT("ruler_command_clock"),Clock)', branch)

    def test_recovery_checks_exact_new_witness_without_rejecting_legacy(self):
        source = (SOURCE / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        branch = source.split('if (Payload->HasField(TEXT("ruler_command_clock")))', 1)[1]
        self.assertIn("State.RulerCommandUses.FindRef(CommandId)!=Uses", branch)
        self.assertIn("State.RulerCommandReadyAt.FindRef(CommandId)!=Deadline", branch)
        self.assertIn("State.ResolvedOrdinaryTurns!=Turn", branch)
        self.assertIn("State.ExecutionMode!=EOGCombatExecutionMode::Turn", branch)


if __name__ == "__main__":
    unittest.main()
