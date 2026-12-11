"""Portable call-path checks for SQLite destinations with recovery evidence."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGRecoveryCatalogService.cpp"
)


class ImportOrphanSidecarCustody(unittest.TestCase):
    def test_import_never_treats_orphan_sqlite_artifacts_as_an_empty_world(self):
        src = SOURCE.read_text().split("::ImportWorldBackup(", 1)[1]
        probe = src.index("(!bHadWorld && Files.FileExists(*Target))")
        self.assertLess(src.index("ResolveInterruptedWorldImport("), probe)
        self.assertLess(probe, src.index("ArmIntent(bHadWorld"))
        self.assertIn("*OutCanonicalWorldSafeToOpen = false", src[probe:src.index("auto ArmIntent")])
        self.assertIn("return false;", src[probe:src.index("auto ArmIntent")])

    def test_pending_recovery_preserves_marker_for_directory_collision(self):
        restart = SOURCE.read_text().split("::ResolveInterruptedWorldImport(", 1)[1]
        restart = restart.split("::ImportWorldBackup(", 1)[0]
        self.assertLess(restart.index("Files.DirectoryExists(*Target)"), restart.index("RestoreStore.RestoreFrom("))
        self.assertLess(restart.index("Files.DirectoryExists(*Target)"), restart.index("Files.Delete(*Path,"))
