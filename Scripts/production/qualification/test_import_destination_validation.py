"""Portable call-path checks of the canonical import commit gate."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGRecoveryCatalogService.cpp"
)


class ImportDestinationValidation(unittest.TestCase):
    def test_actual_destination_validates_before_checkpoint_receipt_and_commit(self):
        src = SOURCE.read_text().split("::ImportWorldBackup(", 1)[1]
        restore = src.index("TargetStore.RestoreFrom(")
        validation = src.index("TargetStore.RunApplicationValidation(")
        receipt = src.index("FOGBackupCatalogEntry ImportedEntry;", validation)
        self.assertLess(restore, validation)
        self.assertLess(validation, src.index("TargetStore.Checkpoint("))
        self.assertLess(validation, receipt)
        self.assertIn("TargetStore.GetSchemaVersion(OutError) != ImportedSchemaVersion", src[validation:receipt])
        self.assertIn("return false;", src[validation:receipt])
        self.assertNotIn("FOGWorldBootstrap::PrepareWorld(", src[restore:receipt])
        self.assertLess(receipt, src.index("Files.Delete(*ImportIntentPath("))
