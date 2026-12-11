"""Portable write-path checks for verified victory independent of a loot claim."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat/OGCombatRewardDefinition.cpp"


class AuthoredVictoryReceiptTests(unittest.TestCase):
    def test_receipt_requires_same_authored_opening_terminal_owner_and_battle(self):
        source = SOURCE.read_text()
        proof = source.split("bool WriteAuthoredVictoryReceipt(", 1)[1].split("bool CheckPriorReward(", 1)[0]
        for exact in ("State.EncounterDefinitionId.IsValid()", "EncounterOpeningReceiptId(State.BattleId)",
                      "Opening.PrimaryEntity!=Ruler", "Opening.EventId!=OpeningId",
                      "Opening.WorldTick>Completion.WorldTick", "OpeningBattle!=State.BattleId",
                      "OpeningEncounter.Equals(Encounter", "CompletionEncounter.Equals(Encounter",
                      'TEXT("combat.victory_resolved")', "Prior.PayloadJson.Equals(Receipt.PayloadJson",
                      "Store.AppendWorldEvent(Receipt,Error)"):
            self.assertIn(exact, proof)
        self.assertNotIn("trusted_auto_clear", proof)

    def test_no_reward_battle_can_still_write_positive_victory_evidence(self):
        victory = SOURCE.read_text().split("::ApplyCommittedVictory(", 1)[1]
        write = victory.index("WriteAuthoredVictoryReceipt(")
        self.assertLess(victory.index("if (!Out.bVictory)"), write)
        self.assertLess(write, victory.index("!Store.CommitTransaction(Error)"))
        self.assertLess(victory.index("for (const auto* Unit:Defeated)"), write)
        self.assertIn("Out.VictoryEvidenceEventId", victory[write:])
        self.assertIn("Store.IsWriteTransactionActive()", victory)
