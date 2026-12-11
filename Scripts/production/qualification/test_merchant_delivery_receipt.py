"""Portable chronology guard for canonical merchant delivery receipts."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Objects/OGMerchantRestock.cpp"


class MerchantDeliveryReceiptTests(unittest.TestCase):
    def test_delivery_cooldown_requires_immutable_matching_receipt(self):
        text = SOURCE.read_text(encoding="utf-8")
        proof = text.split("bool HasMatchingDeliveryReceipt(", 1)[1].split("bool EligibleSupplier(", 1)[0]
        for condition in ("Event.EventType==DeliveryEventKind", "Event.PrimaryEntity==Merchant",
                          "Event.WorldTick==Tick", "Event.PayloadJson==Json",
                          "Store.TryReadWorldEvent(FOGEntityId(Guid)", "Store.ListWorldEventsPage(Merchant,DeliveryEventKind",
                          'State->HasField(TEXT("delivery_event_id"))', "Event.WorldTick<Tick"):
            self.assertIn(condition, proof)
        self.assertIn("HasMatchingDeliveryReceipt(Store,Merchant,Last,Json,", proof)
        restock = text.split("bool FOGObjectActionService::RestockOffers(", 1)[1]
        self.assertLess(restock.index("ReadDeliveryTick("), restock.index("Tick-Last<Rule.DeliveryIntervalTicks"))
        self.assertIn('Receipt->SetStringField(TEXT("delivery_event_id"),DeliveryId.ToString())', restock)
        self.assertIn("Store.UpsertEntity(StateId,DeliveryStateKind,Tick,Event.PayloadJson,Error)", restock)


if __name__ == "__main__":
    unittest.main()
