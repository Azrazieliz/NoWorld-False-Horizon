"""Portable contract for genuinely provable historical merchant quotes."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Objects"


class NativeTradeLegacyExactAllocation(unittest.TestCase):
    def test_exact_published_profile_and_initial_terms_disambiguate_legacy_state(self):
        src = (ROOT / "OGObjectActionService.cpp").read_text()
        publish = src.split("bool FindOfferPublication(", 1)[1].split("FOGEntityId Party(", 1)[0]
        self.assertIn("Event.EventId!=*ExpectedLegacyPublication", publish)
        self.assertIn("if (MatchedLegacy", publish)
        self.assertIn("Initial==*ExpectedLegacyInitialUses", publish)
        prove = src.split("bool FOGObjectActionService::ReadActiveAuthoredAllocation(", 1)[1].split(
            "bool FOGObjectActionService::PublishOffers(", 1)[0]
        self.assertIn("ExpectedLegacyQuote && State!=*ExpectedLegacyQuote", prove)
        self.assertIn("Remaining>Spec.RemainingUses", prove)

    def test_old_native_quote_never_succeeds_just_because_publication_field_is_missing(self):
        native = (ROOT / "OGObjectOfferDefinition.cpp").read_text()
        self.assertIn("MatchesLegacyAuthoredOfferQuote(Counterparty,*Spec,OfferStateJson,", native)
        self.assertNotIn('if (!Quote->HasField(TEXT("publication_event_id"))) return true;', native)
