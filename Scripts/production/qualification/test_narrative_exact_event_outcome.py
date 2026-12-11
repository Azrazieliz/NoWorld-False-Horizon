"""Portable contract for exact authored canonical event outcome predicates."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative"


class NarrativeExactEventOutcome(unittest.TestCase):
    def test_outcome_guard_is_shared_across_read_credit_baseline_and_closure(self):
        src = (ROOT / "OGNarrativeService.cpp").read_text()
        self.assertIn("(*Value)->Type!=EJson::String", src)
        self.assertIn("Actual.Equals(Need.Value,ESearchCase::CaseSensitive)", src)
        for marker in ("EventPayloadMatches(Cause,*Rule)", "EventPayloadMatches(Event,Rule)",
                       "EventPayloadMatches(Event,Objective.Event)", "EventPayloadMatches(E,O.Event)"):
            self.assertIn(marker, src)
        self.assertIn("Store.ListWorldEventsPage(Subject,O.Event.EventType", src)

    def test_authoring_and_hash_own_exact_stable_rules_without_default_change(self):
        catalog = (ROOT / "OGNarrativeCatalog.cpp").read_text()
        self.assertIn('Child(O,TEXT("payload_string_equals"),Payload', catalog)
        self.assertIn("ValidEventPayload(Q.ExpirationEvent)", catalog)
        self.assertIn("ValidEventPayload(O.Event)", catalog)
        stamp = (ROOT / "OGNarrativeFingerprint.cpp").read_text()
        self.assertIn("if (Event.PayloadStringEquals.IsEmpty()) return;", stamp)
        self.assertIn("Keys.Sort()", stamp)
