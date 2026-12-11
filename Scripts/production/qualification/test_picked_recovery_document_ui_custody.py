"""Portable call-path checks of actual Android picked backup admission."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/World/OGStartingRegionPresentation.cpp"
)


class PickedRecoveryDocumentUiCustody(unittest.TestCase):
    def test_android_restore_hitbox_reads_the_same_candidate_as_the_command(self):
        src = SOURCE.read_text()
        paint = src.split("const FString ImportedBackupPath", 1)[0].rsplit("else if (RecordsDestination", 1)[1]
        painted_path = src.split("const FString ImportedBackupPath", 1)[1]
        self.assertIn("#if PLATFORM_ANDROID", paint)
        self.assertTrue(painted_path.startswith(" = PickedImportPath;\n#else"))
        self.assertIn("!ImportedBackupPath.IsEmpty()", painted_path.split("TEXT(\"Backups: %d\")", 1)[0])
        dispatch = src.split('if (BoxName == FName(TEXT("OG.Recovery.RestorePickedImport")))', 1)[1]
        self.assertIn("const FString Candidate = PickedImportPath;", dispatch)
