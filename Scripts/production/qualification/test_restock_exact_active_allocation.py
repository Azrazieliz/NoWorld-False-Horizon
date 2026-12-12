"""Portable contract: supplier stock can move only for the current actual allocation."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class RestockExactActiveAllocation(unittest.TestCase):
    def test_exact_published_source_precedes_cooldown_and_any_stock_transfer(self):
        src = (ROOT / "Objects/OGMerchantRestock.cpp").read_text(encoding="utf-8")
        check = src.index("ReadActiveAuthoredAllocation(Merchant,Offer,Tick,ActiveAllocation,Error)")
        self.assertLess(check, src.index("ReadDeliveryTick(Store,StateId"))
        self.assertLess(check, src.index("FOGCivilizationLogisticsService(Store).StartShipment("))
        self.assertIn("if (!ActiveAllocation) continue;", src)

    def test_current_allocation_checks_profile_identity_and_proven_physical_offer_state(self):
        src = (ROOT / "Objects/OGObjectActionService.cpp").read_text(encoding="utf-8")
        guard = src.split("bool FOGObjectActionService::ReadActiveAuthoredAllocation(", 1)[1]
        guard = guard.split("bool FOGObjectActionService::PublishOffers(", 1)[0]
        self.assertIn("AuthoredPublicationId(Counterparty,Spec.PublicationId,Spec.ActionId)", guard)
        self.assertIn("RetainedPublication!=ExpectedPublication.ToString()", guard)
        self.assertIn("FindOfferPublication(Store,Id,Offer", guard)
        self.assertIn("CheckOfferAvailabilityReceipt(Store,Id,Offer", guard)
