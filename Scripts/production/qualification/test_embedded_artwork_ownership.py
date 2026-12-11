"""Portable shared artwork call-path guard; no native execution."""
from pathlib import Path
import unittest

UI = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/UI"


class EmbeddedArtworkOwnershipTests(unittest.TestCase):
    def test_base_asset_checks_before_native_load_with_local_transient_exception(self):
        helper = (UI / "OGGate12CharacterVisualCatalog.cpp").read_text().split("::LoadExactArtwork(", 1)[1]
        branch = helper.split("if (!Lease)", 1)[1].split("Artwork.LoadSynchronous()", 1)[0]
        self.assertIn("Artwork.Get()", branch)
        self.assertIn("Local->GetOutermost()==GetTransientPackage()", branch)
        self.assertIn("FSoftObjectPath(Local)==TexturePath", branch)
        self.assertIn("ForBase(Host,TexturePath,Error)", branch)

    def test_live_ruler_artwork_uses_same_owned_loader(self):
        for file in ("OGGate12NativeRulerWidget.cpp", "OGGate12NativeRulerGacha.cpp"):
            with self.subTest(file=file):
                source = (UI / file).read_text()
                self.assertIn("::LoadExactArtwork(", source)
                self.assertNotIn(".LoadSynchronous()", source)


if __name__ == "__main__":
    unittest.main()
