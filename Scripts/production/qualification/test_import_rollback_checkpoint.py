"""Portable SQLite evidence and call order for a durable rollback image."""
from pathlib import Path
import sqlite3
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGRecoveryCatalogService.cpp"
)


class ImportRollbackCheckpoint(unittest.TestCase):
    def test_existing_marker_survives_unconfirmed_rollback_checkpoint(self):
        src = SOURCE.read_text().split("::ResolveInterruptedWorldImport(", 1)[1]
        src = src.split("::ImportWorldBackup(", 1)[0]
        restore = src.index("RestoreStore.RestoreFrom(")
        validation = src.index("RestoreStore.RunApplicationValidation(")
        checkpoint = src.index("RestoreStore.Checkpoint(OutError)")
        retire = src.index("Files.Delete(*Path")
        self.assertLess(restore, validation)
        self.assertLess(validation, checkpoint)
        self.assertLess(checkpoint, retire)
        self.assertIn("return false;", src[checkpoint:src.index("RestoreStore.Close()")])

    def test_online_rollback_copy_can_be_readable_while_truncate_is_busy(self):
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            canonical = sqlite3.connect(folder / "world.db", timeout=0)
            reader = sqlite3.connect(folder / "world.db", timeout=0)
            archived = sqlite3.connect(folder / "archive.db", timeout=0)
            try:
                canonical.execute("PRAGMA journal_mode=WAL")
                canonical.execute("CREATE TABLE state(value INTEGER)")
                canonical.execute("INSERT INTO state VALUES(2)")
                canonical.commit()
                self.assertEqual(canonical.execute("PRAGMA wal_checkpoint(TRUNCATE)").fetchone()[0], 0)
                reader.execute("BEGIN")
                self.assertEqual(reader.execute("SELECT value FROM state").fetchone(), (2,))
                archived.execute("CREATE TABLE state(value INTEGER)")
                archived.execute("INSERT INTO state VALUES(1)")
                archived.commit()
                archived.backup(canonical)
                self.assertEqual(canonical.execute("SELECT value FROM state").fetchone(), (1,))
                self.assertEqual(canonical.execute("PRAGMA integrity_check").fetchone(), ("ok",))
                self.assertEqual(canonical.execute("PRAGMA wal_checkpoint(TRUNCATE)").fetchone()[0], 1)
                reader.rollback()
                self.assertEqual(canonical.execute("PRAGMA wal_checkpoint(TRUNCATE)").fetchone()[0], 0)
            finally:
                archived.close()
                reader.close()
                canonical.close()
