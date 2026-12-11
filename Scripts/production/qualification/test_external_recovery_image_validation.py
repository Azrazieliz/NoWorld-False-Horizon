"""Portable SQLite evidence and source checks for the external backup gate."""
from pathlib import Path
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ExternalRecoveryImageValidation(unittest.TestCase):
    def test_external_queue_requires_shared_snapshot_application_validation(self):
        core = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        queue = core.split("::QueueAutomaticExternalBackup()", 1)[1]
        queue = queue.split("::CheckpointForLifecycleBoundary(", 1)[0]
        self.assertRegex(queue, r"WorldStore->BackupTo\(Snapshot, Error\).*\|\|\s*"
                                r"!FOGSnapshotService::ValidateRecoveryImage\(Snapshot,")
        self.assertLess(queue.index("ValidateRecoveryImage"), queue.index("QueueAutomaticBackup(Snapshot"))
        snapshot = (SOURCE / "Persistence/OGSnapshotService.cpp").read_text()
        verify = snapshot.split("::ValidateRecoveryImage(", 1)[1].split("::CreateRotatingSnapshot(", 1)[0]
        self.assertIn("ValidationStore.RunApplicationValidation(", verify)
        self.assertIn("ValidationStore.Checkpoint(", verify)
        self.assertIn("ValidateRecoveryImage(OutSnapshotPath,", snapshot)

    def test_sqlite_can_copy_an_application_invalid_image_without_error(self):
        with sqlite3.connect(":memory:") as source, sqlite3.connect(":memory:") as image:
            source.executescript("CREATE TABLE parent(id INTEGER PRIMARY KEY); "
                                 "CREATE TABLE child(parent_id INTEGER REFERENCES parent(id)); "
                                 "INSERT INTO child VALUES(42);")
            source.backup(image)
            self.assertEqual(image.execute("PRAGMA integrity_check").fetchone(), ("ok",))
            self.assertEqual(image.execute("PRAGMA foreign_key_check").fetchone(), ("child", 1, "parent", 0))
