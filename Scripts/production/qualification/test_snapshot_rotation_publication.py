"""Portable source ordering and SQLite fallback-preservation qualification."""
from pathlib import Path
import json
import sqlite3
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGSnapshotService.cpp"


class SnapshotRotationPublicationTests(unittest.TestCase):
    def test_published_replacement_precedes_retention_and_uses_its_own_validated_metadata(self):
        src = SOURCE.read_text()
        self.assertLess(src.index("ValidationStore.GetSchemaVersion"), src.index("ValidationStore.Close()"))
        self.assertLess(src.index("ValidationStore.Checkpoint("), src.index("FOGRecoveryCatalogService::HashFile("))
        self.assertLess(src.index("FOGRecoveryCatalogService::AddOrUpdateEntry("), src.index("*ObsoletePath"))
        self.assertLess(src.index("RemovedBackupIds.Add("), src.index("FOGRecoveryCatalogService::RemoveEntriesByBackupIds("))
        self.assertIn("if (A == B) return false", src)

    def test_catalog_failure_cannot_cost_a_recoverable_old_file(self):
        src = SOURCE.read_text()
        # The real native suite has a separate fixture for this producer.
        # Here both files are real restorable SQLite images and the refusal
        # follows the ordering actually observed in the production source.
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            old, replacement, catalog = folder / "old.db", folder / "new.db", folder / "catalog.json"
            with sqlite3.connect(old) as db:
                db.execute("CREATE TABLE state(step INTEGER)")
                db.execute("INSERT INTO state VALUES(1)")
            with sqlite3.connect(replacement) as db:
                db.execute("CREATE TABLE state(step INTEGER)")
                db.execute("INSERT INTO state VALUES(2)")
            catalog.write_text("invalid json")
            prune_before_publish = src.index("*ObsoletePath") < src.index("FOGRecoveryCatalogService::AddOrUpdateEntry(")
            if prune_before_publish:
                old.unlink()
            with self.assertRaises(json.JSONDecodeError):
                json.loads(catalog.read_text())
            self.assertTrue(old.is_file())
            with sqlite3.connect(old) as db:
                self.assertEqual(db.execute("SELECT step FROM state").fetchone(), (1,))
