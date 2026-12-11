"""Execute the real Report UPSERT against the migration's typed projection schema."""
from contextlib import closing
import json
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.PackagesReports.cpp"
DDL = ROOT / "Database/Migrations/0014_packages_reports_management.sql"


class ReportOriginHistoryTests(unittest.TestCase):
    def setUp(self):
        method = SOURCE.read_text(encoding="utf-8").split("::UpsertReport(", 1)[1]
        method = method.split("::TryReadReport(", 1)[0]
        sql_literals = method.split("const char* Sql =", 1)[1].split("if (sqlite3_prepare_v2", 1)[0]
        self.sql = "".join(json.loads(m.group()) for m in re.finditer(r'"(?:\\.|[^"\\])*"', sql_literals))
        self.assertIn("sqlite3_changes(Database) == 1", method)
        self.assertLess(method.index("BeginTransaction"), method.index("UpsertEntity"))
        self.assertIn("RollbackTransaction", method)
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        reports_ddl = DDL.read_text(encoding="utf-8").split("CREATE TABLE IF NOT EXISTS reports (", 1)[1]
        reports_ddl = "CREATE TABLE IF NOT EXISTS reports (" + reports_ddl.split("CREATE INDEX", 1)[0]
        self.db.executescript(
            "PRAGMA foreign_keys=ON; CREATE TABLE entities(id TEXT PRIMARY KEY); "
            "CREATE TABLE world_events(event_id TEXT PRIMARY KEY, world_tick INTEGER); "
            "INSERT INTO entities VALUES ('report'), ('none'), ('owner'), ('foreign'); "
            "INSERT INTO world_events VALUES ('original',100), ('other',99), ('future',103), ('fractional',99.5); "
            + reports_ddl
        )

    def upsert(self, report="report", source="original", created=101, ack=None, payload="{}", owner="owner"):
        return self.db.execute(self.sql, (report, owner, source, "threat", 1, created, ack, payload)).rowcount

    def read(self, report="report"):
        return self.db.execute(
            "SELECT source_world_event_id,created_world_tick,acknowledged_world_tick,payload_json "
            "FROM reports WHERE report_entity_id=?", (report,)
        ).fetchone()

    def test_existing_source_and_creation_are_immutable(self):
        self.assertEqual(self.upsert(), 1)
        for source in ("other", None, "future", "missing", "fractional"):
            with self.subTest(source=source):
                self.assertEqual(self.upsert(source=source, payload="rejected"), 0)
                self.assertEqual(self.read(), ("original", 101, None, "{}"))
        self.assertEqual(self.upsert(created=102), 0)
        self.assertEqual(self.upsert(ack=102, payload="updated"), 1)
        self.assertEqual(self.upsert(ack=101), 0)
        self.assertEqual(self.upsert(ack=None), 0)
        self.assertEqual(self.read(), ("original", 101, 102, "updated"))

    def test_existing_recipient_cannot_be_rebound_by_raw_projection_write(self):
        self.assertEqual(self.upsert(), 1)
        self.assertEqual(self.upsert(owner="foreign", ack=102, payload="foreign replacement"), 0)
        self.assertEqual(self.db.execute("SELECT owner_entity_id, payload_json FROM reports").fetchone(),
                         ("owner", "{}"))
        self.assertEqual(self.upsert(ack=102, payload="original owner acknowledgement"), 1)

    def test_entity_kind_custody_is_inside_the_local_savepoint(self):
        method = SOURCE.read_text().split("::UpsertReport(", 1)[1].split("::TryReadReport(", 1)[0]
        self.assertLess(method.index("BeginTransaction"), method.index("TryReadEntity(Report.ReportId"))
        self.assertLess(method.index('Found && ExistingKind!=TEXT("report")'), method.index("UpsertEntity"))
        self.assertIn('if (Found && ExistingKind!=TEXT("report"))\n        return Fail(', method)

    def test_source_can_be_absent_but_cannot_be_forged_or_follow_report(self):
        for source in ("future", "missing", "fractional"):
            self.assertEqual(self.upsert(source=source), 0)
            self.assertIsNone(self.read())
        self.assertEqual(self.upsert(source=None), 1)
        self.assertEqual(self.upsert(), 0)
        self.assertEqual(self.read(), (None, 101, None, "{}"))


if __name__ == "__main__":
    unittest.main()
