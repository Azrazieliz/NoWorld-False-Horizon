"""Portable SQLite interruption evidence and source ordering checks for canonical import."""
from contextlib import closing
import hashlib
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"

INTERRUPTED_IMPORT = """
from contextlib import closing
import os
import sqlite3
import sys
with closing(sqlite3.connect(sys.argv[1])) as src, closing(sqlite3.connect(sys.argv[2])) as live:
    src.backup(live)
os._exit(79)
"""


class WorldImportBoundaryTests(unittest.TestCase):
    def test_interruption_after_sqlite_commit_can_retry_restoring_original(self):
        with tempfile.TemporaryDirectory() as directory:
            archive = Path(directory) / "pre_import_previous.db"
            candidate = Path(directory) / "candidate.db"
            live = Path(directory) / "canonical.db"
            marker = live.with_suffix(".db.import-pending")

            for db_path, name in ((archive, "previous"), (candidate, "candidate"), (live, "previous")):
                with closing(sqlite3.connect(db_path)) as db:
                    db.execute("CREATE TABLE state (identity TEXT)")
                    db.execute("INSERT INTO state VALUES (?)", (name,))
                    db.commit()

            original_hash = hashlib.md5(archive.read_bytes()).hexdigest()
            marker.write_text(json.dumps({
                "mode": "sqlite", "archive": archive.name, "hashes": {"": original_hash},
            }), encoding="utf-8")
            exit_code = subprocess.run(
                [sys.executable, "-B", "-c", INTERRUPTED_IMPORT, str(candidate), str(live)],
                capture_output=True, check=False,
            )
            self.assertEqual(exit_code.returncode, 79, exit_code.stderr.decode())
            self.assertTrue(marker.exists())
            with closing(sqlite3.connect(live)) as db:
                self.assertEqual(db.execute("SELECT identity FROM state").fetchone(), ("candidate",))

            # A second crash before deleting the intent leaves the same prior
            # archive safe to replay; neither attempt depends on the candidate.
            for _ in range(2):
                payload = json.loads(marker.read_text(encoding="utf-8"))
                self.assertEqual(payload["hashes"][""], hashlib.md5(archive.read_bytes()).hexdigest())
                with closing(sqlite3.connect(archive)) as old, closing(sqlite3.connect(live)) as db:
                    old.backup(db)
                    self.assertEqual(db.execute("PRAGMA integrity_check").fetchone(), ("ok",))
                    self.assertEqual(db.execute("SELECT identity FROM state").fetchone(), ("previous",))
            marker.unlink()
            self.assertEqual(original_hash, hashlib.md5(archive.read_bytes()).hexdigest())

    def test_clear_cannot_bypass_pending_recovery(self):
        source = (SOURCE / "Persistence/OGRecoveryCatalogService.cpp").read_text(encoding="utf-8")
        clear = source.split("::ClearWorld(", 1)[1]
        self.assertLess(clear.index("HasInterruptedWorldImport"), clear.index("Files.Delete("))
        runtime = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text(encoding="utf-8")
        clear_runtime = runtime.split("::ClearCanonicalWorld(", 1)[1]
        self.assertLess(clear_runtime.index("HasInterruptedWorldImport"), clear_runtime.index("FlushCanonicalClockBoundary"))
        self.assertLess(clear_runtime.rindex("HasInterruptedWorldImport", 0, clear_runtime.index("ReopenError")), clear_runtime.index("WorldStore->Open"))

    def test_staged_admission_restart_recovery_and_publication_order(self):
        source = (SOURCE / "Persistence/OGRecoveryCatalogService.cpp").read_text(encoding="utf-8")
        marker = source.split("bool WriteImportIntent(", 1)[1].split(
            "::ResolveInterruptedWorldImport(", 1
        )[0]
        self.assertLess(marker.index("File->Flush(true)"), marker.index("Files.Move(*Path"))
        recover = source.split("::ResolveInterruptedWorldImport(", 1)[1].split("::ImportWorldBackup(", 1)[0]
        self.assertLess(recover.index("HashFile(File) != Expected"), recover.index("RestoreStore.RestoreFrom"))
        self.assertLess(recover.index("RestoreStore.RunApplicationValidation"), recover.index("Files.Delete(*Path"))
        self.assertLess(recover.index("if (bExplicitImportRetry) return true"), recover.index("Files.Delete(*Path"))

        import_world = source.split("bool FOGRecoveryCatalogService::ImportWorldBackup(", 1)[1].split("::ClearWorld(", 1)[0]
        self.assertLess(import_world.index("StagedStore.RunApplicationValidation"), import_world.index("ArmIntent(TEXT(\"raw\")"))
        self.assertLess(import_world.index("ArmIntent(TEXT(\"raw\")"), import_world.index('Files.Delete(*(WorldDatabasePath + Suffix)'))
        self.assertLess(import_world.index("ArmIntent(bHadWorld"), import_world.index("TargetStore.RestoreFrom"))
        self.assertLess(import_world.index("ImportedEntry,"), import_world.index("Files.Delete(*ImportIntentPath"))
        self.assertLess(import_world.index("Files.Delete(*ImportIntentPath"), import_world.index("bImportCommitted = true"))

        runtime = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text(encoding="utf-8")
        initialize = runtime.split("::Initialize(", 1)[1]
        self.assertLess(initialize.index("ResolveInterruptedWorldImport"), initialize.index("FOGWorldBootstrap::PrepareWorld"))
        import_runtime = runtime.split("::ImportCanonicalWorldBackup(", 1)[1].split("::ClearCanonicalWorld(", 1)[0]
        self.assertLess(import_runtime.index("if (!bCanonicalWorldSafeToOpen)"), import_runtime.index("WorldStore->OpenExisting("))


if __name__ == "__main__":
    unittest.main()
