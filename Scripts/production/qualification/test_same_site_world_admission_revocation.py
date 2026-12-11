"""Portable source contract for retiring failed same-site World admission."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SRC = (ROOT / "Source/OfflineGame/Private/World/OGPackagedWorldSubsystem.cpp").read_text()


class SameSiteWorldAdmissionRevocationTests(unittest.TestCase):
    def test_denied_revalidation_does_not_leave_same_site_available(self):
        prepare = SRC.split("::PrepareForRuler(", 1)[1]
        for marker in ("Multiple authenticated packages claim",
                       "No authenticated package declaration",
                       "HasCommittedFirstRelease(",
                       "actual canonical World location is unavailable",
                       "saved Ruler presence is not a causal"):
            self.assertIn("return RetireRejectedRegion();", prepare.split(marker, 1)[1][:240])
        self.assertIn("if (!ReleaseRegion(ReleaseError))", prepare)

    def test_failed_release_quarantines_but_pending_valid_stream_does_not_retire(self):
        release = SRC.split("::ReleaseRegion(", 1)[1].split("::PrepareForRuler(", 1)[0]
        self.assertLess(release.index("bRegionReleasePending=true"), release.index("FlushLevelStreaming"))
        ready = SRC.split("::HasAdmittedRegion(", 1)[1].split("::IsRegionReady(", 1)[0]
        self.assertIn("!bRegionReleasePending", ready)
        loading = SRC.split("The selected World is loading", 1)[1][:110]
        self.assertIn("return false;", loading)
        self.assertNotIn("RetireRejectedRegion", loading)


if __name__ == "__main__":
    unittest.main()
