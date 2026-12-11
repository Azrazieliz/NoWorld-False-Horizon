"""Portable SQLite evidence for Project phase receipt read domains."""
from pathlib import Path
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.StrategyExpansion.cpp"


class ProjectPhaseExactReadTests(unittest.TestCase):
    def test_existing_schema_can_admit_a_fractional_due_tick_and_progress(self):
        migration = (ROOT / "Database/Migrations/0012_strategy.sql").read_text()
        prefix = "CREATE TABLE IF NOT EXISTS project_phases"
        schema = prefix + migration.split(prefix, 1)[1].split(";", 1)[0] + ";"
        with sqlite3.connect(":memory:") as db:
            db.executescript(schema)
            db.execute("INSERT INTO project_phases VALUES ('project','phase',4294967297,'active',0,10.75,2.5,'{}')")
            row = db.execute("SELECT typeof(resolve_world_tick), CAST(resolve_world_tick AS INTEGER), "
                             "typeof(progress_bps), CAST(progress_bps AS INTEGER), sequence & 4294967295 "
                             "FROM project_phases").fetchone()
            self.assertEqual(row, ("real", 10, "real", 2, 1))
            self.assertEqual(db.execute("SELECT 10>=resolve_world_tick FROM project_phases").fetchone(), (0,))

    def test_live_reader_proves_the_writer_domains_before_project_service_can_settle(self):
        read = SOURCE.read_text().split("::ListProjectPhases(", 1)[1].split("::UpsertProjectAssignment(", 1)[0]
        proof = read.split("FOGProjectPhaseRecord Phase;", 1)[0]
        for col, upper in ((1, "MAX_int32"), (3, "MAX_int64"), (4, "MAX_int64"), (5, "10000")):
            self.assertIn(f"OGSQLiteExactInteger::InRange(Statement, {col}, 0, {upper})", proof)
        self.assertIn("sqlite3_column_int64(Statement, 4) < sqlite3_column_int64(Statement, 3)", proof)
        self.assertIn("OutPhases.Reset()", proof)
