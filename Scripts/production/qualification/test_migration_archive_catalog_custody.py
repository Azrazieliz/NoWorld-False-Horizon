"""Portable call-path checks of durable pre-migration recovery publication."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class MigrationArchiveCatalogCustody(unittest.TestCase):
    def test_exact_archive_is_listed_before_canonical_promotion(self):
        bootstrap = (SOURCE / "Persistence/OGWorldBootstrap.cpp").read_text().split("::PrepareWorld(", 1)[1]
        verify = bootstrap.index("CheckpointSourceWithoutMigration(OutResult.RecoveryDatabasePath")
        publish = bootstrap.index("AddOrUpdateEntry(RecoveryCatalogPath, ArchiveEntry")
        migration = bootstrap.index("WorkingStore.RunApplicationValidation(")
        restore_admission = bootstrap.index('ArchiveEntry.ValidationState = TEXT("validated")')
        promotion = bootstrap.index("CopyDatabaseWithoutMigrating(WorkingPath, AbsoluteDatabasePath, true")
        self.assertLess(verify, publish)
        self.assertLess(publish, migration)
        self.assertLess(migration, restore_admission)
        self.assertLess(restore_admission, promotion)
        self.assertIn("HashFile(ArchiveEntry.BackupPathOrUri) != ArchiveEntry.ContentHash", bootstrap)
        self.assertIn("ArchiveEntry.SchemaVersion = OutResult.SourceSchemaVersion", bootstrap)

    def test_only_live_world_bootstrap_supplies_catalog_and_entry_is_visible(self):
        runtime = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        self.assertIn('Error,\n            FPaths::Combine(DatabaseDirectory, TEXT("RecoveryCatalog.json"))', runtime)
        view = (SOURCE / "UI/OGUiViewModelService.Advanced.cpp").read_text()
        self.assertIn('Entry.BackupId.StartsWith(TEXT("pre_migration:"))', view)
        self.assertIn('FName(TEXT("pre_migration"))', view)
