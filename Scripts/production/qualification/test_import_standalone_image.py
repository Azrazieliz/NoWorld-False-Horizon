"""Portable SQLite evidence that copying a main file can omit committed World state."""
from pathlib import Path
import shutil
import sqlite3
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGRecoveryCatalogService.cpp"


class ImportStandaloneImageTests(unittest.TestCase):
    def test_database_without_wal_can_validate_but_lose_a_committed_row(self):
        with tempfile.TemporaryDirectory() as work:
            main = Path(work) / "backup.db"
            copy = Path(work) / "staging.db"
            with sqlite3.connect(main) as db:
                db.execute("PRAGMA journal_mode=WAL")
                db.execute("PRAGMA wal_autocheckpoint=0")
                db.execute("CREATE TABLE world_state(tick INTEGER)")
                self.assertEqual(db.execute("PRAGMA wal_checkpoint(TRUNCATE)").fetchone()[0], 0)
                self.assertEqual(Path(str(main) + "-wal").stat().st_size, 0)
                db.execute("INSERT INTO world_state VALUES (42)")
                db.commit()
                self.assertGreater(Path(str(main) + "-wal").stat().st_size, 0)
                shutil.copyfile(main, copy)
                with sqlite3.connect(copy) as staged:
                    self.assertEqual(staged.execute("PRAGMA integrity_check").fetchone(), ("ok",))
                    self.assertEqual(staged.execute("SELECT * FROM world_state").fetchall(), [])
                self.assertEqual(db.execute("SELECT * FROM world_state").fetchall(), [(42,)])
            db.close()

    def test_import_checks_source_sidecars_before_copy_replacement_and_publication(self):
        importer = SOURCE.read_text().split("const FString RequestedSourceHash", 1)
        self.assertIn('TEXT("-wal"), TEXT("-journal")', importer[0])
        copy, remainder = importer[1].split("const FString StagedOriginalHash", 1)
        self.assertIn("HasStandaloneImportSource()", importer[0])
        self.assertIn("HasStandaloneImportSource()", remainder.split("PrepareWorld(", 1)[0])
        validated = remainder.split("StagedStore.Close();")[-1]
        self.assertIn("HasStandaloneImportSource()", validated.split("ResolveInterruptedWorldImport(", 1)[0])
        self.assertIn("HasStandaloneImportSource()", remainder.split("FinalApplicationReport", 1)[1])
        self.assertIn("Files.FileSize(*Sidecar) != 0", importer[0])
