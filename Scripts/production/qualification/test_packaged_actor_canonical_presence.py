"""Portable call-path guard for canonical ownership of streamed World actors."""
from pathlib import Path
import unittest

PRIVATE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class PackagedActorCanonicalPresenceTests(unittest.TestCase):
    def test_resident_level_is_not_current_ruler_presence(self):
        text = (PRIVATE / "World/OGPackagedWorldSubsystem.cpp").read_text()
        owns = text.split("::OwnsReadyActor(", 1)[1].split("::ReleaseRegion(", 1)[0]
        self.assertIn("Session->BoundRulerId!=OwnerId", owns)
        self.assertIn("Store->TryReadWorldPresence(OwnerId", owns)
        self.assertIn("Presence.EntityId!=OwnerId", owns)
        self.assertIn("Presence.UpdatedWorldTick>WorldTick", owns)
        self.assertIn("return IsWithinRegion(Presence.LocationId) && IsWithinRegion(ExpectedLocation);", owns)
        self.assertIn("while (Cursor.IsValid() && !Seen.Contains(Cursor))", owns)
        ecology = (PRIVATE / "World/OGPackagedEcologySource.cpp").read_text()
        self.assertIn("Packages->OwnsReadyActor(Actor,ExpectedLocation)", ecology)
        self.assertIn("ReadBinding(Error)!=&Rule", ecology)


if __name__ == "__main__":
    unittest.main()
