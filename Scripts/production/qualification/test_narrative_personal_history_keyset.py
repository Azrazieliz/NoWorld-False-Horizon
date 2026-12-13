from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative/OGNarrativeChronicle.cpp"


class NarrativePersonalHistoryKeysetTests(unittest.TestCase):
    def test_fill_page_from_visible_owned_as_of_records(self):
        source = SOURCE.read_text()
        self.assertIn("while (true)", source)
        self.assertIn("Event.PrimaryEntity != Ruler->BoundRulerId", source)
        self.assertIn("Event.WorldTick < 0 || Event.WorldTick > Now", source)
        self.assertLess(source.index("!DescribeMemoryReceipt(Receipt,Summary)) continue;"), source.index("if (Visible.Num() == PageSize)"))
        self.assertIn("Scan = BackendNext;", source)
        self.assertIn("const TCHAR* Action=GetMemoryAction(Kind); if (!Action) return false;", source)
        self.assertNotIn("Index < FMath::Min(Events.Num(),PageSize)", source)

    def test_next_cursor_is_last_visible_and_needs_visible_lookahead(self):
        source = SOURCE.read_text()
        self.assertIn("Next = LastVisible;", source)
        self.assertLess(source.index("if (Visible.Num() == PageSize)"), source.index("Next = LastVisible;"))
        self.assertIn("LastVisible = {Event.WorldTick, Event.EventId};", source)
        self.assertIn("BackendNext.EventId.ToString() >= Scan.EventId.ToString()", source)
        self.assertNotIn("Events[PageSize - 1]", source)
