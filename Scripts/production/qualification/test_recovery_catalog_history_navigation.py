"""Portable call-path checks for reaching protected recovery history."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/World/OGStartingRegionPresentation.cpp"
)


class RecoveryCatalogHistoryNavigation(unittest.TestCase):
    def test_backup_navigation_reaches_every_catalog_rank_with_bounded_page(self):
        src = SOURCE.read_text()
        panel = src.split("const int32 BackupCount = BackupManager.Backups.Num();", 1)[1]
        self.assertIn("(BackupCount - 1) / RowsPerPage", panel)
        self.assertIn("FirstRank = RecoveryBackupPage * RowsPerPage", panel)
        self.assertIn("BackupManager.Backups[BackupCount - 1 - Rank]", panel)
        self.assertIn('DrawHistoryButton(TEXT("Older"), TEXT("OG.Recovery.Older")', panel)
        for count in (1, 4, 5, 23):
            for page_size in (1, 2, 4):
                ranks = [count - 1 - rank for page in range((count - 1) // page_size + 1)
                         for rank in range(page * page_size, min(count, (page + 1) * page_size))]
                self.assertEqual(ranks, list(range(count - 1, -1, -1)))

    def test_history_navigation_never_carries_a_restore_confirmation(self):
        src = SOURCE.read_text()
        dispatch = src.split('if (BoxName == TEXT("OG.Recovery.Newer") || BoxName == TEXT("OG.Recovery.Older"))', 1)[1]
        dispatch = dispatch.split('if (BoxName == TEXT("OG.Recovery.BackToOpening"))', 1)[0]
        self.assertIn('RecordsDestination == TEXT("recovery")', dispatch)
        for part in ("Id", "Path", "Hash"):
            self.assertIn(f"PendingBackupRestore{part}.Reset()", dispatch)
