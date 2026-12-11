"""Portable import catalog provenance: the version describes original backup bytes."""
from pathlib import Path
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence"


class ImportSourceSchemaReceiptTests(unittest.TestCase):
    def test_import_catalog_uses_original_bootstrap_probe_not_migrated_store(self):
        importer = (SOURCE / "OGRecoveryCatalogService.cpp").read_text()
        entry = importer.split("FOGBackupCatalogEntry ImportedEntry;", 1)[1]
        entry = entry.split("AddOrUpdateEntry(", 1)[0]
        self.assertIn("ImportBootstrap.SourceSchemaVersion", entry)
        self.assertNotIn("ImportedSchemaVersion", entry)
        self.assertIn("SourceBackupPath", entry)
        self.assertIn("StagedOriginalHash", entry)
        self.assertIn("ImportedSchemaVersion != ImportBootstrap.TargetSchemaVersion", importer)
        bootstrap = (SOURCE / "OGWorldBootstrap.cpp").read_text()
        self.assertIn("OutResult.SourceSchemaVersion", bootstrap.split("ReadSchemaVersionWithoutMutation(", 2)[2])

    def test_migration_of_backup_copy_does_not_change_source_ledger(self):
        with sqlite3.connect(":memory:") as source, sqlite3.connect(":memory:") as working:
            source.executescript(
                "CREATE TABLE schema_migrations(version INTEGER PRIMARY KEY); "
                "INSERT INTO schema_migrations VALUES(1),(2);"
            )
            source.backup(working)
            working.execute("INSERT INTO schema_migrations VALUES(3)")
            query = "SELECT MAX(version) FROM schema_migrations"
            self.assertEqual(source.execute(query).fetchone(), (2,))
            self.assertEqual(working.execute(query).fetchone(), (3,))
