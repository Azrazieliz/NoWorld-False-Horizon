"""Portable call-path fixture for deferred Android package exports."""
from pathlib import Path
import unittest
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class PackageArchiveSourcePin(unittest.TestCase):
    def test_android_verifies_private_snapshot_before_writing_destination(self):
        tree = ET.parse(ROOT / "OfflineGame_APL.xml")
        java = tree.findtext("gameActivityClassAdditions/insert")
        package = java.split("private boolean OGCopyPinnedPackageToUri", 1)[1]
        self.assertLess(package.index("sourceHash.equals(observed.toString())"), package.index("OGCopyFileToUri(staged.getPath()"))
        self.assertIn("finally", package.split("private boolean OGCopyUriToFile", 1)[0])
        callback = tree.findtext("gameActivityOnActivityResultAdditions/insert")
        self.assertIn("OGCopyPinnedPackageToUri(OGBackupExportSource, OGBackupExportExpectedHash.substring(7), uri)", callback)

    def test_both_player_archive_routes_pin_the_authenticated_digest(self):
        for file in ("UI/OGNativeRulerContentPackages.cpp", "World/OGStartingRegionPresentation.cpp"):
            with self.subTest(file=file):
                source = (ROOT / "Private" / file).read_text()
                self.assertIn("::LaunchExport(", source)
                self.assertIn("Current.ContentHash", source.split("::LaunchExport(")[-1][:300])


if __name__ == "__main__":
    unittest.main()
