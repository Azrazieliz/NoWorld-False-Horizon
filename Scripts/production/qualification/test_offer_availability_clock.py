"""Portable contract: real stock-backed offer availability has its own causal clock."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class OfferAvailabilityClock(unittest.TestCase):
    def test_quote_rejects_newer_availability_and_trade_stamps_consumption(self):
        src = (ROOT / "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn('Integer(Offer,TEXT("availability_tick_exact"),AvailabilityTick)', src)
        self.assertIn("AvailabilityTick>Tick", src)
        self.assertIn('Offer->SetStringField(TEXT("availability_tick_exact"),LexToString(Tick));', src)

    def test_publication_cannot_overwrite_newer_or_unrelated_live_allocation(self):
        src = (ROOT / "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp").read_text(
            encoding="utf-8"
        )
        pub = src.split("bool FOGObjectActionService::PublishOfferInTransaction(", 1)[1]
        self.assertIn('CurrentKind!=TEXT("object_action_offer")', pub)
        self.assertIn("CurrentPublication.WorldTick>Tick", pub)
        self.assertIn("AvailableSince>Tick", pub)
        self.assertLess(pub.index("AvailableSince>Tick"),pub.index("Store.UpsertEntity(Id"))
