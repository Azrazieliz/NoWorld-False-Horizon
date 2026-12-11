"""Portable call-path checks of prior World preservation mode adoption."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Runtime/OGGameCoreSubsystem.cpp"
)


class ImportPriorWorldRuntimeIndependence(unittest.TestCase):
    def test_prior_world_validation_occurs_after_consumer_release_before_closing_sqlite(self):
        src = SOURCE.read_text().split("::ImportCanonicalWorldBackup(", 1)[1]
        src = src.split("::ClearCanonicalWorld(", 1)[0]
        self.assertIn("bLiveRuntimeReady &&", src)
        self.assertIn("WorldStore && WorldStore->IsOpen() && WorldStore->IsWriteTransactionActive()", src)
        self.assertLess(src.index("!ReleaseCanonicalRuntime(&OutError)"), src.index("WorldStore->RunApplicationValidation("))
        self.assertLess(src.index("WorldStore->RunApplicationValidation("), src.index("WorldStore->Checkpoint("))
        self.assertLess(src.index("WorldStore->Checkpoint("), src.index("WorldStore->Close()"))
        self.assertIn("bPreserveUnreadableWorld = !bReadablePriorWorld;", src)
