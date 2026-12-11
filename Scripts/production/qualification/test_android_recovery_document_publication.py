"""Portable wiring checks of the Android SAF import publication boundary."""
from pathlib import Path
import unittest
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[3]
APL = ROOT / "Source/OfflineGame/OfflineGame_APL.xml"


class AndroidRecoveryDocumentPublication(unittest.TestCase):
    def test_import_publishes_only_complete_closed_sibling_file(self):
        tree = ET.parse(APL)
        java = tree.findtext("gameActivityClassAdditions/insert")
        parser = java.split("private boolean OGCopyUriToFile", 1)[1]
        self.assertIn("File.createTempFile", parser)
        self.assertIn("new FileOutputStream(staged)", parser)
        self.assertNotIn("new FileOutputStream(destination", parser)
        self.assertIn("while ((read = input.read(buffer)) != -1)", parser)
        self.assertIn("try (FileOutputStream", parser)
        self.assertLess(parser.index("output.getFD().sync()"), parser.index("android.system.Os.rename("))
        self.assertLess(parser.index("android.system.Os.rename("), parser.index("return true;"))
        self.assertIn("finally", parser)
        self.assertIn("staged.delete()", parser)

    def test_success_signal_follows_file_publication_return(self):
        result = ET.parse(APL).findtext("gameActivityOnActivityResultAdditions/insert")
        self.assertLess(result.index("if (OGCopyUriToFile("), result.index('OGBackupTransferState = "imported";'))
