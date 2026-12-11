"""Portable call-path checks for receipt-owned restore availability."""
from pathlib import Path
import unittest
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class PickedImportTransferReceipt(unittest.TestCase):
    def test_java_records_exact_path_only_after_staged_publication(self):
        tree = ET.parse(ROOT / "OfflineGame_APL.xml")
        java = tree.findtext("gameActivityClassAdditions/insert")
        self.assertIn("OGPublishedImportPath.equals(destinationPath)", java)
        callback = tree.findtext("gameActivityOnActivityResultAdditions/insert")
        self.assertLess(callback.index("if (OGCopyUriToFile("),
                        callback.index("OGPublishedImportPath = OGBackupImportDestination;"))

    def test_canvas_uses_same_completed_path_for_paint_and_restore(self):
        cpp = (ROOT / "Private/World/OGStartingRegionPresentation.cpp").read_text()
        self.assertIn("HasCompletedImport(ImportedBackupPath)", cpp)
        self.assertIn("!FOGAndroidBackupDocumentBridge::HasCompletedImport(Candidate)", cpp)
        picker = cpp.split('if (BoxName == FName(TEXT("OG.Recovery.PickImport")))', 1)[1]
        picker = picker.split('if (BoxName == FName(TEXT("OG.Recovery.RestorePickedImport")))', 1)[0]
        self.assertNotIn("PickedImportPath.Reset();", picker)
        self.assertLess(picker.index("LaunchImport("), picker.index("PendingPickedImportHash.Reset();"))
