"""Portable wiring checks of Android manual backup transfer verification."""
from pathlib import Path
import unittest
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[3]
APL = ROOT / "Source/OfflineGame/OfflineGame_APL.xml"


class ManualSafExportVerification(unittest.TestCase):
    def test_external_readback_must_match_streamed_bytes(self):
        tree = ET.parse(APL)
        java = tree.findtext("gameActivityClassAdditions/insert")
        export = java.split("private boolean OGCopyFileToUri", 1)[1]
        export = export.split("private boolean OGCopyUriToFile", 1)[0]
        self.assertIn("getContentResolver().openOutputStream(destination, \"w\")", export)
        self.assertIn("getContentResolver().openInputStream(destination)", export)
        self.assertLess(export.index("output.flush()"), export.index("openInputStream(destination)"))
        self.assertIn("expected.update(buffer, 0, read)", export)
        self.assertIn("written.update(buffer, 0, read)", export)
        self.assertIn("MessageDigest.isEqual(transferred, written.digest())", export)
        callback = tree.findtext("gameActivityOnActivityResultAdditions/insert")
        self.assertLess(callback.index("OGCopyFileToUri(OGBackupExportSource, uri, OGBackupExportExpectedHash)"), callback.index('OGBackupTransferState = "exported"'))
