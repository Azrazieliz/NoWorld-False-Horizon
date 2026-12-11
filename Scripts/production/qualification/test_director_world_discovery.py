"""Portable call-path guard for hiding authored World packages before release."""
from pathlib import Path
import unittest

PRIVATE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class DirectorWorldDiscoveryTests(unittest.TestCase):
    def test_map_entry_and_discovery_use_the_same_committed_evidence(self):
        manifest = (PRIVATE / "World/OGWorldRegionManifest.cpp").read_text()
        release = manifest.split("bool FOGWorldRegionManifest::HasCommittedFirstRelease(", 1)[1]
        release, visible = release.split("bool FOGWorldRegionManifest::IsPlayerVisible(", 1)
        self.assertLess(release.index("IsWriteTransactionActive"), release.index("TryReadContentUnlockState"))
        self.assertIn("!Release.bHasReleasedWorldTick", release)
        self.assertIn("Release.ReleasedWorldTick>WorldTick", release)
        self.assertLess(visible.index("AuthenticateExternalDeclaration"), visible.index("HasCommittedFirstRelease"))
        entry = (PRIVATE / "World/OGPackagedWorldSubsystem.cpp").read_text()
        self.assertLess(entry.index("HasCommittedFirstRelease"), entry.index("Host->Acquire("))

    def test_player_lists_and_stale_actions_filter_before_disclosing_or_acting(self):
        native = (PRIVATE / "UI/OGNativeRulerContentPackages.cpp").read_text()
        self.assertLess(native.index("IsPlayerVisible(Record"), native.index("VisibleContentPackages.Add"))
        self.assertLess(native.index("IsPlayerVisible(Current"), native.index("ActivateInstalledDefinitionPackage"))
        projection = (PRIVATE / "UI/OGUiViewModelService.Advanced.cpp").read_text().split("::BuildPackageStorage(", 1)[1]
        self.assertLess(projection.index("IsPlayerVisible(Package"), projection.index("View.PackageId"))
        legacy = (PRIVATE / "World/OGStartingRegionPresentation.cpp").read_text().split(
            "CachedPackageEntries[Index]", 1)[1]
        self.assertLess(legacy.index("IsPlayerVisible(Current"), legacy.index("ResolveInstalledPackageFile"))
        self.assertLess(legacy.index("IsPlayerVisible(Current"), legacy.index("MoveInstalledPackageStorage"))


if __name__ == "__main__":
    unittest.main()
