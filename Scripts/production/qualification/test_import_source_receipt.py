"""Checks that the recovery receipt describes the verified, pre-migration backup file."""
from contextlib import closing
import hashlib
from pathlib import Path
import shutil
import sqlite3
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGRecoveryCatalogService.cpp"
)


def file_hash(path):
    return hashlib.md5(path.read_bytes()).hexdigest()


class ImportSourceReceiptTests(unittest.TestCase):
    def test_staged_original_and_migrated_image_are_distinct_proofs(self):
        with tempfile.TemporaryDirectory() as directory:
            original = Path(directory) / "original.db"
            staged = Path(directory) / "staged.db"
            with closing(sqlite3.connect(original)) as db:
                db.execute("CREATE TABLE state (identity TEXT)")
                db.execute("INSERT INTO state VALUES ('validated backup')")
                db.commit()

            requested = file_hash(original)
            shutil.copyfile(original, staged)
            staged_original = file_hash(staged)
            self.assertEqual(staged_original, requested)
            with closing(sqlite3.connect(staged)) as db:
                db.execute("PRAGMA user_version=1")
                db.commit()
            self.assertNotEqual(file_hash(staged), staged_original)
            self.assertEqual(file_hash(original), staged_original)

            with closing(sqlite3.connect(original)) as db:
                db.execute("UPDATE state SET identity='different source with the same path'")
                db.commit()
                self.assertEqual(db.execute("PRAGMA integrity_check").fetchone(), ("ok",))
            self.assertNotEqual(file_hash(original), staged_original)

    def test_published_receipt_uses_pinned_source_hash(self):
        source = SOURCE.read_text(encoding="utf-8")
        method = source.split("bool FOGRecoveryCatalogService::ImportWorldBackup(", 1)[1]
        method = method.split("bool FOGRecoveryCatalogService::ClearWorld(", 1)[0]
        self.assertLess(method.index("RequestedSourceHash"), method.index("*StagingDatabasePath,"))
        self.assertLess(method.index("StagedOriginalHash != RequestedSourceHash"), method.index("PrepareWorld("))
        self.assertIn("ImportedEntry.ContentHash = StagedOriginalHash;", method)
        self.assertLess(method.index("HashFile(SourceBackupPath) != StagedOriginalHash"), method.index("ImportedEntry,"))
        self.assertLess(method.index("ImportedEntry,"), method.index("bImportCommitted = true;"))


if __name__ == "__main__":
    unittest.main()
