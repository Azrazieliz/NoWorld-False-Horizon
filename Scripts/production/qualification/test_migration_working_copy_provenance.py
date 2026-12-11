"""Portable SQLite evidence for the preserved migration image and working copy."""
from contextlib import closing
from pathlib import Path
import shutil
import sqlite3
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGWorldBootstrap.cpp"
)


class MigrationWorkingCopyProvenance(unittest.TestCase):
    def test_raw_copy_can_omit_committed_archived_rows(self):
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            archived = folder / "archive.db"
            with closing(sqlite3.connect(archived)) as source:
                source.execute("PRAGMA journal_mode=WAL")
                source.execute("CREATE TABLE state(value INTEGER)")
                self.assertEqual(source.execute("PRAGMA wal_checkpoint(TRUNCATE)").fetchone()[0], 0)
                source.execute("INSERT INTO state VALUES(81)")
                source.commit()
                byte_copy = folder / "byte.db"
                shutil.copyfile(archived, byte_copy)
                with closing(sqlite3.connect(byte_copy)) as raw:
                    self.assertEqual(raw.execute("PRAGMA integrity_check").fetchone(), ("ok",))
                    self.assertEqual(raw.execute("SELECT value FROM state").fetchall(), [])
                with closing(sqlite3.connect(folder / "exact.db")) as exact:
                    source.backup(exact)
                    self.assertEqual(exact.execute("SELECT value FROM state").fetchall(), [(81,)])

    def test_migration_uses_a_standalone_exact_published_archive_and_sqlite_working_copy(self):
        bootstrap = SOURCE.read_text().split("::PrepareWorld(", 1)[1]
        self.assertIn("CheckpointSourceWithoutMigration(OutResult.RecoveryDatabasePath", bootstrap)
        self.assertIn("PreservedSchemaVersion != OutResult.SourceSchemaVersion", bootstrap)
        copy = bootstrap.index("CopyDatabaseWithoutMigrating(OutResult.RecoveryDatabasePath, WorkingPath, false, OutError)")
        self.assertLess(bootstrap.index('TEXT("recovery_preserved")'), copy)
        self.assertNotIn("Files.Copy(", bootstrap)
        self.assertLess(copy, bootstrap.index("WorkingStore.OpenExisting("))
