"""Portable call-path checks of the canonical SQLite replacement writer."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.cpp"
)


class WorldSqliteRestoreWriterCustody(unittest.TestCase):
    def test_replace_checks_authority_and_actual_autocommit_before_backup(self):
        src = SOURCE.read_text()
        restore = src.split("::RestoreFrom(", 1)[1].split("::RunIntegrityCheck(", 1)[0]
        self.assertIn("bTransactionActive || !sqlite3_get_autocommit(Database)", restore)
        self.assertLess(restore.index("!OwnsOpenedWorldFile(OutError)"), restore.index("sqlite3_backup_init("))
        self.assertLess(restore.index("FPaths::IsSamePath"), restore.index("sqlite3_backup_init("))

    def test_online_replace_requires_completed_copy_before_migration_or_checkpoint(self):
        src = SOURCE.read_text()
        restore = src.split("::RestoreFrom(", 1)[1].split("::RunIntegrityCheck(", 1)[0]
        self.assertIn("StepResult != SQLITE_DONE || FinishResult != SQLITE_OK", restore)
        self.assertNotIn("StepResult == SQLITE_OK", restore)
        self.assertLess(restore.index("StepResult != SQLITE_DONE"), restore.index("EnsureMigrationTable("))
        self.assertLess(restore.index("StepResult != SQLITE_DONE"), restore.index("return Checkpoint("))
