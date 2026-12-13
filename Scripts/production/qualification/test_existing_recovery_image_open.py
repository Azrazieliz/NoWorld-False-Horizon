"""Portable SQLite flags and recovery path creation custody."""
from pathlib import Path
import sqlite3
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ExistingRecoveryImageOpen(unittest.TestCase):
    def test_existing_sqlite_open_cannot_create_a_lost_world(self):
        with tempfile.TemporaryDirectory() as directory:
            image = Path(directory) / "missing.db"
            with self.assertRaises(sqlite3.OperationalError):
                sqlite3.connect(image.as_uri() + "?mode=rw", uri=True)
            self.assertFalse(image.exists())
            sqlite3.connect(image.as_uri() + "?mode=rwc", uri=True).close()
            self.assertTrue(image.is_file())

    def test_recovery_reopens_existing_images_without_sqlite_create(self):
        store = (SOURCE / "Persistence/OGSQLiteWorldStore.cpp").read_text()
        self.assertIn("return OpenInternal(AbsoluteDatabasePath, false, OutError);", store)
        self.assertIn("(bAllowCreate && !ReadOnly ? SQLITE_OPEN_CREATE : 0)", store)
        core = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        imported = core.split("::ImportCanonicalWorldBackup(", 1)[1].split("::ClearCanonicalWorld(", 1)[0]
        self.assertIn("WorldStore->OpenExisting(", imported)
        recovery = (SOURCE / "Persistence/OGRecoveryCatalogService.cpp").read_text()
        for owner in ("VerificationStore", "StagedStore", "ExistingStore"):
            self.assertIn(owner + ".OpenExisting(", recovery)
        self.assertIn("RestoreStore.Open(WorldPath", recovery)
        self.assertIn("TargetStore.Open(", recovery)
