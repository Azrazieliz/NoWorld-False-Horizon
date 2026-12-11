"""Portable call-path checks for exact canonical release receipt coupling."""
from pathlib import Path
import unittest

PRIVATE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class DirectorWorldFirstReleaseReceiptTests(unittest.TestCase):
    def test_map_admission_does_not_accept_a_standalone_unlock_tick(self):
        manifest = (PRIVATE / "OGWorldRegionManifest.cpp").read_text()
        release = manifest.split("::HasCommittedFirstRelease(", 1)[1].split("::IsPlayerVisible(", 1)[0]
        self.assertIn("HasCanonicalFirstReleaseWitness(Id,Release.ReleasedWorldTick,WorldTick,Error)", release)
        source = (PRIVATE / "OGWorldDirectorService.cpp").read_text()
        proof = source.split("::HasCanonicalFirstReleaseWitness(", 1)[1].split("::CompleteSchedule(", 1)[0]
        self.assertIn("ListWorldDirectorSchedulesByContent(ContentId", proof)
        self.assertIn("ReadCanonicalActivation(Schedule, WorldTick, Activation, ProofError, true)", proof)
        self.assertIn("Activation.WorldTick==ReleaseTick", proof)
        self.assertIn('Schedule.Status!=TEXT("completed")', proof)
        activation = source.split("::ReadCanonicalActivation(", 1)[1].split("::HasCanonicalFirstReleaseWitness(", 1)[0]
        self.assertIn('bAllowCompleted && Schedule.Status==TEXT("completed")', activation)
        self.assertIn('ActivatedContent != Schedule.ContentId.ToString()', activation)


if __name__ == "__main__":
    unittest.main()
