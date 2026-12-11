"""Portable source contract for checked packaged World entry checkpoint projection."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame"
SOURCE = ROOT / "Private/World/OGPackagedWorldSubsystem.cpp"


class PackagedWorldEntryPresenceTests(unittest.TestCase):
    def test_only_causal_committed_ruler_presence_can_select_region(self):
        body = SOURCE.read_text(encoding="utf-8").split("::PrepareForRuler(", 1)[1]
        self.assertIn("Store->IsWriteTransactionActive()", body)
        self.assertIn("Presence.EntityId!=Ruler", body)
        self.assertIn("Presence.UpdatedWorldTick>WorldTick", body)
        self.assertLess(body.index("Presence.UpdatedWorldTick>WorldTick"),
                        body.index("Store->ListContentPackageRecords("))

    def test_entry_projection_key_includes_possessed_body_and_exact_checkpoint(self):
        source = SOURCE.read_text(encoding="utf-8")
        self.assertIn("AppliedEntryPawn.Get()!=Body", source)
        self.assertIn("AppliedPresenceTick!=Presence.UpdatedWorldTick", source)
        self.assertIn("AppliedPresencePosition!=Presence.LocalPosition", source)
        self.assertLess(source.index("Body->SetActorLocation("), source.index("AppliedEntryPawn=Body;"))
        self.assertGreaterEqual(source.count("AppliedEntryPawn.Reset();"), 2)
        self.assertNotIn("bEntryPositionApplied", source)


if __name__ == "__main__":
    unittest.main()
