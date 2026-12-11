"""Execute the actual canonical context-selection SQL on a minimal SQLite fixture."""
import ast
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.PackagesReports.cpp"


class ManifestationContextSelectionTests(unittest.TestCase):
    def setUp(self):
        source = SOURCE.read_text().split("::UpsertManifestationContextSelection(", 1)[1]
        source = source.split("::TryReadManifestationContextSelection(", 1)[0]
        block = source.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        self.sql = "".join(ast.literal_eval(s) for s in re.findall(r'"[^"\n]*"', block))
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.executescript("""
            CREATE TABLE character_manifestations(
                manifestation_entity_id TEXT PRIMARY KEY, owning_ruler_entity_id TEXT NOT NULL);
            INSERT INTO character_manifestations VALUES ('alpha','owner'),('beta','owner'),('foreign','other');
            CREATE TABLE manifestation_context_selection(
                owner_entity_id TEXT, context_content_id TEXT, manifestation_entity_id TEXT, updated_world_tick INTEGER,
                state_json TEXT, PRIMARY KEY(owner_entity_id, context_content_id));
        """)

    def put(self, manifestation, tick):
        return self.db.execute(self.sql, ("owner", "context", manifestation, tick, "{}")).rowcount

    def current(self):
        return self.db.execute("SELECT manifestation_entity_id, updated_world_tick FROM manifestation_context_selection").fetchone()

    def test_foreign_manifestation_cannot_create_or_replace(self):
        self.assertEqual(self.put("foreign", 8), 0)
        self.assertIsNone(self.current())
        self.assertEqual(self.put("alpha", 8), 1)
        self.assertEqual(self.put("foreign", 9), 0)
        self.assertEqual(self.current(), ("alpha", 8))

    def test_stale_rejected_but_same_tick_explicit_selection_can_replace(self):
        self.assertEqual(self.put("alpha", 14), 1)
        self.assertEqual(self.put("beta", 13), 0)
        self.assertEqual(self.current(), ("alpha", 14))
        self.assertEqual(self.put("beta", 14), 1)
        self.assertEqual(self.current(), ("beta", 14))
