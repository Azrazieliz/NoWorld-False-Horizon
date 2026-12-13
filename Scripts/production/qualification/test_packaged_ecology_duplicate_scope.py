"""Portable call-path check for duplicate physical source authority."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGPackagedEcologySource.cpp"


class PackagedEcologyDuplicateScopeTests(unittest.TestCase):
    def test_only_live_admitted_duplicate_can_veto_hit_or_harvest(self):
        text = SOURCE.read_text()
        helper = text.split("bool HasDuplicateAdmittedSource(", 1)[1].split("bool IsOwnedActive(", 1)[0]
        self.assertIn("Candidate!=Actor", helper)
        self.assertIn("IsAdmittedSourceActor(Candidate,ExpectedLocation)", helper)
        self.assertEqual(text.count("TActorIterator<AOGPackagedEcologySource>"), 1)
        for signature in ("::ResolveEcologyHit(", "::CommitEcologyHarvest("):
            body = text.split(signature, 1)[1].split("\n}\n", 1)[0]
            self.assertIn("HasDuplicateAdmittedSource(this", body)
            self.assertIn("ReadBinding(Error,&Location)", body)
            self.assertIn("HasDuplicateAdmittedSource(this,Location,", body)


if __name__ == "__main__":
    unittest.main()
