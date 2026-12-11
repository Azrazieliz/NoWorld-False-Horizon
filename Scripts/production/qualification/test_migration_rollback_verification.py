"""Portable call-path checks of legacy migration rollback completion."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGWorldBootstrap.cpp"
)


class MigrationRollbackVerification(unittest.TestCase):
    def test_completed_rollback_checks_prior_schema_and_checkpoint(self):
        src = SOURCE.read_text()
        rollback = src.split("bool RestoreAuthoritativeDatabase(", 1)[1]
        rollback = rollback.split("bool FOGWorldBootstrap::PrepareWorld(", 1)[0]
        self.assertIn("RestoredSchemaVersion != ExpectedSchemaVersion", rollback)
        self.assertLess(rollback.index("CopyDatabaseWithoutMigrating"), rollback.index("ReadSchemaVersionWithoutMutation"))
        self.assertLess(rollback.index("ReadSchemaVersionWithoutMutation"), rollback.index("CheckpointSourceWithoutMigration"))
        self.assertNotIn("RunApplicationValidation", rollback)

    def test_diagnostics_use_proven_rollback_result(self):
        src = SOURCE.read_text()
        self.assertEqual(src.count("const bool bRestored = RestoreAuthoritativeDatabase("), 2)
        self.assertEqual(src.count('? TEXT("completed")'), 2)
        self.assertNotIn("RestoreError.IsEmpty()", src)
