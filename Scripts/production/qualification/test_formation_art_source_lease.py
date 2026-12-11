"""Portable call-path check for Formation editor artwork ownership."""
from pathlib import Path
import unittest

UI = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/UI"


class FormationArtSourceLeaseTests(unittest.TestCase):
    def test_exact_package_lease_spans_brush_and_rebuild(self):
        source = (UI / "OGGate12NativeRulerFormation.cpp").read_text()
        release, edit = source.split("::ReleaseTurnFormationArtwork(", 1)[1].split(
            "::BuildTurnFormationEditor(", 1)
        self.assertLess(release.index("SetBrush(FSlateBrush())"), release.index("TurnFormationArtworkLeases.Reset()"))
        self.assertIn("ReleaseTurnFormationArtwork();", release)
        helper = (UI / "OGGate12CharacterVisualCatalog.cpp").read_text().split("::LoadExactArtwork(", 1)[1]
        self.assertIn("::LoadExactArtwork(", edit)
        self.assertIn("&Published->Entries[0]!=&Entry", helper)
        self.assertLess(helper.index("Lease->ValidateAsset(TexturePath"), helper.index("Artwork.LoadSynchronous()"))
        self.assertIn("TurnFormationArtworkLeases.Add(MoveTemp(Lease))", edit)
        widget = (UI / "OGGate12NativeRulerWidget.cpp").read_text().split("::BuildCurrentPage(", 1)[1]
        self.assertLess(widget.index("ReleaseTurnFormationArtwork();"), widget.index("Content->ClearChildren()"))


if __name__ == "__main__":
    unittest.main()
