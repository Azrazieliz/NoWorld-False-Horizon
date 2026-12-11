"""Portable call-path checks for SQLite clear and fresh World admission."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence"


class WorldClearSidecarCustody(unittest.TestCase):
    def test_primary_refusal_preserves_sidecars_and_backups(self):
        clear = (SOURCE / "OGRecoveryCatalogService.cpp").read_text().split("::ClearWorld(", 1)[1]
        primary = clear.index("!Files.Delete(*WorldDatabasePath,")
        sidecars = clear.index("!Files.Delete(*Path,", primary)
        backups = clear.index("if (bDeleteBackups)")
        self.assertIn("return false;", clear[primary:sidecars])
        self.assertIn("return false;", clear[sidecars:backups])
        self.assertIn("Files.DirectoryExists(*Path)", clear[:primary])

    def test_bootstrap_refuses_fresh_world_when_orphan_sidecars_exist(self):
        bootstrap = (SOURCE / "OGWorldBootstrap.cpp").read_text().split("::PrepareWorld(", 1)[1]
        fresh = bootstrap.split("if (!OutResult.bExistingDatabase)", 1)[1]
        fresh = fresh.split("if (!ReadSchemaVersionWithoutMutation(", 1)[0]
        self.assertIn('TEXT("-wal"), TEXT("-shm"), TEXT("-journal")', fresh)
        self.assertIn("Files.FileExists(*Sidecar) || Files.DirectoryExists(*Sidecar)", fresh)
        self.assertLess(fresh.index("return false;"), fresh.index("return true;"))
