"""Portable call-path check for replacing an admitted canonical World region."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGPackagedWorldSubsystem.cpp"


class DirectorWorldReplacementTests(unittest.TestCase):
    def test_old_region_cannot_remain_admitted_when_a_new_location_is_denied(self):
        text = SOURCE.read_text()
        prepare = text.split("::PrepareForPresence(", 1)[1]
        retire = "StreamingWorld.Get()!=World || OwnerId!=Ruler || PresenceEntityId!=Entity || LocationId!=Presence.LocationId"
        self.assertIn(retire, prepare)
        self.assertLess(prepare.index(retire), prepare.index("HasCommittedFirstRelease"))
        self.assertIn("!ReleaseRegion(Error)) return false;", prepare[prepare.index(retire):prepare.index("ListContentPackageRecords")])
        release = text.split("::ReleaseRegion(", 1)[1].split("::PrepareForRuler(", 1)[0]
        self.assertLess(release.index("bRegionReleasePending=true"), release.index("SetShouldBeVisible(false)"))
        self.assertLess(release.index("FlushLevelStreaming"), release.index("Host->Release(Lease"))
        self.assertLess(release.index("IsLevelLoaded() || StreamingLevel->IsLevelVisible()"), release.index("Host->Release(Lease"))


if __name__ == "__main__":
    unittest.main()
