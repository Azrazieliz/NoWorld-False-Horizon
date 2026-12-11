"""Portable source contract for quest progress and reward custody."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp").read_text()


class QuestCommittedCreditOrigin(unittest.TestCase):
    def test_exact_credit_set_is_bound_to_retained_decision(self):
        reader = SOURCE.split("bool VerifyQuestCreditReceipt(", 1)[1].split("bool LoadDialogue(", 1)[0]
        for marker in ('TEXT("quest_credit_event_id")', 'Store.TryReadWorldEvent(CreditId',
                       'Receipt.PrimaryEntity!=Ruler', 'Receipt.WorldTick>P.ResolveWorldTick',
                       'Subject!=State.SubjectId.ToString()', 'CreditHash!=QuestCreditFingerprint(State)',
                       'State.bCompleted ? EOGNarrativeCommand::CompleteQuest : EOGNarrativeCommand::AdvanceQuest'):
            self.assertIn(marker, reader)
        self.assertIn("VerifyQuestCreditReceipt(Store,Ruler,Id,Out,P,Root,Error)", reader)

    def test_command_records_result_in_same_payout_transaction(self):
        writer = SOURCE.split("bool FOGNarrativeService::Apply(", 1)[1]
        for marker in ('Root->SetStringField(TEXT("quest_credit_event_id"),RequestId.ToString())',
                       'Receipt->SetStringField(TEXT("quest_credit_hash"),QuestCreditFingerprint(Quote.Quest))'):
            self.assertLess(writer.index(marker), writer.index("Store.AppendWorldEvent(Event"))
