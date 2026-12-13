"""Portable contract: interaction exit releases only the scene's own camera authority."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class SystemicCameraHandoffCustody(unittest.TestCase):
    def test_native_camera_cannot_override_new_pawn_or_new_current_view(self):
        src = (ROOT / "Source/OfflineGame/Private/Interaction/OGSystemicInteractionRuntime.cpp").read_text(
            encoding="utf-8"
        )
        camera = src.split("bool FOGSystemicInteractionRuntime::SetCamera(", 1)[1]
        camera = camera.split("Controller->SetViewTarget(CameraActor.Get())", 1)[0]
        self.assertIn("Controller->GetPawn()==ReturnControllerPawn.Get()", camera)
        self.assertIn("Controller->GetViewTarget()==ExpectedView.Get()", camera)
        self.assertIn("if (!StillOwnsView())", camera)
        self.assertIn("!StillOwnsView() || !Camera->SetActorTransform(Transform) || !StillOwnsView()", camera)

    def test_exit_releases_input_but_does_not_overwrite_new_camera_owner(self):
        src = (ROOT / "Source/OfflineGame/Private/Interaction/OGSystemicInteractionRuntime.cpp").read_text(
            encoding="utf-8"
        )
        restore = src.split("void FOGSystemicInteractionRuntime::RestoreGameplay(", 1)[1]
        restore = restore.split("bool FOGSystemicInteractionRuntime::Exit(", 1)[0]
        self.assertLess(restore.index("Controller->SetIgnoreLookInput(false)"), restore.index("CameraActor.IsValid() &&"))
        self.assertIn("Controller->GetPawn()==ReturnControllerPawn.Get()", restore)
        self.assertIn("Controller->GetViewTarget()==CameraActor.Get()", restore)
        self.assertIn("ReturnControllerPawn.Reset()", restore)
