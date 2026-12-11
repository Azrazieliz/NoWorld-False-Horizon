"""Portable call-path evidence for the latest authored victory in the same context."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class PreviousAuthoredVictoryContextTests(unittest.TestCase):
    def test_only_new_verified_win_can_advance_context_in_commit_order(self):
        source = (SOURCE / "Combat/OGCombatRewardDefinition.cpp").read_text()
        writer = source.split("bool WriteAuthoredVictoryReceipt(", 1)[1].split("bool CheckPriorReward(", 1)[0]
        self.assertIn("Store.AppendWorldEvent(Receipt,Error)", writer)
        self.assertIn("AdvanceLastVictoryContext(Store,Ruler,State.EncounterDefinitionId,Receipt,Error)", writer)
        self.assertLess(writer.index("else\n    {"), writer.index("AdvanceLastVictoryContext"))
        pointer = source.split("bool AdvanceLastVictoryContext(", 1)[1].split("bool WriteAuthoredVictoryReceipt(", 1)[0]
        self.assertIn("Receipt.WorldTick<Previous.WorldTick", pointer)
        self.assertIn("Store.UpsertEntity(LastVictoryContextId(Ruler,Encounter)", pointer)
        self.assertNotIn("Receipt.EventId<", pointer)

    def test_previous_evidence_reads_exact_owner_context_opening_and_terminal(self):
        source = (SOURCE / "Combat/OGCombatRewardDefinition.cpp").read_text()
        reader = source.split("bool ReadLastVictoryContext(", 1)[1].split("bool AdvanceLastVictoryContext(", 1)[0]
        for exact in ("LastVictoryContextId(Ruler,Encounter)", "StoredRuler!=Ruler", "StoredEncounter.Equals(",
                      "Victory.WorldTick!=Tick", "Victory.EventId!=AuthoredVictoryReceiptId(Ruler,Battle)",
                      "OpeningId!=FOGCombatActionJournal::EncounterOpeningReceiptId(Battle)",
                      "LinkedOpening.WorldTick>Tick", "LinkedCompletion.WorldTick!=Tick",
                      'TEXT("battle_status_after")'):
            self.assertIn(exact, reader)
        opening = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        opening = opening.split("FOGWorldEvent OpeningEvent;", 1)[1].split("LastNativeBattleOutcome=", 1)[0]
        self.assertLess(opening.index("ReadLastAuthoredVictory("), opening.index("AppendWorldEvent(OpeningEvent"))
        self.assertIn('TEXT("previous_authored_victory_receipt_id")', opening)
        self.assertNotIn("trusted_auto_clear", opening)
