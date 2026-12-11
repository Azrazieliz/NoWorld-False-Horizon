"""Portable call-path fixture for live and frozen optional preview lifetime."""
from pathlib import Path
import unittest

CPP=Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/UI/OGGate12CharacterPreviewStage.cpp"


class FrozenPreviewNativeResidency(unittest.TestCase):
    def test_existing_render_target_does_not_authorize_new_capture(self):
        src=CPP.read_text()
        verify=src.split("::ValidatePreviewSource(",1)[1].split("::SetLiveCapture(",1)[0]
        self.assertIn("PreviewDefinitionLease->ValidateAsset(PreviewClassPath,Error)",verify)
        self.assertIn("ReleasePreview();",verify)
        setter=src.split("::SetLiveCapture(",1)[1].split("::Tick(",1)[0]
        self.assertLess(setter.index("ValidatePreviewSource()"),setter.index("CaptureScene()"))
        self.assertIn("SetActorTickEnabled(bLive || PreviewDefinitionLease.IsValid())",setter)
        tick=src.split("::Tick(",1)[1].split("::ReleasePreview(",1)[0]
        self.assertLess(tick.index("ValidatePreviewSource()"),tick.index("bCaptureEveryFrame"))
        self.assertIn("PreviewClassPath=ClassPath",src)

    def test_releasing_preview_clears_the_texture_still_held_by_slate(self):
        release=CPP.read_text().split("::ReleasePreview(",1)[1].split("::EndPlay(",1)[0]
        order=[release.index(seed) for seed in ("bCaptureEveryFrame=false", "Capture->TextureTarget = nullptr",
                    "ClearRenderTarget2D(this,RenderTarget,RenderTarget->ClearColor)", "PreviewActor->Destroy()",
                    "PreviewDefinitionLease.Reset()")]
        self.assertEqual(order,sorted(order))


if __name__=="__main__":
    unittest.main()
