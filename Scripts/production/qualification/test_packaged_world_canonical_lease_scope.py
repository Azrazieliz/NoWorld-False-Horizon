"""Portable call-path evidence for canonical authorization of resident World levels."""
from pathlib import Path
import unittest

WORLD = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGPackagedWorldSubsystem.cpp"


class PackagedWorldCanonicalLeaseScope(unittest.TestCase):
    def test_resident_level_needs_current_committed_exact_package(self):
        src = WORLD.read_text()
        admission = src.split("::HasAdmittedRegion(", 1)[1].split("::IsRegionReady(", 1)[0]
        for marker in ("Store->IsWriteTransactionActive()", "TryReadContentPackageRecord(PackageId",
                       "Current.bActivated", "Current.Version!=PackageVersion",
                       "Current.ContentHash.Equals(PackageHash,ESearchCase::CaseSensitive)",
                       "Current.ManifestJson.Equals(PackageManifest,ESearchCase::CaseSensitive)",
                       "Current.InstallUri.Equals(PackageInstallUri,ESearchCase::CaseSensitive)",
                       "HasCommittedFirstRelease(*Store,DirectorFirstReleaseId", "Host->ValidateAssetAccess"):
            self.assertIn(marker, admission)

    def test_retained_director_association_is_scoped_to_the_current_native_level_lease(self):
        src = WORLD.read_text()
        release = src.split("::ReleaseRegion(", 1)[1].split("::PrepareForRuler(", 1)[0]
        self.assertIn("DirectorFirstReleaseId=FOGContentId()", release)
        prepare = src.split("::PrepareForRuler(", 1)[1]
        remember = prepare.index("DirectorFirstReleaseId=SelectedFirstRelease")
        self.assertLess(prepare.index("HasCommittedFirstRelease(*Store,SelectedFirstRelease"), remember)
        self.assertLess(prepare.index("Host->Acquire(Selected.PackageId,NewLease,Error,WorldTick)"), remember)


if __name__ == "__main__":
    unittest.main()
