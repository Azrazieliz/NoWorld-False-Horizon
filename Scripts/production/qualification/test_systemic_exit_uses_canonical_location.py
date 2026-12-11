"""Portable contract: systemic exit cannot restore an obsolete real body position."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class SystemicExitUsesCanonicalLocation(unittest.TestCase):
    def test_relocated_body_uses_the_canonical_frame_or_defers_physical_restore(self):
        src = (ROOT / "Source/OfflineGame/Private/Interaction/OGSystemicInteractionRuntime.cpp").read_text(
            encoding="utf-8"
        )
        restore = src.split("void FOGSystemicInteractionRuntime::RestoreGameplay(", 1)[1]
        restore = restore.split("bool FOGSystemicInteractionRuntime::Exit(", 1)[0]
        self.assertIn("Current.LocationId!=Saved.Presence.LocationId", restore)
        self.assertIn("Body->ResolveUniqueLocationFrame(Current.LocationId,Frame,FrameError)", restore)
        self.assertIn("Frame->GetComponentTransform().TransformPosition(Current.LocalPosition)", restore)
        self.assertIn("if (bRestorePlacement)", restore)
        self.assertIn("Movement->Velocity = bRelocated ? FVector::ZeroVector : Saved.Velocity;", restore)
        self.assertIn("Controller->SetIgnoreMoveInput(false)", restore)
