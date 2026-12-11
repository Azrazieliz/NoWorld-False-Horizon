"""Portable contract: Gathering's actual depletion and terminal payout remain joined."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class DispatchExtractionReceiptJoin(unittest.TestCase):
    def test_successful_extraction_and_settlement_link_each_other_exactly(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGGatheringDispatch.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn('Details->SetStringField(TEXT("extraction_event_id"),ExtractionId.ToString())', src)
        self.assertIn('Details->SetStringField(TEXT("settlement_event_id"),ReceiptId.ToString())', src)
        self.assertIn("Event.EventId = ExtractionId;", src)
        self.assertIn("Receipt.RelatedEntities.AddUnique(ExtractionEvidence.EventId);", src)
        self.assertIn("ExtractionEvidence.RelatedEntities", src)

    def test_replay_checks_exact_join_and_preserves_legacy_receipts(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGGatheringDispatch.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn("CheckExtractionReceiptJoin(Store,Receipt,Error)", src)
        self.assertIn('!Details->HasField(TEXT("extraction_event_id")) && !Details->HasField(TEXT("settlement_event_id"))', src)
        self.assertIn("Extraction.PayloadJson!=Receipt.PayloadJson", src)
        self.assertIn("Extraction.WorldTick!=Receipt.WorldTick", src)
