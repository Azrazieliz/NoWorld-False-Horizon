"""Regression evidence for SQLite backup/checkpoint outcome semantics."""
from pathlib import Path
import sqlite3
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.cpp"
)


class WorldBackupBoundaryTests(unittest.TestCase):
    def test_existing_recovery_copy_survives_busy_source(self):
        class BackupBlocked(Exception):
            pass

        source = sqlite3.connect(":memory:")
        previous = sqlite3.connect(":memory:")
        self.addCleanup(source.close)
        self.addCleanup(previous.close)
        source.execute("CREATE TABLE state (id INTEGER)")
        previous.execute("CREATE TABLE state (id INTEGER)")
        previous.execute("INSERT INTO state VALUES (1)")
        previous.commit()
        source.execute("BEGIN IMMEDIATE")
        source.execute("INSERT INTO state VALUES (2)")

        def progress(status, *_):
            self.assertEqual(status, sqlite3.SQLITE_BUSY)
            raise BackupBlocked

        with self.assertRaises(BackupBlocked):
            source.backup(previous, progress=progress)
        self.assertEqual(previous.execute("SELECT id FROM state").fetchall(), [(1,)])

        method = SOURCE.read_text(encoding="utf-8").split("::BackupTo(", 1)[1]
        method = method.split("::RestoreFrom(", 1)[0]
        self.assertIn("sqlite3_get_autocommit(Database)", method)
        self.assertIn("FPaths::IsSamePath(AbsoluteBackupPath, DatabasePath + Suffix)", method)
        self.assertIn("StepResult == SQLITE_DONE", method)
        self.assertNotIn(".Delete(", method)

    def test_migration_promotion_waits_for_confirmed_source_checkpoint(self):
        bootstrap = SOURCE.with_name("OGWorldBootstrap.cpp").read_text(encoding="utf-8")
        helper = bootstrap.split("bool CheckpointSourceWithoutMigration(", 1)[1]
        helper = helper.split("void DeleteSqliteSidecars(", 1)[0]
        self.assertLess(helper.index("PRAGMA main.journal_mode;"), helper.index("sqlite3_wal_checkpoint_v2"))
        self.assertIn("return CheckpointResult == SQLITE_OK", helper)
        promotion = bootstrap.rsplit("if (!CheckpointSourceWithoutMigration(", 1)[1]
        self.assertLess(
            promotion.index("return false;"),
            promotion.index("CopyDatabaseWithoutMigrating(WorkingPath, AbsoluteDatabasePath, true, OutError)"),
        )

        # Separate fresh migration handle, with no writes to the source before
        # checkpoint. An older reader leaves committed state in the WAL.
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "legacy.db"
            writer = sqlite3.connect(path, timeout=0)
            reader = sqlite3.connect(path, timeout=0)
            checkpointer = sqlite3.connect(path, timeout=0)
            try:
                writer.execute("PRAGMA journal_mode=WAL")
                writer.execute("CREATE TABLE state (id INTEGER)")
                self.assertEqual(writer.execute("PRAGMA wal_checkpoint(TRUNCATE)").fetchone()[0], 0)
                reader.execute("BEGIN")
                reader.execute("SELECT id FROM state").fetchall()
                writer.execute("INSERT INTO state VALUES (1)")
                writer.commit()

                self.assertEqual(checkpointer.execute("PRAGMA main.journal_mode;").fetchone(), ("wal",))
                self.assertEqual(checkpointer.execute("PRAGMA wal_checkpoint(TRUNCATE)").fetchone()[0], 1)
                self.assertGreater(path.with_name("legacy.db-wal").stat().st_size, 0)
                reader.rollback()
                self.assertEqual(checkpointer.execute("PRAGMA wal_checkpoint(TRUNCATE)").fetchone()[0], 0)
                self.assertEqual(checkpointer.execute("SELECT id FROM state").fetchall(), [(1,)])
            finally:
                checkpointer.close()
                reader.close()
                writer.close()

    def test_checkpoint_pragma_busy_row_requires_failure(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "canonical.db"
            writer = sqlite3.connect(path, timeout=0)
            reader = sqlite3.connect(path, timeout=0)
            try:
                writer.execute("PRAGMA journal_mode=WAL")
                writer.execute("CREATE TABLE state (id INTEGER)")
                self.assertEqual(
                    writer.execute("PRAGMA wal_checkpoint(TRUNCATE)").fetchone()[0], 0
                )
                reader.execute("BEGIN")
                reader.execute("SELECT id FROM state").fetchall()
                writer.execute("INSERT INTO state VALUES (1)")
                writer.commit()
                self.assertEqual(
                    writer.execute("PRAGMA wal_checkpoint(TRUNCATE)").fetchone()[0], 1
                )
                reader.rollback()
                self.assertEqual(
                    writer.execute("PRAGMA wal_checkpoint(TRUNCATE)").fetchone()[0], 0
                )
            finally:
                reader.close()
                writer.close()

        method = SOURCE.read_text(encoding="utf-8").split("::Checkpoint(", 1)[1]
        method = method.split("::LastError(", 1)[0]
        self.assertIn("sqlite3_wal_checkpoint_v2", method)
        self.assertIn("SQLITE_CHECKPOINT_TRUNCATE", method)
        self.assertIn("Result != SQLITE_OK", method)


if __name__ == "__main__":
    unittest.main()
