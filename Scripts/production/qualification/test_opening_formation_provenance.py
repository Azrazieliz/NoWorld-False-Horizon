"""Portable source contract for the canonical pre-reaction formation receipt."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class OpeningFormationProvenanceTests(unittest.TestCase):
    def test_journal_preserves_pre_reaction_formation_and_command_slots(self):
        journal = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        opening = journal.split("::BuildEncounterStartedEvent(", 1)[1]
        opening = opening.split("::BuildWorldRuntimeEvent(", 1)[0]
        self.assertIn('Before.EncounterDefinitionId.ToString()', opening)
        self.assertIn('Before.Teams', opening)
        self.assertIn('Team.LeaderUnitId.ToString()', opening)
        self.assertIn('Lane.OrderedUnitIds', opening)
        self.assertIn('Before.RulerCommandSlots', opening)
        self.assertIn('SetArrayField(TEXT("opening_formation"),', opening)
        self.assertIn('SetArrayField(TEXT("opening_ruler_command_slots"),', opening)
        self.assertNotIn('After.Teams', opening)
        self.assertNotIn('After.RulerCommandSlots', opening)

    def test_production_receipt_uses_pre_reaction_state_transactionally(self):
        source = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        opening = source.split("FOGWorldEvent OpeningEvent;", 1)[1]
        opening = opening.split("LastNativeBattleOutcome=", 1)[0]
        self.assertIn("BuildEncounterStartedEvent(DevelopedState,Candidate->GetState(),", opening)
        self.assertLess(opening.index("AppendWorldEvent(OpeningEvent"), opening.index("CommitTransaction(OutError)"))
