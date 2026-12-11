"""Portable call-path checks for SQLite canonical read-receipt authority."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class WorldSqliteReadAuthority(unittest.TestCase):
    def test_world_stamp_and_integrity_do_not_validate_a_stale_file_handle(self):
        src = (SOURCE / "Persistence/OGSQLiteWorldStore.cpp").read_text()
        for method, effect in {
            "TryGetCanonicalReadStamp": "Out.DatabaseEpoch=",
            "TryGetActiveTransactionReadStamp": "Out.DatabaseEpoch=",
            "RunIntegrityCheck": "PRAGMA integrity_check",
        }.items():
            body = src.split("::" + method + "(", 1)[1]
            self.assertLess(body.index("!OwnsOpenedWorldFile("), body.index(effect))

    def test_native_consumers_use_protected_read_boundaries(self):
        encounter = (SOURCE / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        self.assertIn("!AdmissionStore->TryGetCanonicalReadStamp(PublicationStamp)", encounter)
        packages = (SOURCE / "Runtime/OGOptionalPackageHost.cpp").read_text()
        self.assertIn("!Store.TryGetCanonicalReadStamp(AfterCallbacks)", packages)
        opening = (SOURCE / "Persistence/OGOpeningResumeValidation.cpp").read_text()
        self.assertIn("Store->RunIntegrityCheck(Report, Error)", opening)
