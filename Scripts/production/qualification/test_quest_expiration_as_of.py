"""Portable wiring guard for canonical as-of narrative expiration."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp"


class QuestExpirationAsOfTests(unittest.TestCase):
    def test_future_closure_cannot_mask_an_effective_event_or_open_opportunity(self):
        text = SOURCE.read_text(encoding="utf-8")
        helper = text.split("bool FindNarrativeEventAsOf(", 1)[1].split("bool AcceptanceBaseline(", 1)[0]
        self.assertIn("Store.ListWorldEventsPage(EventSubject,Rule.EventType", helper)
        self.assertIn("if (Event.WorldTick > Tick || !EventRoleMatches(Event,Rule,EventSubject) || !EventPayloadMatches(Event,Rule)) continue;", helper)
        self.assertLess(helper.index("if (Event.WorldTick > Tick || !EventRoleMatches(Event,Rule,EventSubject) || !EventPayloadMatches(Event,Rule)) continue;"), helper.index("Out = Event;"))
        self.assertIn("Event.EventType != Rule.EventType || !AppliesTo(Event,EventSubject)", helper)
        self.assertIn("!Next.EventId.IsValid()", helper)
        self.assertIn("narrative event history did not advance", helper)
        self.assertIn("FindNarrativeEventAsOf(Store,Q->ExpirationEvent,C.RulerId,Subject,Tick,Expiration,Error)", text)


if __name__ == "__main__":
    unittest.main()
