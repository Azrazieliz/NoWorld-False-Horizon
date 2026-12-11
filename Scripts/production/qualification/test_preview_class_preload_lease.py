"""Portable call-path check for the shared preview stage class ownership."""
from pathlib import Path
import unittest

UI = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/UI"


class PreviewClassPreloadLeaseTests(unittest.TestCase):
    def test_exact_native_preview_has_one_owner_before_load_through_spawn(self):
        stage = (UI / "OGGate12CharacterPreviewStage.cpp").read_text().split(
            "::InitializeApprovedPreview(", 1)[1].split("::IsDevelopmentQaClassAllowed(", 1)[0]
        self.assertIn("const TSoftClassPtr<AActor>& PreviewSource", stage)
        self.assertLess(stage.index("Lease->ValidateAsset(ClassPath"), stage.index("PreviewSource.LoadSynchronous"))
        self.assertLess(stage.index("PreviewDefinitionLease=MoveTemp(Lease)"), stage.index("World->SpawnActor<AActor>"))
        self.assertIn("FSoftObjectPath(PreviewClass)!=ClassPath", stage)
        self.assertIn("PreviewClass->IsChildOf(APawn::StaticClass())", stage)
        widget = (UI / "OGGate12NativeRulerWidget.cpp").read_text()
        self.assertNotIn("GenuineCharacterPreviewClass.LoadSynchronous", widget)
        self.assertEqual(widget.count("Entry->GenuineCharacterPreviewClass,"), 2)


if __name__ == "__main__":
    unittest.main()
