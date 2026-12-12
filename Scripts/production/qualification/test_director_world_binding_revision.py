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
        self.assertLess(guard.index("HasNativeReceipt(Root,Previous)"), guard.index("Parse(Previous.ManifestJson"))
        self.assertNotIn("Resolve(Previous", guard)
        receipt = text.split("bool HasNativeReceipt(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("ReadReceipt(Root,Package,Receipt,Raw,Error)", receipt)
        self.assertNotIn("ParseCookedRegistry", receipt)
        same_version = install.split("if (Found && Previous.Version==Expected.Version", 1)[1]
        self.assertLess(same_version.index("HasNativeReceipt(Root,Previous)"),
                        same_version.index("ReadRetainedRevisionCandidates"))
        self.assertIn("PriorFirstRelease.IsValid() && PriorFirstRelease!=FirstRelease", guard)
        self.assertIn("for (const auto& Region:CandidateRegions) CandidateLocations.Add(Region.LocationId)", guard)
        self.assertIn("for (const auto& Prior:PriorRegions)", guard)
        self.assertIn("!CandidateLocations.Contains(Prior.LocationId)", guard)
        self.assertIn("explicit state migration required", guard)
        for path,manifest,boundary in (
            (rollback,"Package.ManifestJson","ReadRetainedRevisionCandidates"),
            (install,"Expected.ManifestJson","HashFileSha256(SourcePak"),
        ):
            self.assertIn(f"Parse({manifest},Regions,Error,&FirstRelease)", path)
            self.assertLess(path.index("CheckForwardReleaseBinding("), path.index(boundary))
            self.assertRegex(path, r"CheckForwardReleaseBinding\(Previous,(?:Package|Expected)\.Version,FirstRelease,Regions,Error\)")



if __name__ == "__main__":
    unittest.main()
