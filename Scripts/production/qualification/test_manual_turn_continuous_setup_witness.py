"""Portable contract for conservative live-session continuous setup evidence."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ManualTurnContinuousSetupWitness(unittest.TestCase):
    def test_strict_live_journal_proof_does_not_resume_or_hide_interleaved_writes(self):
        core = (SRC / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        recovery = (SRC / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        marker = core.split("::CaptureLiveTurnSetupWitness(", 1)[1].split("::RefreshPlayerTurnRules(", 1)[0]
        self.assertIn("Published.LocalChanges==Transaction.LocalChanges", marker)
        self.assertIn("Published.DatabaseEpoch==Transaction.DatabaseEpoch", marker)
        self.assertIn("PlayerTurnSetupGeneration==Generation", marker)
        self.assertIn("Library->GetRevision()==DefinitionRevision", marker)
        action = core.split("::ApplyOwnedTurnActionTransaction(", 1)[1]
        self.assertLess(action.index("CommandStart==LiveTurnSetupWitness->Stamp"), action.index("WorldStore->BeginTransaction("))
        self.assertIn("bLiveSetupContinuity &= bOpeningSetupReferencesMatch", action)
        self.assertIn("LiveTurnSetupWitness.Reset()", recovery)

    def test_only_complete_existing_command_chain_gets_separate_optional_evidence(self):
        journal = (SRC / "Combat/OGCombatActionJournal.cpp").read_text()
        self.assertIn("live_turn_setup_continuity_witness", journal)
        self.assertIn("manual_turn_live_setup_continuity_verified", journal)
        self.assertIn("bAllRecordedSetupReferencesMatch && bContinuousSetup", journal)
        self.assertNotIn("trusted_auto_clear", journal)


if __name__ == "__main__":
    unittest.main()
