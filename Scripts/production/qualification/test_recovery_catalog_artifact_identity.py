"""Portable call-path checks for immutable cataloged recovery artifact evidence."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGRecoveryCatalogService.cpp"
)


class RecoveryCatalogArtifactIdentity(unittest.TestCase):
    def test_digest_bound_entry_cannot_rebind_and_legacy_unknown_is_not_invented(self):
        src = SOURCE.read_text().split("::AddOrUpdateEntry(", 1)[1]
        update = src.split("::RemoveEntriesByBackupIds(", 1)[0]
        self.assertIn("!Existing.ContentHash.IsEmpty()", update)
        self.assertIn("!Existing.BackupPathOrUri.Equals(Entry.BackupPathOrUri, ESearchCase::CaseSensitive)", update)
        self.assertIn("!Existing.ContentHash.Equals(Entry.ContentHash, ESearchCase::IgnoreCase)", update)
        self.assertIn("Existing.SchemaVersion > 0 && Existing.SchemaVersion != Entry.SchemaVersion", update)
        self.assertLess(update.index("An existing backup ID owns different recovery evidence"), update.index("Existing ="))
        self.assertIn("return false;", update[update.index("An existing backup ID owns different recovery evidence"):update.index("Existing =")])

    def test_digest_bound_entry_retains_original_chronology_and_build(self):
        src = SOURCE.read_text().split("::AddOrUpdateEntry(", 1)[1]
        guard = src.split("if (!Existing.ContentHash.IsEmpty()", 1)[1].split("Existing =", 1)[0]
        self.assertIn("!Existing.CreatedUtc.IsEmpty()", guard)
        self.assertIn("!Existing.CreatedUtc.Equals(Entry.CreatedUtc, ESearchCase::CaseSensitive)", guard)
        self.assertIn("!Existing.SourceBuildVersion.IsEmpty()", guard)
        self.assertIn("!Existing.SourceBuildVersion.Equals(Entry.SourceBuildVersion, ESearchCase::CaseSensitive)", guard)
        self.assertIn("return false;", guard)
        native = SOURCE.parents[1] / "Tests/OGRecoveryDiagnosticsTests.cpp"
        self.assertIn("Same digest cannot rewrite original backup chronology", native.read_text())
        self.assertIn("Same digest cannot rewrite source build provenance", native.read_text())
