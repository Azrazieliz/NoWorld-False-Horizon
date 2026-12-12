"""Portable source wiring guard for owner-projected Records belief labels."""
from pathlib import Path
import unittest

UI = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/UI"


class RecordsIntelligenceLabelsTests(unittest.TestCase):
    def test_widget_uses_shared_typed_status_without_reading_value(self):
        widget = (UI / "OGGate12NativeRulerWidget.cpp").read_text(encoding="utf-8")
        records = widget.split("::BuildRecords()", 1)[1].split(
            "::LoadSelectedPresentationPreference(", 1)[0]
        self.assertIn("BuildNativeRecords(Detail,*Session)", records)
        intelligence = (UI / "OGNativeRulerRecords.cpp").read_text(encoding="utf-8")
        self.assertIn("FOGReportPresentation::KnowledgeStateLabel(Entry.KnowledgeState)", intelligence)
        projection = (UI / "OGNativeRecordsPresentation.cpp").read_text().split("::ReadIntelligencePage(", 1)[1]
        self.assertLess(projection.index("VerifyProjectedKnowledgeFact("), projection.index("Row.Body=FactText(Knowledge.ValueJson)"))
        self.assertIn("if (Knowledge.KnowledgeState==EOGUiKnowledgeState::Unknown) continue;", projection)
        self.assertIn("Row.KnowledgeState=Knowledge.KnowledgeState", projection)
        self.assertNotIn('TEXT("Unconfirmed")', intelligence)
        self.assertNotIn("ValueJson", intelligence)
        self.assertNotIn("SourceEntityId", intelligence)

    def test_report_and_records_share_existing_distinct_labels(self):
        text = (UI / "OGReportPresentation.cpp").read_text(encoding="utf-8")
        self.assertIn("FOGReportPresentation::KnowledgeStateLabel(EOGUiKnowledgeState State)", text)
        for label in ("Confirmed", "Estimated", "Rumor", "Contradicted", "Outdated"):
            self.assertIn(f'case EOGUiKnowledgeState::{label}: return TEXT("{label}");', text)
        self.assertIn("if (Belief.IsEmpty()) continue;", text)


if __name__ == "__main__":
    unittest.main()
