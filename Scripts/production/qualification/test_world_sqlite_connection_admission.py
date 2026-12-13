"""SQLite connection guards and actual isolated backup snapshot behavior."""
from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.cpp"


class WorldSqliteConnectionAdmission(unittest.TestCase):
    def test_backup_copies_the_pinned_read_snapshot_not_later_writes(self):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "source.db"
            with closing(sqlite3.connect(path)) as writer:
                self.assertEqual(writer.execute("PRAGMA journal_mode=WAL").fetchone()[0], "wal")
                writer.execute("CREATE TABLE entities(id INTEGER PRIMARY KEY)")
                writer.execute("INSERT INTO entities VALUES(1)")
                writer.commit()
                reader = sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)
                target = sqlite3.connect(":memory:")
                try:
                    reader.execute("BEGIN")
                    self.assertEqual(reader.execute("SELECT id FROM entities").fetchall(), [(1,)])
                    writer.execute("INSERT INTO entities VALUES(2)")
                    writer.commit()
                    reader.backup(target)
                    self.assertEqual(target.execute("SELECT id FROM entities").fetchall(), [(1,)])
                    self.assertEqual(writer.execute("SELECT id FROM entities").fetchall(), [(1,), (2,)])
                finally:
                    reader.close()
                    target.close()

    def test_close_only_checkpoints_an_admitted_writable_connection(self):
        src = SOURCE.read_text()
        opening = src.split("::OpenInternal(", 1)[1].split("::TryReadDataVersion(", 1)[0]
        self.assertLess(opening.index("SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE"), opening.index("HasWorldFoundationTables(Database)"))
        self.assertLess(opening.index('SinglePragmaEquals(Database,"PRAGMA main.journal_mode;"'), opening.index("EnsureMigrationTable("))
        self.assertLess(opening.index("ApplyMigrations("), opening.index("bCanonicalWritableConnection=true"))
        closing = src.split("::Close()", 1)[1].split("::ExecuteSql(", 1)[0]
        self.assertLess(closing.index("bCanonicalWritableConnection && !bReadOnlyImage"), closing.index("Checkpoint(Error)"))
        self.assertNotIn("PRAGMA wal_checkpoint", closing)

    def test_restore_admits_same_read_connection_before_copy(self):
        src = SOURCE.read_text()
        guard = src.split("bool AdmitRestoreSource(", 1)[1].split("FOGSQLiteWorldStore::~", 1)[0]
        self.assertLess(guard.index('"BEGIN;"'), guard.index("HasWorldFoundationTables(Connection)"))
        self.assertIn("OGSQLiteMigrationLedger::TryReadVersion", guard)
        self.assertIn('SinglePragmaEquals(Connection,"PRAGMA integrity_check;"', guard)
        restore = src.split("::RestoreFrom(", 1)[1].split("::RunIntegrityCheck(", 1)[0]
        self.assertLess(restore.index("AdmitRestoreSource(BackupDatabase"), restore.index("sqlite3_backup_init("))
        self.assertLess(restore.index("sqlite3_backup_step("), restore.index("sqlite3_backup_finish("))
        self.assertIn("bReadOnlyImage || !bCanonicalWritableConnection", restore)
