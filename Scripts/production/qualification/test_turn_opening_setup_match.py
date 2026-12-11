"""Portable integration checks: match exact opening references at each command."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class TurnOpeningSetupMatchTests(unittest.TestCase):
    def test_comparison_requires_canonical_opening_owner_battle_and_exact_shape(self):
        journal = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        match = journal.split("::MatchesSavedTurnOpeningSetupReferences(", 1)[1]
        match = match.split("::BuildEncounterStartedEvent(", 1)[0]
        for exact in ("Store.IsWriteTransactionActive()", "EncounterOpeningReceiptId(Battle)",
                      'Opening.EventType!=TEXT("combat.encounter_started")',
                      "Opening.PrimaryEntity!=Ruler", "Opening.WorldTick>WorldTick",
                      "ReceiptBattle!=Battle.ToString()", "SameSetupObjects(**Saved,*Current)"):
            self.assertIn(exact, match)
        self.assertIn("Pair.Key.Equals(Entry.Key,ESearchCase::CaseSensitive)", journal)
        self.assertIn("SameSetupValues(Left[Index],Right[Index])", journal)

    def test_published_comparison_does_not_turn_partial_setup_into_eligibility(self):
        core = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        action = core.split("::ApplyOwnedTurnActionTransaction(", 1)[1]
        self.assertIn("CaptureTurnOpeningSetupReferences(*WorldStore,Before,ActiveCombatRulerId", action)
        self.assertIn("ActiveEncounterDefinitionConsumers", action)
        self.assertLess(action.index("MatchesSavedTurnOpeningSetupReferences("),
                        action.index("Candidate.ApplyResolvedAction("))
        journal = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        chain = journal.split("::AnnotateManualTurnParticipation(", 1)[1]
        self.assertIn('TryGetBoolField(TEXT("opening_setup_references_match"),bMatches)', chain)
        self.assertIn('if (bAllRecordedSetupReferencesMatch)', chain)
        self.assertIn('TEXT("opening_setup_references_match_at_all_recorded_turn_commands")', chain)
        self.assertNotIn("trusted_auto_clear", chain)
