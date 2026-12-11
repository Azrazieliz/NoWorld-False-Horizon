"""Portable source contract for preserving recovery catalog rows and exact artifact IDs."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGRecoveryCatalogService.cpp"


class RecoveryCatalogLosslessMutationTests(unittest.TestCase):
    def test_partial_or_future_catalog_cannot_be_roundtripped_as_an_empty_or_partial_list(self):
        src = SRC.read_text()
        read = src.split("::LoadEntries(", 1)[1].split("::AddOrUpdateEntry(", 1)[0]
        for marker in ('Root->HasField(TEXT("version"))', "Version!=1", 'Root->HasField(TEXT("entries"))',
                       "Rows must be exact objects", "ReadOptionalCatalogText", "SeenIds.Contains(ExactKey)",
                       "original catalog preserved"):
            self.assertIn(marker, read)
        self.assertNotIn("continue;", read)
        self.assertIn("return false;", read)

    def test_updates_and_pruning_use_exact_artifact_ids(self):
        src = SRC.read_text()
        update = src.split("::AddOrUpdateEntry(", 1)[1].split("::RemoveEntriesByBackupIds(", 1)[0]
        remove = src.split("::RemoveEntriesByBackupIds(", 1)[1].split("::HashFile(", 1)[0]
        self.assertIn("Existing.BackupId.Equals(Entry.BackupId,ESearchCase::CaseSensitive)", update)
        self.assertIn("Entry.BackupId.Equals(Id,ESearchCase::CaseSensitive)", remove)
        self.assertIn("const TArray<FString>& BackupIds", remove)
        self.assertNotIn("BackupIds.Contains(", remove)
        self.assertIn("if (Removed==0) return true", remove)
