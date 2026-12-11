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
        guard = text.split("FOGLocallyInstalledPackageProvider::CheckForwardReleaseBinding(", 1)[1].split(
            "FOGLocallyInstalledPackageProvider::RestoreVerifiedRevision(", 1)[0]
        self.assertIn("CandidateVersion<=Previous.Version", guard)
        self.assertLess(guard.index("Resolve(Previous,Prior,PriorError)"), guard.index("Parse(Previous.ManifestJson"))
        self.assertIn("PriorFirstRelease.IsValid() && PriorFirstRelease!=FirstRelease", guard)
        for path,manifest,boundary in (
            (rollback,"Package.ManifestJson","ReadRetainedRevisionCandidates"),
            (install,"Expected.ManifestJson","HashFileSha256(SourcePak"),
        ):
            self.assertIn(f"Parse({manifest},Regions,Error,&FirstRelease)", path)
            self.assertLess(path.index("CheckForwardReleaseBinding("), path.index(boundary))



if __name__ == "__main__":
    unittest.main()
