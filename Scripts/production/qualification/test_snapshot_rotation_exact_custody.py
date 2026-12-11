"""Portable call-path checks for safe retention of validated recovery files."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGSnapshotService.cpp"
)


class SnapshotRotationExactCustody(unittest.TestCase):
    def test_only_exact_validated_images_can_consume_recency_slots(self):
        rotation = SOURCE.read_text().split("TArray<FString> SnapshotFiles;", 1)[1]
        admission = rotation.split("SnapshotFiles.Add(FileName)", 1)[0]
        self.assertIn('Entry.ValidationState != TEXT("validated")', admission)
        self.assertIn("Entry.ContentHash.IsEmpty()", admission)
        self.assertIn("HashFile(ExpectedPath) != Entry.ContentHash", admission)

    def test_exact_catalog_digest_is_rechecked_before_delete(self):
        rotation = SOURCE.read_text().split("TArray<FString> RemovedBackupIds;", 1)[1]
        self.assertIn("QualifiedHashes.Find(SnapshotFiles[Index])", rotation)
        self.assertLess(rotation.index("HashFile(ObsoletePath) != *ExpectedHash"),
                        rotation.index("!Files.Delete("))
        refusal = rotation.split("HashFile(ObsoletePath) != *ExpectedHash", 1)[1]
        self.assertLess(refusal.index("continue;"), refusal.index("!Files.Delete("))
