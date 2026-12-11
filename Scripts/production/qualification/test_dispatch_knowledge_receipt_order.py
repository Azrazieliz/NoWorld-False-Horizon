"""Portable contract: a Dispatch knowledge consequence is backed by its settlement."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class DispatchKnowledgeReceiptOrder(unittest.TestCase):
    def test_evaluator_stages_actual_typed_fact_instead_of_writing_orphan(self):
        src = (ROOT / "World/OGDispatchAuthored.cpp").read_text(encoding="utf-8")
        evaluate = src.split("bool OGDispatchAuthored::Evaluate(", 1)[1]
        self.assertIn('Outcome->SetObjectField(TEXT("recorded_fact"),Evidence)', evaluate)
        self.assertIn("OutKnowledgeFact = MoveTemp(Fact);", evaluate)
        self.assertNotIn("Store.UpsertKnowledgeFact", evaluate)

    def test_settlement_links_subject_and_appends_receipt_before_fact(self):
        src = (ROOT / "World/OGGatheringDispatch.cpp").read_text(encoding="utf-8")
        self.assertIn("bGathering || LocationDiscovery.IsSet() || KnowledgeFact.IsSet()", src)
        self.assertLess(src.index("Store.AppendWorldEvent(Receipt,Error)"),
                        src.index("Store.UpsertKnowledgeFact(KnowledgeFact.GetValue(),Error)"))
        self.assertLess(src.index("Store.UpsertKnowledgeFact(KnowledgeFact.GetValue(),Error)"),
                        src.index('CreateReport(Order.OwnerEntityId,Receipt.EventId,TEXT("dispatch")'))
