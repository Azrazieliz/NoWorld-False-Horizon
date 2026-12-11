"""Portable source contract for exact terminal quest outcomes (not native execution)."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp").read_text()


class QuestTerminalProof(unittest.TestCase):
    def test_completed_projection_validates_exact_retained_receipt(self):
        reader = SOURCE.split("bool LoadQuest(", 1)[1].split("bool LoadDialogue(", 1)[0]
        self.assertIn('if (Root->HasField(TEXT("completion_event_id")))', reader)
        for proof in ("!Out.bCompleted", "Store.TryReadWorldEvent(CompletionId",
                      "Receipt.EventId!=CompletionId", "Receipt.PrimaryEntity!=Ruler",
                      "Receipt.WorldTick!=P.ResolveWorldTick", "EOGNarrativeCommand::CompleteQuest",
                      "Content!=Id.ToString()", "Subject!=Out.SubjectId.ToString()"):
            self.assertIn(proof, reader)

    def test_terminal_writer_binds_actual_accepted_subject_in_same_transaction(self):
        apply = SOURCE.split("bool FOGNarrativeService::Apply(", 1)[1].split("bool FOGNarrativeService::GetConversation(", 1)[0]
        self.assertIn('Root->SetStringField(TEXT("completion_event_id"),RequestId.ToString())', apply)
        self.assertIn('Receipt->SetStringField(TEXT("completed_quest_subject_id"),Quote.Quest.SubjectId.ToString())', apply)
        self.assertLess(apply.index('TEXT("completion_event_id")'), apply.index("Store.AppendWorldEvent(Event"))
        self.assertLess(apply.index('TEXT("completed_quest_subject_id")'), apply.rindex("return Transaction.Commit()"))
