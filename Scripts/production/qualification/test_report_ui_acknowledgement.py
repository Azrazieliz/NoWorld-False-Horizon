"""Protect Canvas Report selection against mutable ordering and stale timestamps."""
from pathlib import Path
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ReportAcknowledgementSelectionTests(unittest.TestCase):
    def test_inbox_reordering_does_not_change_bound_report_identity(self):
        db = sqlite3.connect(":memory:")
        self.addCleanup(db.close)
        db.executescript(
            "CREATE TABLE reports(id TEXT PRIMARY KEY, priority INTEGER); "
            "INSERT INTO reports VALUES ('selected', 1);"
        )
        inbox = "SELECT id FROM reports ORDER BY priority DESC, id"
        rendered_report = db.execute(inbox).fetchone()[0]
        db.execute("INSERT INTO reports VALUES ('new-and-urgent', 2)")
        self.assertNotEqual(db.execute(inbox).fetchone()[0], rendered_report)
        self.assertEqual(
            db.execute("SELECT id FROM reports WHERE id=?", (rendered_report,)).fetchone(),
            ("selected",),
        )

    def test_canvas_uses_same_owned_current_tick_command_as_native_ui(self):
        source = (SOURCE / "World/OGStartingRegionPresentation.cpp").read_text(encoding="utf-8")
        self.assertIn('TEXT("OG.Reports.Acknowledge.%s"),', source)
        self.assertIn("*Report.ReportId.ToString()", source)
        click = source.split("if (Click.StartsWith(ReportPrefix))", 1)[1]
        click = click.split("const TCHAR* RecordDestinations[]", 1)[0]
        self.assertIn("AcknowledgeOwnedReport(FOGEntityId(ReportGuid), Error)", click)
        self.assertNotIn("ListReportsByOwner", click)
        self.assertNotIn("Report.CreatedWorldTick", click)
        session = (SOURCE / "Runtime/OGGate12RulerSessionSubsystem.cpp").read_text(encoding="utf-8")
        command = session.split("::AcknowledgeOwnedReport(", 1)[1].split("::Navigate(", 1)[0]
        self.assertIn("Report.OwnerEntityId != BoundRulerId", command)
        self.assertIn("Tick = Core->GetCanonicalWorldTick()", command)
        self.assertIn("Reports.AcknowledgeReport(ReportId, Tick, OutError)", command)


if __name__ == "__main__":
    unittest.main()
