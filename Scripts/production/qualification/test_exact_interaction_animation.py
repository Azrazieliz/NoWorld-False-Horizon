"""Portable source wiring guard, not a claim of native playback or rig execution."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
INTERACTION = ROOT / "Source/OfflineGame/Private/Interaction"


class ExactInteractionAnimationTests(unittest.TestCase):
    def test_exact_native_binding_cannot_reenter_semantic_motion_selection(self):
        host = (INTERACTION / "OGFoundationInteractionHost.cpp").read_text(encoding="utf-8")
        exact = host.split("::ApplyAnimation(", 1)[1].split("::EndAction(", 1)[0]
        self.assertIn("Cast<UAnimSequence>(Asset)", exact)
        for alternate in ("PlaySharedAction(", "CanPlayAction(", "GetInstalledLibrary(",
                          "bApprovedForGameplay", "SourceClipId", "GameplayAction"):
            self.assertNotIn(alternate, exact)
        self.assertIn("!Saved->Mesh->GetSkeletalMeshAsset()", exact)
        self.assertLess(exact.index("Sequence->GetSkeleton() != Saved->Mesh->GetSkeletalMeshAsset()->GetSkeleton()"),
                        exact.index("Clip.Sequence = Sequence"))
        self.assertIn("Saved->Animation->Clips.Add(InteractionClip, Clip)", exact)

    def test_explicit_shared_binding_and_optional_exact_asset_paths_stay_distinct(self):
        runtime = (INTERACTION / "OGSystemicInteractionRuntime.cpp").read_text(encoding="utf-8")
        self.assertIn("if (Entry.bPrivacyPresentation)", runtime)
        self.assertIn("const bool bNativePlayed = bSceneRole ? bSharedSceneStarted", runtime)
        self.assertIn("Presentation->PlaySharedAction(Participant.Binding.Character.EntityId,", runtime)
        self.assertIn("if (!bSceneRole && !bNativePlayed &&", runtime)
        self.assertIn("LoadOptional(Binding->Animation, Animation, Participant.PresentationReason)", runtime)
        self.assertIn("Presentation->ApplyAnimation(Participant.Binding.Character.EntityId, Animation)", runtime)


if __name__ == "__main__":
    unittest.main()
