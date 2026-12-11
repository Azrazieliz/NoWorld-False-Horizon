"""Portable wiring guard for published merchant allocation custody."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp"


class OfferPublicationAuthorityTests(unittest.TestCase):
    def test_only_exact_existing_publication_can_authorize_trade(self):
        text = SOURCE.read_text(encoding="utf-8")
        proof = text.split("bool FindOfferPublication(", 1)[1].split("FOGEntityId Party(", 1)[0]
        for marker in ("Event.EventType!=OfferEvent", "Event.PrimaryEntity!=OfferId",
                       "Event.WorldTick>Tick", "Store.ListWorldEventsPage(OfferId,OfferEvent",
                       "Store.TryReadWorldEvent(FOGEntityId(Guid)", "Remaining>=0 && Remaining<=Initial",
                       'TEXT("allowed_ruler_id")', 'TEXT("opens_tick_exact")', 'TEXT("closes_tick_exact")'):
            self.assertIn(marker, proof)
        preview = text.split("bool FOGObjectActionService::Preview(", 1)[1]
        self.assertLess(preview.index("FindOfferPublication("), preview.index("Out.OfferStateJson=OfferState"))
        publication = text.split("bool FOGObjectActionService::PublishOfferInTransaction(", 1)[1]
        self.assertLess(publication.index("Prior.PayloadJson!=Json"), publication.index('SetStringField(TEXT("publication_event_id")'))
        self.assertIn("Event.WorldTick=Tick; Event.PayloadJson=Json", publication)


if __name__ == "__main__":
    unittest.main()
