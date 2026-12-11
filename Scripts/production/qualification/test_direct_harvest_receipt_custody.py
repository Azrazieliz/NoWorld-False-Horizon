"""Portable contract: a direct harvest replay must attest its actual source and delivery."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class DirectHarvestReceiptCustody(unittest.TestCase):
    def test_receipt_proves_source_and_any_stowed_item_delivery(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGGate02R1EcologyMutation.cpp").read_text(
            encoding="utf-8"
        )
        receipt = src.split("bool MatchesHarvestReceipt(", 1)[1]
        receipt = receipt.split("bool AOGStartingRegionGenerator::", 1)[0]
        for marker in ("Event.RelatedEntities.Contains(SourceEntity)",
                       "RecordedSourceEntity != SourceEntity.ToString()",
                       'LinkedId(TEXT("item_id"))', 'LinkedId(TEXT("container_id"))',
                       "Event.RelatedEntities.Contains(FOGEntityId(Id))"):
            self.assertIn(marker, receipt)
        self.assertIn("Gate02StableScatterId, StableEntityId, ResourceId", src)
        self.assertEqual(src.count("Gate02StableScatterId, StableEntityId, ResourceId"), 2)
