"""Interruption checks for the SQLite page-copy transaction used for migration promotion."""

from contextlib import closing
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGWorldBootstrap.cpp"
)

INTERRUPTED_PAGE_COPY = r"""
import os
import sqlite3
import sys

source = sqlite3.connect(sys.argv[1])
destination = sqlite3.connect(sys.argv[2])

def interrupt(status, remaining, total):
    if status == sqlite3.SQLITE_OK and 0 < remaining < total:
        os._exit(79)

source.backup(destination, pages=1, progress=interrupt, sleep=0)
os._exit(80)
"""


class MigrationPromotionTests(unittest.TestCase):
    def read_world(self, path):
        with closing(sqlite3.connect(path)) as db:
            self.assertEqual(db.execute("PRAGMA integrity_check").fetchone(), ("ok",))
            return db.execute("SELECT generation FROM history").fetchone()

    def test_interrupted_page_copy_preserves_previous_world_after_restart(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal), tempfile.TemporaryDirectory() as directory:
                canonical = Path(directory) / "canonical.db"
                working = Path(directory) / "working.db"
                for file, generation in ((canonical, "previous"), (working, "migrated")):
                    with closing(sqlite3.connect(file)) as db:
                        self.assertEqual(
                            db.execute(f"PRAGMA journal_mode={journal}").fetchone(), (journal.lower(),)
                        )
                        db.execute("CREATE TABLE history(generation TEXT, map BLOB)")
                        db.execute(
                            "INSERT INTO history VALUES (?, zeroblob(131072))", (generation,)
                        )
                        db.commit()

                process = subprocess.run(
                    [sys.executable, "-B", "-c", INTERRUPTED_PAGE_COPY, str(working), str(canonical)],
                    capture_output=True,
                    check=False,
                )
                self.assertEqual(process.returncode, 79, process.stderr.decode())
                self.assertEqual(self.read_world(canonical), ("previous",))

                with closing(sqlite3.connect(working)) as source, closing(sqlite3.connect(canonical)) as destination:
                    source.backup(destination)
                self.assertEqual(self.read_world(canonical), ("migrated",))

    def test_promotion_and_rollback_do_not_unlink_canonical_path(self):
        bootstrap = SOURCE.read_text(encoding="utf-8")
        self.assertNotIn("Files.Move(", bootstrap)
        self.assertNotIn("DeleteSqliteSidecars(AbsoluteDatabasePath);", bootstrap)
        self.assertNotIn("DeleteSqliteSidecars(DatabasePath);", bootstrap)
        self.assertIn("bReplaceExistingDestination ? 0 : SQLITE_OPEN_CREATE", bootstrap)
        self.assertIn("StepResult == SQLITE_DONE && FinishResult == SQLITE_OK", bootstrap)
        self.assertIn("CopyDatabaseWithoutMigrating(RecoveryPath, DatabasePath, true, OutError)", bootstrap)
        self.assertLess(
            bootstrap.index("if (!CheckpointSourceWithoutMigration("),
            bootstrap.index("CopyDatabaseWithoutMigrating(WorkingPath, AbsoluteDatabasePath, true, OutError)"),
        )


if __name__ == "__main__":
    unittest.main()
