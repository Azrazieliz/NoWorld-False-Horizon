"""Portable checks of the Android staging and recovery export authority."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private"


class ManualRecoveryExportLifetime(unittest.TestCase):
    def test_android_stages_a_unique_image_separate_from_suggested_name(self):
        canvas = (SOURCE / "World/OGStartingRegionPresentation.cpp").read_text()
        action = canvas.split('TEXT("ExportStaging")', 1)[1]
        stage = action.split("const FString StagingPath", 1)[1].split(";", 1)[0]
        self.assertIn("FGuid::NewGuid()", stage)
        self.assertNotIn("SuggestedName", stage)
        self.assertRegex(action, r"LaunchExport\(\s*StagingPath,\s*SuggestedName,")

    def test_recovery_writer_refuses_to_replace_an_existing_image(self):
        recovery = (SOURCE / "Persistence/OGRecoveryCatalogService.cpp").read_text()
        export = recovery.split("::ExportWorldBackup(", 1)[1].split("FString ImportIntentPath", 1)[0]
        self.assertLess(export.index("FScopeLock ExportLock"), export.index("Files.FileExists(*ExistingPath)"))
        self.assertLess(export.index("Files.FileExists(*ExistingPath)"), export.index("Store.BackupTo("))
        self.assertLess(export.index("Files.DirectoryExists(*ExistingPath)"), export.index("Store.BackupTo("))
        self.assertLess(export.index("if (!AddOrUpdateEntry("), export.index("OutBackupId = BackupId;"))
