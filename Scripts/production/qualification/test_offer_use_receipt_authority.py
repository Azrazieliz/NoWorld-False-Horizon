"""Portable contract: finite offer availability comes from actual joined sales."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class OfferUseReceiptAuthority(unittest.TestCase):
    def test_typed_mutation_requires_its_exact_receipt_before_quote(self):
        src = (ROOT / "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn('AvailabilityProof == TEXT("v1") && !Offer->HasField(TEXT("availability_event_id"))', src)
        self.assertIn("(!bMustBeInitial || Remaining==Initial)", src)
        body = src.split("bool CheckOfferAvailabilityReceipt(", 1)[1]
        body = body.split("bool FindOfferPublication(", 1)[0]
        self.assertIn("Store.TryReadWorldEvent(EventId,Found,Event,Error)", body)
        self.assertIn("Event.WorldTick!=AvailabilityTick", body)
        self.assertIn("After==Remaining", body)
        self.assertIn("After==(Before== -1 ? -1 : Before-1)", body)
        self.assertIn('Offer->SetStringField(TEXT("availability_event_id"),RequestId.ToString())', src)
        self.assertIn('Receipt->SetStringField(TEXT("offer_uses_after_exact")', src)
        self.assertIn("Event.RelatedEntities.AddUnique(Fresh.OfferId)", src)
