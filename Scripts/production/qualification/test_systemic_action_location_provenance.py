"""Portable contract: recorded interaction locations have exact as-of evidence."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class SystemicActionLocationProvenance(unittest.TestCase):
    def test_optional_location_has_canonical_as_of_evidence_before_effects(self):
        src = (ROOT / "Source/OfflineGame/Private/Interaction/OGSystemicInteractionRuntime.cpp").read_text(
            encoding="utf-8"
        )
        commit = src.split("bool FOGSystemicInteractionRuntime::CommitEvent(", 1)[1]
        commit = commit.split("void FOGSystemicInteractionRuntime::RestoreGameplay(", 1)[0]
        self.assertIn("if ((bEntering || Consequences) && Entry.LocationId.IsValid())", commit)
        self.assertIn("Store.TryReadLocation(Entry.LocationId, LocationFound, Location, Error)", commit)
        self.assertIn("Location.LocationId != Entry.LocationId", commit)
        self.assertLess(commit.index("Location.LatestGeometryWorldTick > Tick"), commit.index("Store.AppendWorldEvent"))
        self.assertIn("Event.RelatedEntities.AddUnique(Entry.LocationId)", commit)
        self.assertNotIn("bPhysicallyAccessible", commit)
