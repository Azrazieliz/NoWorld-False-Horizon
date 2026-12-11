"""Portable source contract for the site that opened a physical trade."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class NativeTradeExactSite(unittest.TestCase):
    def test_only_canonical_resident_presence_provides_site(self):
        src = (ROOT / "Private/Objects/OGObjectOfferDefinition.cpp").read_text()
        read = src.split("bool UOGObjectOfferDefinitionReceiver::ReadActiveWorldOfferLease(", 1)[1].split(
            "bool UOGObjectOfferDefinitionReceiver::HasActiveWorldOfferAction(", 1)[0]
        self.assertIn("if (OutResidentSite) *OutResidentSite = FOGEntityId();", read)
        self.assertLess(read.index("TryReadResidentNpcPresence"), read.index("*OutResidentSite = Resident.LocationId"))

    def test_open_review_and_confirm_share_admitted_site(self):
        ui = (ROOT / "Private/UI/OGGate12NativeRulerInventory.cpp").read_text()
        self.assertIn("WorldObjectOfferResidentSite=AdmittedResidentSite", ui)
        self.assertIn("CurrentResidentSite == WorldObjectOfferResidentSite", ui)
        self.assertIn("HasCurrentWorldObjectOffer(Review.ActionId)", ui)
        confirm = ui.split("else if (ObjectConfirm)", 1)[1].split(
            'else if (Action.StartsWith(TEXT("inventory/object/review/")))', 1)[0]
        self.assertLess(confirm.index("HasCurrentWorldObjectOffer(Review.ActionId)"),
                        confirm.index("Session.ConfirmOwnedObjectAction"))
