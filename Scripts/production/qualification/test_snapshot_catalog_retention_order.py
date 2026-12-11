"""Portable call-path checks for production snapshot retention ownership."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGSnapshotService.cpp"
)


class SnapshotCatalogRetentionOrder(unittest.TestCase):
    def test_catalog_mode_rotates_exact_owned_paths_by_publication_order(self):
        src = SOURCE.read_text()
        rotation = src.split("TArray<FString> SnapshotFiles;", 1)[1]
        owned = rotation.split("else\n    {", 1)[0]
        self.assertIn("FOGRecoveryCatalogService::LoadEntries(", owned)
        self.assertIn("for (int32 Index = Entries.Num() - 1; Index >= 0; --Index)", owned)
        self.assertIn("Entry.BackupId.Equals(FPaths::GetBaseFilename(FileName), ESearchCase::CaseSensitive)", owned)
        self.assertIn("CatalogPathReferences.FindRef(EntryPath) != 1", owned)
        self.assertIn("EntryPath.Equals(ExpectedPath, ESearchCase::CaseSensitive)", owned)
        self.assertNotIn("FindFiles(", owned)
        self.assertLess(rotation.index("SnapshotFiles[0].Equals(CurrentSnapshotFile"), rotation.index("Files.Delete("))
