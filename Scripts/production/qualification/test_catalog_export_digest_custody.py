"""Portable call-path checks for catalog identity across asynchronous SAF export."""
from pathlib import Path
import unittest
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class CatalogExportDigestCustody(unittest.TestCase):
    def test_selected_catalog_digest_reaches_android_picker_and_stream(self):
        canvas = (ROOT / "Private/World/OGStartingRegionPresentation.cpp").read_text()
        self.assertIn("Entry->BackupPathOrUri, SuggestedName, Error, Entry->ContentHash", canvas)
        native = (ROOT / "Private/Runtime/OGAndroidBackupDocumentBridge.cpp").read_text()
        self.assertIn('"(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V"', native)
        self.assertIn("SuggestedFileName, ExpectedCatalogHash", native)
        apl = ET.parse(ROOT / "OfflineGame_APL.xml")
        java = apl.findtext("gameActivityClassAdditions/insert")
        self.assertIn("String suggestedName, String expectedCatalogHash)", java)
        self.assertIn('java.security.MessageDigest.getInstance("MD5")', java)
        self.assertIn("catalogDigest.update(buffer, 0, read)", java)
        self.assertLess(java.index("OGMatchesCatalogDigest(catalogDigest.digest(), expectedCatalogHash)"),
                        java.index("MessageDigest.isEqual(transferred, written.digest())"))
        self.assertIn("final byte[] transferred = expected.digest();", java)
        callback = apl.findtext("gameActivityOnActivityResultAdditions/insert")
        self.assertIn("OGCopyFileToUri(OGBackupExportSource, uri, OGBackupExportExpectedHash)", callback)
