"""Portable contract: a live merchant only exposes actions from its active profile."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class TradeRequiresLiveOfferAction(unittest.TestCase):
    def test_receiver_proves_exact_action_under_the_existing_lease(self):
        src = (ROOT / "Objects/OGObjectOfferDefinition.cpp").read_text(encoding="utf-8")
        self.assertIn("CurrentLease == ExpectedLease", src)
        self.assertIn("Prepared->Offers.ContainsByPredicate", src)
        self.assertIn("Offer.ActionId == ActionId", src)

    def test_ui_rejects_out_of_profile_actions_in_review_and_confirm(self):
        src = (ROOT / "UI/OGGate12NativeRulerInventory.cpp").read_text(encoding="utf-8")
        self.assertIn("HasCurrentWorldObjectOffer(Review.ActionId)", src)
        self.assertIn("HasCurrentWorldObjectOffer(Id)", src)
        self.assertIn("!HasCurrentWorldObjectOffer(Action.ActionId)", src)
        self.assertIn("Receiver->HasActiveWorldOfferAction(Counterparty,SourceLease,Action.ActionId)", src)
