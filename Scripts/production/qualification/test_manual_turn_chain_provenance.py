"""Portable integration contract for complete, fail-closed Turn receipt-chain evidence."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ManualTurnChainTests(unittest.TestCase):
    def test_partial_or_mixed_history_cannot_be_promoted(self):
        journal = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        proof = journal.split("::AnnotateManualTurnParticipation(", 1)[1]
        for exact in ('combat.turn_action_resolved', 'local_player_turn_contact', 'non_player_turn',
                      "TurnOrdinal != ExpectedAfter", "Seen.Contains(Current.EventId)",
                      "ReadWorldEvent(PreviousId", "EncounterOpeningReceiptId(BattleId)",
                      'combat.encounter_started', "ExpectedAfter != 0", "bHasManualOrdinaryAction",
                      "Current.PrimaryEntity != Terminal.PrimaryEntity"):
            self.assertIn(exact, proof)
        self.assertNotIn("auto_clear", proof)

    def test_ordinary_turn_proof_links_actual_predecessor_and_terminal_receipt(self):
        core = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        apply = core.split("::ApplyOwnedTurnActionTransaction(", 1)[1]
        self.assertIn("CommandProvenance,LastNativeBattleReceipt", apply)
        self.assertIn("AnnotateManualTurnParticipation(*WorldStore,ActionEvent)", apply)
        self.assertLess(apply.index("AnnotateManualTurnParticipation("), apply.index("AppendWorldEvent(ActionEvent"))
        journal = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        for field in ("previous_turn_receipt_id", "ordinary_turns_before_exact", "ordinary_turns_after_exact",
                      "opening_ordinary_turns_exact", "manual_turn_participation_verified"):
            self.assertIn(f'TEXT("{field}")', journal)
