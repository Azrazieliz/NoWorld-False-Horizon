"""Portable wiring for dependent narrative completion authority."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp"


class DependentQuestCompletionReceiptTests(unittest.TestCase):
    def test_completed_quest_condition_uses_as_of_immutable_command_receipt(self):
        text = SOURCE.read_text(encoding="utf-8")
        proof, conditions = text.split("bool FindQuestCompletionReceipt(", 1)[1].split("bool Conditions(", 1)
        for marker in ("CompletionTick>AsOf", "Store.ListWorldEventsPage(Ruler,NarrativeReceiptType",
                       "Event.WorldTick<CompletionTick", "Event.PrimaryEntity!=Ruler",
                       "IsNarrativeReceiptSchema(Schema)", "Content!=Quest.ToString()",
                       "EOGNarrativeCommand::CompleteQuest"):
            self.assertIn(marker, proof)
        dependency = conditions.split("C.RequiredDiscoveries", 1)[0]
        self.assertIn("FindQuestCompletionReceipt(Store,Context.RulerId,Id,State.UpdatedWorldTick,Tick", dependency)
        self.assertIn("StampEvent(Stamp,Completion)", dependency)
        self.assertIn("!Completion.EventId.IsValid()", dependency)


if __name__ == "__main__":
    unittest.main()
