"""Portable contract: a physical offer cannot adopt another allocation's balance."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class NativeTradeExactPublication(unittest.TestCase):
    def test_receipt_identity_is_derived_once_for_both_publisher_and_native_reader(self):
        publish = (ROOT / "Objects/OGObjectActionService.cpp").read_text(encoding="utf-8")
        receive = (ROOT / "Objects/OGObjectOfferDefinition.cpp").read_text(encoding="utf-8")
        self.assertIn("AuthoredPublicationId(Counterparty,Offer.PublicationId,Offer.ActionId)", publish)
        self.assertIn("AuthoredPublicationId(Counterparty,Spec->PublicationId,ActionId)", receive)
        self.assertIn("ClaimedId==ExpectedId.ToString()", receive)

    def test_canonical_quote_optional_legacy_fallback_keeps_typed_proof_to_confirmation(self):
        receive = (ROOT / "Objects/OGObjectOfferDefinition.cpp").read_text(encoding="utf-8")
        ui = (ROOT / "UI/OGGate12NativeRulerInventory.cpp").read_text(encoding="utf-8")
        self.assertIn('if (!Quote->HasField(TEXT("publication_event_id")))', receive)
        self.assertIn("MatchesLegacyAuthoredOfferQuote(Counterparty,*Spec,OfferStateJson,", receive)
        self.assertIn("!HasCurrentWorldObjectOffer(Review.ActionId) || !HasCurrentWorldOfferQuote(Review)", ui)
        self.assertIn("!HasCurrentWorldObjectOffer(Action.ActionId) || !HasCurrentWorldOfferQuote(Action)", ui)
