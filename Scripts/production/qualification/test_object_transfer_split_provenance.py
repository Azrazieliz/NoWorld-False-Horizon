"""Portable contract for physical settlement provenance of individually split units."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp").read_text()


class ObjectTransferSplitProvenance(unittest.TestCase):
    def test_exact_delivery_must_be_original_identity_or_a_real_split_from_this_receipt(self):
        proof = SOURCE.split("bool CheckPhysicalChangeReceipt(", 1)[1].split("bool CheckOfferAvailabilityReceipt(", 1)[0]
        self.assertIn("Store.TryReadItemInstance(Id,Exists,Physical,Error)", proof)
        self.assertIn("Physical.ItemId!=Id", proof)
        self.assertIn("if (Id!=SourceId)", proof)
        self.assertIn("Physical.CreatedWorldTick!=Event.WorldTick", proof)
        self.assertIn('History->TryGetStringField(TEXT("split_from_item_id"),Origin) || Origin!=SourceId.ToString()', proof)
        self.assertIn('History->TryGetStringField(TEXT("split_event_id"),SplitEvent) || SplitEvent!=Event.EventId.ToString()', proof)
        self.assertNotIn("Physical.OwnerEntityId", proof)

    def test_proof_runs_inside_canonical_replay_before_returning_success(self):
        retry = SOURCE.split("bool FOGObjectActionService::ApplyImpl(", 1)[1].split("    FOGObjectActionPreview Fresh;", 1)[0]
        self.assertLess(retry.index("CheckPhysicalChangeReceipt(Store,Previous,Receipt,Error)"),
                        retry.index("Store.CommitTransaction(Error)"))
