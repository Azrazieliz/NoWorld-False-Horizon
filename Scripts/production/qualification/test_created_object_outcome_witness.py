"""Portable wiring guard for receipt-based replay of created object identities."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp"


class CreatedObjectOutcomeWitnessTests(unittest.TestCase):
    def test_receipt_replay_matches_minted_identity_and_typed_item_origin(self):
        text = SOURCE.read_text(encoding="utf-8")
        apply = text.split("bool FOGObjectActionService::ApplyImpl(", 1)[1]
        replay = apply.split("FOGObjectActionPreview Fresh;", 1)[0]
        for field in ("Id!=ObjectOutputId(RequestId,Ordinal++)", "Previous.RelatedEntities.Contains(Id)",
                      "Store.TryReadItemInstance(Id,Exists,Output,Error)", 'TEXT("origin_object_action")',
                      'TEXT("origin_event_id")', "OriginEvent!=RequestId.ToString()",
                      "CreatedItems.Add(Id)"):
            self.assertIn(field, replay)
        self.assertIn("Item.ItemId=ObjectOutputId(RequestId,Ordinal++)", apply)
        self.assertNotIn("Output.OwnerEntityId", replay)


if __name__ == "__main__":
    unittest.main()
