"""Portable call-path checks of durable restore outcome versus gameplay resume."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ImportDurableCommitVsResume(unittest.TestCase):
    def test_exact_published_restore_status_precedes_open_and_clock_activation(self):
        src = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        restore = src.split("::ImportCanonicalWorldBackup(", 1)[1]
        restore = restore.split("::ClearCanonicalWorld(", 1)[0]
        self.assertIn("*OutCanonicalReplacementCommitted = false", restore)
        receipt = restore.index("*OutCanonicalReplacementCommitted = bImported")
        self.assertLess(restore.index("FOGRecoveryCatalogService::ImportWorldBackup("), receipt)
        self.assertLess(receipt, restore.index("WorldStore->OpenExisting("))
        self.assertLess(receipt, restore.index("InitializeCanonicalClock("))

    def test_both_user_entry_paths_display_committed_restore_even_if_startup_refused(self):
        canvas = (SOURCE / "World/OGStartingRegionPresentation.cpp").read_text()
        self.assertEqual(canvas.count("&bReplacementCommitted)"), 2)
        self.assertEqual(canvas.count("else if (bReplacementCommitted)"), 2)
        self.assertEqual(canvas.count('TEXT("Backup restored, but the World could not resume: %s")'), 2)
