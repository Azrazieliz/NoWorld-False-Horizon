"""Portable call-path checks of the canonical import rollback source."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGRecoveryCatalogService.cpp"
)


class ImportPriorRecoveryImageValidation(unittest.TestCase):
    def test_exact_fallback_validates_before_catalog_or_replacement_intent(self):
        source = SOURCE.read_text().split("::ImportWorldBackup(", 1)[1]
        normal = source.split("FOGSQLiteWorldStore ExistingStore;", 1)[1]
        copied = normal.index("ExistingStore.BackupTo(")
        validated = normal.index("FOGSnapshotService::ValidateRecoveryImage(OutPreservedWorldPath,")
        catalog = normal.index("AddOrUpdateEntry(")
        intent = normal.index("ArmIntent(")
        self.assertLess(copied, validated)
        self.assertLess(validated, catalog)
        self.assertLess(catalog, intent)
        self.assertIn("return false;", normal[validated:catalog])
        self.assertIn("PreservedSchemaVersion != ExistingSchemaVersion", normal)
        self.assertIn("PreservedEntry.SchemaVersion =\n            PreservedSchemaVersion;", normal)

    def test_unreadable_preservation_is_not_mislabeled_as_validated(self):
        source = SOURCE.read_text().split("::ImportWorldBackup(", 1)[1]
        raw = source.split("if (bPreserveUnreadableWorld &&", 1)[1].split("else if (Files.FileExists", 1)[0]
        self.assertIn('PreservedEntry.ValidationState = TEXT("preserved_unreadable")', raw)
        self.assertNotIn("ValidateRecoveryImage", raw)
