"""Portable integration checks: historical setup equality is evidence, not replay permission."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class PreviousManualSetupEvidenceTests(unittest.TestCase):
    def test_match_requires_prior_manual_chain_and_equal_actual_opening_references(self):
        journal = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        match = journal.split("::PreviousManualTurnOpeningSetupMatches(", 1)[1]
        match = match.split("::BuildEncounterStartedEvent(", 1)[0]
        for exact in ('combat.victory_resolved', "ReadWorldEvent(PreviousOpeningId",
                      "ReadWorldEvent(CompletionId", 'manual_turn_participation_verified',
                      'opening_setup_references_match_at_all_recorded_turn_commands',
                      "SameSetupObjects(**PriorSetup,**CurrentSetup)", "SameSetupValues(*PriorCommands,*CurrentCommands)",
                      "SameSetupObjects(*PriorFormation,*CurrentFormation)", "MatchingSetupFormation("):
            self.assertIn(exact, match)

    def test_actual_new_opening_projects_evidence_only_after_verified_previous_victory_read(self):
        core = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        opening = core.split("FOGWorldEvent OpeningEvent;", 1)[1].split("LastNativeBattleOutcome=", 1)[0]
        self.assertLess(opening.index("ReadLastAuthoredVictory("), opening.index("PreviousManualTurnOpeningSetupMatches("))
        self.assertLess(opening.index("PreviousManualTurnOpeningSetupMatches("), opening.index("AppendWorldEvent(OpeningEvent"))
        self.assertIn('TEXT("previous_manual_turn_same_opening_setup_evidence")', opening)
        self.assertNotIn("trusted_auto_clear", opening)
        self.assertNotIn("SetPlayerTurnAutoEnabled(", opening)
