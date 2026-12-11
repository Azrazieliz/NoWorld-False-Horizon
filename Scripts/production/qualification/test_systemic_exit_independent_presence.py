"""Portable contract: exit placement reads exact World presence independently of presentation."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class SystemicExitIndependentPresence(unittest.TestCase):
    def test_return_reads_committed_as_of_presence_instead_of_cached_scene_projection(self):
        src = (ROOT / "Source/OfflineGame/Private/Interaction/OGSystemicInteractionRuntime.cpp").read_text(
            encoding="utf-8"
        )
        restore = src.split("void FOGSystemicInteractionRuntime::RestoreGameplay(", 1)[1]
        restore = restore.split("bool FOGSystemicInteractionRuntime::Exit(", 1)[0]
        self.assertIn("Store.TryReadWorldPresence(Participant.Binding.Character.EntityId,Found,Current,PresenceError)", restore)
        self.assertIn("Current.UpdatedWorldTick>Tick", restore)
        self.assertIn("!Found && Saved.bHasPresence", restore)
        self.assertIn("bMovedWithinLocation", restore)
        self.assertIn("Body && (bRelocated || bMovedWithinLocation)", restore)
        self.assertNotIn("Participant.Character.Presence", restore)
