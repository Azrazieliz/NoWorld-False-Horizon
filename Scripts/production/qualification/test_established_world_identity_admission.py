"""Portable SQLite admission checks for established World image identity."""
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class EstablishedWorldIdentityAdmission(unittest.TestCase):
    def test_existing_world_foundations_precede_migration_side_effects(self):
        src = (SOURCE / "Persistence/OGSQLiteWorldStore.cpp").read_text()
        method = src.split("::OpenInternal(", 1)[1].split("::TryGetCanonicalReadStamp(", 1)[0]
        # The same exact foundation predicate now owns both established
        # opening and recovery-source admission. Exercise its real SQL,
        # and verify both callers execute it before their first side effect.
        predicate = src.split("bool HasWorldFoundationTables(", 1)[1].split(
            "bool SinglePragmaEquals(", 1)[0]
        query = re.search(r'"(SELECT COUNT\(\*\) FROM sqlite_master[^"]+)"', predicate)
        self.assertIsNotNone(query)
        self.assertIn("sqlite3_column_int(Identity,0)==2", predicate)
        self.assertLess(method.index("!HasWorldFoundationTables(Database)"), method.index("PRAGMA journal_mode = WAL"))
        self.assertLess(method.index("!HasWorldFoundationTables(Database)"), method.index("EnsureMigrationTable("))
        restore_guard = src.split("bool AdmitRestoreSource(", 1)[1].split("FOGSQLiteWorldStore::~", 1)[0]
        self.assertIn("!HasWorldFoundationTables(Connection)", restore_guard)
        restore = src.split("::RestoreFrom(", 1)[1].split("::RunIntegrityCheck(", 1)[0]
        self.assertLess(restore.index("AdmitRestoreSource(BackupDatabase"), restore.index("sqlite3_backup_init("))
        with sqlite3.connect(":memory:") as db:
            self.assertEqual(db.execute(query.group(1)).fetchone(), (0,))
            db.execute("CREATE TABLE entities(id TEXT PRIMARY KEY)")
            self.assertEqual(db.execute(query.group(1)).fetchone(), (1,))
            db.execute("CREATE TABLE world_events(id TEXT PRIMARY KEY)")
            self.assertEqual(db.execute(query.group(1)).fetchone(), (2,))

    def test_existing_paths_require_existing_world_admission(self):
        core = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        self.assertIn("bExistingDatabase = BootstrapResult.bExistingDatabase", core)
        self.assertIn("? WorldStore->OpenExisting(DatabasePath, Error)", core)
        self.assertIn("WorldStore->OpenExisting(DatabasePath, ReopenError)", core)
        bootstrap = (SOURCE / "Persistence/OGWorldBootstrap.cpp").read_text()
        self.assertIn("WorkingStore.OpenExisting(", bootstrap)
        self.assertIn("PromotedStore.OpenExisting(", bootstrap)
        snapshot = (SOURCE / "Persistence/OGSnapshotService.cpp").read_text()
        self.assertIn("ValidationStore.OpenExisting(", snapshot)
