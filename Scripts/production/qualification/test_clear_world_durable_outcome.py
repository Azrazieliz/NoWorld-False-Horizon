"""Portable call-path checks of explicit Clear World result custody."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ClearWorldDurableOutcome(unittest.TestCase):
    def test_primary_retirement_receipt_is_independent_of_sidecar_cleanup(self):
        src = (SOURCE / "Persistence/OGRecoveryCatalogService.cpp").read_text().split("::ClearWorld(", 1)[1]
        self.assertIn("*OutPriorWorldRetired = false", src)
        receipt = src.index("*OutPriorWorldRetired = bHadWorld")
        self.assertLess(src.index("!Files.Delete(*WorldDatabasePath,"), receipt)
        self.assertLess(receipt, src.index("!Files.Delete(*Path,", receipt))

    def test_confirmed_clear_forwards_receipt_and_reports_committed_partial_outcome(self):
        core = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text().split("::ClearCanonicalWorld(", 1)[1]
        self.assertIn("bDeleteBackups,\n            OutError,\n            OutPriorWorldRetired", core)
        self.assertLess(core.index("FOGRecoveryCatalogService::ClearWorld("), core.index("FOGWorldBootstrap::PrepareWorld("))
        canvas = (SOURCE / "World/OGStartingRegionPresentation.cpp").read_text()
        self.assertIn("Core->ClearCanonicalWorld(false, Error, &bPriorWorldRetired)", canvas)
        self.assertIn("else if (bPriorWorldRetired)", canvas)
