"""Portable call-path checks for distinguishing lost saves from first launch."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class MissingWorldRecoveryEvidence(unittest.TestCase):
    def test_existing_recovery_evidence_blocks_only_implicit_fresh_core_open(self):
        src = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        startup = src.split("::Initialize(FSubsystemCollectionBase&", 1)[1]
        startup = startup.split("int64 CanonicalUtcMilliseconds", 1)[0]
        gate = startup.index("!bExistingDatabase && FOGRecoveryCatalogService::HasPriorWorldRecoveryEvidence")
        self.assertLess(startup.index("ResolveInterruptedWorldImport("), gate)
        self.assertIn("return;", startup[gate:startup.index("WorldStore->Open(DatabasePath, Error)")])
        clear = src.split("::ClearCanonicalWorld(", 1)[1].split("::Deinitialize(", 1)[0]
        self.assertNotIn("HasPriorWorldRecoveryEvidence", clear)

    def test_preexisting_recovery_uses_protected_app_dirs_not_unconfirmed_document_pick(self):
        src = (SOURCE / "Persistence/OGRecoveryCatalogService.cpp").read_text()
        helper = src.split("::HasPriorWorldRecoveryEvidence(", 1)[1].split("::HashFile(", 1)[0]
        for marker in ('TEXT("RecoveryCatalog.json")', "RecoveryCatalogRollbackPath(CatalogPath)",
                       'TEXT("Snapshots")', 'TEXT("ManualBackups")', 'TEXT("MigrationRecovery")', 'TEXT("ImportRecovery")'):
            self.assertIn(marker, helper)
        self.assertNotIn('TEXT("Import")', helper)
        self.assertNotIn("Files.Delete(", helper)
