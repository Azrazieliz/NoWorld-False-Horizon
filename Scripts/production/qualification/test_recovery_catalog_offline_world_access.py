"""Portable call-path checks for recovery when the sole World is unusable."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/World/OGStartingRegionPresentation.cpp"
)


class RecoveryCatalogOfflineWorldAccess(unittest.TestCase):
    def test_recovery_projection_does_not_depend_on_ruler_or_world_store(self):
        src = SOURCE.read_text()
        projection = src.split("FOGBackupManagerViewModel BackupManager;", 1)[1]
        projection = projection.split("// Game-first surfaces", 1)[0]
        self.assertIn('if (RecordsDestination == TEXT("recovery"))', projection)
        self.assertLess(projection.index("FOGRecoveryCatalogService::LoadEntries("), projection.index("if (UGameInstance* GameInstance"))
        self.assertEqual(projection.count("FOGRecoveryCatalogService::LoadEntries("), 1)
        self.assertIn("BuildBackupManager(BackupCatalog)", projection)

    def test_recovery_load_error_is_visible_without_requiring_active_owner(self):
        src = SOURCE.read_text()
        self.assertIn('TEXT("Recovery catalog unavailable: %s")', src)
        self.assertIn("BackupCatalog, BackupCatalogError", src)
