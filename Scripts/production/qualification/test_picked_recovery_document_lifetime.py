"""Portable call-path checks for catalog-backed Android document lifetime."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class PickedRecoveryDocumentLifetime(unittest.TestCase):
    def test_new_picks_do_not_reuse_or_delete_a_prior_catalog_source_path(self):
        canvas = (SOURCE / "World/OGStartingRegionPresentation.cpp").read_text()
        picker = canvas.split('if (BoxName == FName(TEXT("OG.Recovery.PickImport")))', 1)[1]
        picker, restore = picker.split('if (BoxName == FName(TEXT("OG.Recovery.RestorePickedImport")))', 1)
        self.assertIn('FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".db")', picker)
        self.assertNotIn("IFileManager::Get().Delete(", picker)
        self.assertIn("PickedImportPath = Destination;", picker)
        self.assertNotIn("PickedImportPath.Reset();", picker)
        self.assertRegex(restore, r"#if PLATFORM_ANDROID\s+const FString Candidate = PickedImportPath;")
        self.assertIn("Candidate.IsEmpty() ||", restore)
