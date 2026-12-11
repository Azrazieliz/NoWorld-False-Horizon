"""Portable SQLite rollback evidence and source ordering checks for canonical import."""
from pathlib import Path
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class WorldImportBoundaryTests(unittest.TestCase):
    def test_committed_replacement_can_restore_old_logical_state(self):
        old, candidate, live = (sqlite3.connect(":memory:") for _ in range(3))
        for connection in (old, candidate, live):
            self.addCleanup(connection.close)
        for connection, value in ((old, "previous"), (candidate, "candidate")):
            connection.execute("CREATE TABLE state (identity TEXT)")
            connection.execute("INSERT INTO state VALUES (?)", (value,))
            connection.commit()
        old.backup(live)
        candidate.backup(live)
        self.assertEqual(live.execute("SELECT identity FROM state").fetchone(), ("candidate",))
        old.backup(live)
        self.assertEqual(live.execute("SELECT identity FROM state").fetchone(), ("previous",))
        self.assertEqual(live.execute("PRAGMA integrity_check").fetchone(), ("ok",))

    def test_staged_admission_rollback_and_opening_order(self):
        source = (SOURCE / "Persistence/OGRecoveryCatalogService.cpp").read_text(encoding="utf-8")
        import_world = source.split("::ImportWorldBackup(", 1)[1].split("::ClearWorld(", 1)[0]
        self.assertLess(import_world.index("StagedStore.RunApplicationValidation"), import_world.index("bRawWorldDisplaced = true"))
        self.assertLess(import_world.index("bReplacementMayHaveWritten = true"), import_world.index("TargetStore.RestoreFrom"))
        self.assertLess(import_world.index("RollbackStore.RestoreFrom"), import_world.index("*OutCanonicalWorldSafeToOpen = bRolledBack"))
        self.assertLess(import_world.index("RollbackStore.RunApplicationValidation"), import_world.index("*OutCanonicalWorldSafeToOpen = bRolledBack"))
        self.assertLess(import_world.index("ImportedEntry,"), import_world.index("bImportCommitted = true"))
        runtime = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text(encoding="utf-8")
        import_runtime = runtime.split("::ImportCanonicalWorldBackup(", 1)[1].split("::ClearCanonicalWorld(", 1)[0]
        self.assertLess(import_runtime.index("if (!bCanonicalWorldSafeToOpen)"), import_runtime.index("WorldStore->Open("))


if __name__ == "__main__":
    unittest.main()
