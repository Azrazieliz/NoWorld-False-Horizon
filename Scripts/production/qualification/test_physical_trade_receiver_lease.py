"""Portable source contract for actor-opened World trade lifetime."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class PhysicalTradeReceiverLeaseTests(unittest.TestCase):
    def test_only_exact_live_published_receiver_can_retain_opened_trade(self):
        src = (ROOT / "Objects/OGObjectOfferDefinition.cpp").read_text()
        self.assertIn("ActiveWorldOfferLease.Invalidate()", src)
        self.assertIn("ActiveWorldOfferLease = FGuid::NewGuid()", src)
        self.assertIn("BoundContext.EntityId != Counterparty", src)
        self.assertIn("BoundDefinition.Get() != Prepared.Get()", src)
        self.assertIn("ShowNativeObjectOffers(Counterparty, this, Error)", src)
        self.assertIn("const FOGEntityId Counterparty=BoundContext.EntityId;", src)
        hud = (ROOT / "World/OGWorldObjectOfferInteraction.cpp").read_text()
        self.assertIn("OpenWorldObjectActions(Counterparty, Receiver, OutError)", hud)

    def test_queued_review_and_confirmation_require_the_same_receiver_lease(self):
        ui = (ROOT / "UI/OGGate12NativeRulerInventory.cpp").read_text()
        self.assertIn("CurrentLease == WorldObjectOfferLease", ui)
        self.assertIn("Receiver->GetWorld() == GetWorld()", ui)
        confirm = ui.split("else if (ObjectConfirm)", 1)[1]
        self.assertLess(confirm.index("!HasCurrentWorldObjectOffer(Review.ActionId)"), confirm.index("Session.ConfirmOwnedObjectAction("))
        review = confirm.split('else if (Action.StartsWith(TEXT("inventory/object/review/")))', 1)[1]
        self.assertLess(review.index("!HasCurrentWorldObjectOffer(Id)"), review.index("Session.ReviewOwnedObjectAction("))
        self.assertNotIn("return OpenWorldObjectActions(Counterparty, nullptr, Error);", ui)


if __name__ == "__main__":
    unittest.main()
