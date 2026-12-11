"""Portable call-path check for shared approved 2D asset ownership."""
from pathlib import Path
import unittest

UI = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/UI"


class RosterArtSourceLeaseTests(unittest.TestCase):
    def test_exact_published_art_is_held_by_roster_detail_and_formation_brushes(self):
        helper = (UI / "OGGate12CharacterVisualCatalog.cpp").read_text().split("::LoadExactArtwork(", 1)[1]
        self.assertIn("&Published->Entries[0]!=&Entry", helper)
        self.assertLess(helper.index("Lease->ValidateAsset(TexturePath"), helper.index("Artwork.LoadSynchronous()"))
        widget = (UI / "OGGate12NativeRulerWidget.cpp").read_text()
        self.assertEqual(widget.count("::LoadExactArtwork("), 3)
        roster, detail = widget.split("::ReleaseRosterPreviewStages(", 1)[1].split("::ReleasePreviewStage(", 1)
        self.assertLess(roster.index("SetBrush(FSlateBrush())"), roster.index("RosterArtworkLeases.Reset()"))
        self.assertLess(detail.index("SetBrush(FSlateBrush())"), detail.index("DetailArtworkLease.Reset()"))
        self.assertIn("RosterArtworkLeases.Add(MoveTemp(CardArtworkLease))", widget)
        self.assertIn("DetailArtworkLease=MoveTemp(ArtworkLease)", widget)
        self.assertIn("::LoadExactArtwork(", (UI / "OGGate12NativeRulerFormation.cpp").read_text())


if __name__ == "__main__":
    unittest.main()
