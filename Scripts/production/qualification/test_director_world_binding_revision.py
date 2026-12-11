"""Portable call-path check for the already-authored forward update binding."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
PROVIDER = ROOT / "Source/OfflineGame/Private/Runtime/OGLocallyInstalledPackageProvider.cpp"


class DirectorWorldBindingRevisionTests(unittest.TestCase):
    def test_native_forward_install_preserves_receipt_authenticated_binding_only(self):
        text = PROVIDER.read_text(encoding="utf-8")
        rollback, install = text.split("FOGLocallyInstalledPackageProvider::RestoreVerifiedRevision(", 1)[1].split(
            "FOGLocallyInstalledPackageProvider::InstallVerifiedPak(", 1)
        self.assertNotIn("PriorFirstRelease", rollback)
        self.assertIn("Parse(Expected.ManifestJson,Regions,Error,&FirstRelease)", install)
        guard = install.split("if (Found && Expected.Version>Previous.Version)", 1)[1]
        self.assertLess(guard.index("Resolve(Previous,Prior,PriorError)"), guard.index("Parse(Previous.ManifestJson"))
        self.assertIn("PriorFirstRelease.IsValid() && PriorFirstRelease!=FirstRelease", guard)
        self.assertLess(install.index("PriorFirstRelease!=FirstRelease"), install.index("HashFileSha256(SourcePak"))


if __name__ == "__main__":
    unittest.main()
