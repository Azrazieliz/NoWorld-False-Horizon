"""Portable wiring guard for persistent quest failure and missed outcomes."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp"


class QuestTerminalClosureWitnessTests(unittest.TestCase):
    def test_terminal_failure_and_missed_status_require_their_causal_receipts(self):
        text = SOURCE.read_text(encoding="utf-8")
        proof = text.split("bool VerifySavedQuestClosure(", 1)[1].split("bool LoadQuest(", 1)[0]
        for marker in ('TEXT("closure_event_id")', "Store.TryReadWorldEvent(CauseId",
                       "ProjectId(Ruler,Kind,Quest,CauseId)", "Store.TryReadWorldEvent(ReceiptId",
                       "Receipt.WorldTick!=Cause.WorldTick", "Receipt.PrimaryEntity!=Ruler",
                       'TEXT("cause_event_id")', "Content!=Quest.ToString()", "SavedKind!=Kind"):
            self.assertIn(marker,proof)
        quest = text.split("bool LoadQuest(",1)[1].split("bool LoadDialogue(",1)[0]
        self.assertIn('Out.bResolvedByWorld ? TEXT("quest_resolved_by_world") : TEXT("quest_failed")',quest)
        self.assertIn('VerifySavedQuestClosure(Store,Ruler,Id,Out.SubjectId,P,Root,Kind',quest)
        lifecycle = text.split("bool FOGNarrativeService::ReconcileQuestLifecycle(",1)[1]
        self.assertIn('Resolved ? TEXT("quest_opportunity_resolved_by_world") : TEXT("quest_missed")',lifecycle)
        self.assertIn('VerifySavedQuestClosure(Store,Ruler,Quest.QuestId,Subject,Project,Payload,Kind',lifecycle)
        self.assertIn("bMissed=!Resolved && CauseTick<=Tick",lifecycle)


if __name__ == "__main__":
    unittest.main()
