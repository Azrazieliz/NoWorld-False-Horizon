"""Portable call-path evidence for live World level package authority."""
from pathlib import Path
import unittest

WORLD = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class PackagedWorldLiveMountReadiness(unittest.TestCase):
    def test_stream_presence_is_not_the_verified_native_map_lease(self):
        packaged = (WORLD / "OGPackagedWorldSubsystem.cpp").read_text()
        admit = packaged.split("::HasAdmittedRegion(", 1)[1].split("::IsRegionReady(", 1)[0]
        self.assertIn("Host->ValidateAssetAccess(Lease,LevelPath,Error)", admit)
        tracker = packaged.split("::TracksStreamedLevel(", 1)[1].split("::OwnsReadyActor(", 1)[0]
        self.assertIn("StreamingLevel->GetLoadedLevel()==Level", tracker)

    def test_stale_managed_level_cannot_reenter_using_an_actor_fallback(self):
        entries = (WORLD / "OGWorldEntryReadiness.cpp").read_text()
        for function in ("HasAdmittedSource", "HasReadySource"):
            with self.subTest(function=function):
                body = entries.split(f"::{function}(", 1)[1].split("\nbool ", 1)[0]
                self.assertIn("!IsManagedWorldActor(Packages,*It)", body)
        environment = entries.split("::FindEnvironmentProvider(", 1)[1].split("\nAActor*", 1)[0]
        packaged = (WORLD / "OGPackagedWorldSubsystem.cpp").read_text()
        visible = packaged.split("::IsRegionStreamVisible(", 1)[1].split("::IsRegionReady(", 1)[0]
        self.assertIn("HasAdmittedRegion(World) && StreamingLevel->IsLevelLoaded() && StreamingLevel->IsLevelVisible()", visible)
        self.assertIn("bManagedReady=Packages && Packages->IsRegionStreamVisible(World)", environment)
        self.assertIn("IsManagedWorldActor(Packages,*It) && !bManagedReady", environment)


if __name__ == "__main__":
    unittest.main()
