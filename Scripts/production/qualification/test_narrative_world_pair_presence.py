"""Portable authority contract for canonical physical narrative participant presence."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative/OGNarrativeSessionSubsystem.cpp"


class NarrativeWorldPairPresenceTests(unittest.TestCase):
    def test_local_subject_context_requires_causal_same_accessible_location(self):
        src = SOURCE.read_text(encoding="utf-8")
        self.assertIn("Presence.EntityId==Entity", src)
        self.assertIn("Presence.UpdatedWorldTick<=Tick", src)
        world = src.split("::ResolveWorldSubject(", 1)[1].split("::OpenWorldSubject(", 1)[0]
        self.assertIn("Store->IsWriteTransactionActive()", world)
        self.assertIn("Owned.AcquisitionWorldTick > Tick", world)
        self.assertIn("IsNarrativePresenceAt(SubjectPresence, SubjectId, Tick)", world)
        self.assertIn("IsNarrativePresenceAt(ObserverPresence, Observer, Tick)", world)
        self.assertIn("ObserverPresence.LocationId != SubjectPresence.LocationId", world)
        self.assertIn("!Location.bPhysicallyAccessible", world)
        self.assertLess(world.index("!Location.bPhysicallyAccessible"), world.index("Out.SubjectId = SubjectId;"))

    def test_remote_journal_does_not_get_a_location_from_future_presence(self):
        src = SOURCE.read_text(encoding="utf-8").split("::ResolveRuntime(", 1)[1].split("::ReadJournal(", 1)[0]
        self.assertIn("bPresenceFound && IsNarrativePresenceAt(Presence", src)
        self.assertIn("Context.LocationId = Presence.LocationId;", src)


if __name__ == "__main__":
    unittest.main()
