"""Portable SQLite tests of Project lifecycle writes and canonical ownership."""
import ast
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Territory.cpp"


class ProjectWriteAtomicityTests(unittest.TestCase):
    def setUp(self):
        self.writer = SOURCE.read_text().split("::UpsertProject(", 1)[1].split("::TryReadProject(", 1)[0]
        block = self.writer.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        self.sql = "".join(ast.literal_eval(s) for s in re.findall(r'"[^"\n]*"', block))
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.executescript("""PRAGMA foreign_keys=ON;
            CREATE TABLE entities(id TEXT PRIMARY KEY, revision INTEGER, state_json TEXT, created_world_tick INTEGER);
            CREATE TABLE locations(location_entity_id TEXT PRIMARY KEY REFERENCES entities(id));
            CREATE TABLE projects(project_entity_id TEXT PRIMARY KEY REFERENCES entities(id),
                owner_entity_id TEXT REFERENCES entities(id), location_entity_id TEXT REFERENCES entities(id),
                project_type_content_id TEXT, status INTEGER, start_world_tick INTEGER,
                resolve_world_tick INTEGER, progress_bps INTEGER, payload_json TEXT);
            CREATE TABLE project_phases(project_entity_id TEXT REFERENCES projects(project_entity_id),
                start_world_tick INTEGER, resolve_world_tick INTEGER);
            INSERT INTO entities VALUES ('project',0,'{"provenance":"retained"}',0),('owner',0,'{}',0),
                ('other-owner',0,'{}',0),('location',0,'{}',0),('other-location',0,'{}',0);
            INSERT INTO locations VALUES ('location'),('other-location');
        """)
        self.save("owner", "location", 2, 0)
        self.db.commit()

    def save(self, owner, location, deadline, progress, start=1, kind="type:work"):
        return self.db.execute(self.sql, ("project", owner, location, kind, 1, start, deadline,
                                         progress, '{"progress-data":"retained"}')).rowcount

    def test_owner_fixed_but_project_progress_and_deadline_can_change(self):
        self.assertEqual(self.save("other-owner", "location", 3, 10), 0)
        self.assertEqual(self.db.execute("SELECT owner_entity_id,resolve_world_tick,progress_bps FROM projects").fetchone(),
                         ("owner", 2, 0))
        self.assertEqual(self.save("owner", "location", 3, 10), 1)
        self.assertEqual(self.db.execute("SELECT owner_entity_id,resolve_world_tick,progress_bps FROM projects").fetchone(),
                         ("owner", 3, 10))

    def test_parent_cannot_detach_an_issued_phase_from_its_execution_context(self):
        self.assertEqual(self.save("owner", "location", 20, 0), 1)
        self.db.execute("INSERT INTO project_phases VALUES ('project', 5, 15)")
        self.assertEqual(self.save("owner", "location", 14, 100), 0)
        self.assertEqual(self.save("owner", "location", 20, 100, start=6), 0)
        self.assertEqual(self.save("owner", "other-location", 20, 100), 0)
        self.assertEqual(self.save("owner", "location", 20, 100, kind="type:substitute"), 0)
        self.assertEqual(self.save("owner", "location", 15, 100, start=5), 1)
        self.assertEqual(self.db.execute("SELECT start_world_tick,resolve_world_tick,location_entity_id,"
                                         "project_type_content_id FROM projects").fetchone(),
                         (5, 15, "location", "type:work"))

    def test_headless_project_cannot_issue_before_actual_owner_or_typed_site(self):
        born = 2**53 + 1
        self.db.execute("INSERT INTO entities VALUES ('future',0,'{}',?)", (born,))
        self.db.execute("INSERT INTO locations VALUES ('future')")
        self.assertEqual(self.save("owner", "future", born, 0, start=born - 1), 0)
        self.assertEqual(self.save("owner", "future", born, 0, start=born), 1)
        self.db.execute("UPDATE entities SET created_world_tick=? WHERE id='owner'", (born + 1,))
        self.assertEqual(self.save("owner", "future", born + 1, 0, start=born), 0)
        self.assertEqual(self.save("owner", "other-owner", born + 1, 0, start=born + 1), 0)
        self.assertEqual(self.save("owner", "future", born + 1, 0, start=born + 1), 1)

    def test_typed_failure_cannot_leave_project_entity_revision_in_outer_work(self):
        self.assertIn("if (!BeginTransaction(OutError))", self.writer)
        self.assertIn("if (!RollbackTransaction(RollbackError))", self.writer)
        self.assertIn('ExistingKind != TEXT("project")', self.writer)
        self.assertIn('bExisting ? ExistingState : TEXT("{}")', self.writer)
        self.assertNotIn("bOwnTransaction", self.writer)
        self.db.execute("BEGIN")
        self.db.execute("UPDATE entities SET revision=1 WHERE id='owner'")
        self.db.execute("SAVEPOINT typed_project")
        self.db.execute("UPDATE entities SET revision=1 WHERE id='project'")
        self.assertEqual(self.save("owner", "missing", 3, 10), 0)
        self.db.execute("ROLLBACK TO typed_project")
        self.db.execute("RELEASE typed_project")
        self.db.commit()
        self.assertEqual(self.db.execute("SELECT id,revision FROM entities WHERE id IN ('owner','project') "
                                         "ORDER BY id").fetchall(), [("owner", 1), ("project", 0)])
        self.assertEqual(self.db.execute("SELECT location_entity_id,progress_bps FROM projects").fetchone(), ("location", 0))
