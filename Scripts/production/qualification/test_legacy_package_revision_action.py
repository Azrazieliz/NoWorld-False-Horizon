"""Portable call-path check for legacy package storage review actions."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGStartingRegionPresentation.cpp"


class LegacyPackageRevisionActionTests(unittest.TestCase):
    def test_move_and_archive_are_bound_to_displayed_revision_and_storage(self):
        block = SOURCE.read_text().split("CachedPackageEntries[Index]", 1)[1]
        for witness in (
            'Entry.Actions.Contains(FName(bArchive?TEXT("archive"):TEXT("move")))',
            "Current.Version!=Entry.Version",
            "Current.InstallUri!=Entry.InstallUri",
            "Current.StorageClass!=Entry.StorageClass",
            "Current.DownloadState!=Entry.DownloadState",
            "Current.bActivated",
        ):
            self.assertIn(witness, block)
            self.assertLess(block.index(witness), block.index("ResolveInstalledPackageFile"))
            self.assertLess(block.index(witness), block.index("MoveInstalledPackageStorage"))


if __name__ == "__main__":
    unittest.main()
