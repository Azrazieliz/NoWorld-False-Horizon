"""Portable SQLite file identity qualification against temporary images only."""
import ctypes
import ctypes.util
from pathlib import Path
import tempfile
import unittest
import _sqlite3

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.cpp"
)


class WorldSqliteFileIdentity(unittest.TestCase):
    def test_same_name_replacement_no_longer_owns_open_sqlite_handle(self):
        try:
            library = getattr(_sqlite3, "__file__", None) or ctypes.util.find_library("sqlite3")
            if not library:
                self.skipTest("Host SQLite shared library is unavailable")
            api = ctypes.CDLL(library)
            open_v2, control, close = api.sqlite3_open_v2, api.sqlite3_file_control, api.sqlite3_close
        except (AttributeError, OSError):
            self.skipTest("Host Python SQLite does not expose the C file-control API")
        open_v2.argtypes = [ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p), ctypes.c_int, ctypes.c_char_p]
        control.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int, ctypes.POINTER(ctypes.c_int)]
        close.argtypes = [ctypes.c_void_p]
        with tempfile.TemporaryDirectory() as work:
            world = Path(work) / "world.db"
            connection = ctypes.c_void_p()
            self.assertEqual(open_v2(str(world).encode(), ctypes.byref(connection), 6, None), 0)
            try:
                moved = ctypes.c_int()
                result = control(connection, b"main", 20, ctypes.byref(moved))
                if result == 12:
                    self.skipTest("Host SQLite VFS does not implement SQLITE_FCNTL_HAS_MOVED")
                self.assertEqual((result, moved.value), (0, 0))
                world.rename(Path(work) / "prior.db")
                world.touch()
                self.assertTrue(world.is_file())
                self.assertEqual(control(connection, b"main", 20, ctypes.byref(moved)), 0)
                self.assertEqual(moved.value, 1)
            finally:
                close(connection)

    def test_world_transaction_backup_and_checkpoint_require_opened_file_identity(self):
        src = SOURCE.read_text()
        self.assertIn('sqlite3_file_control(Database, "main", SQLITE_FCNTL_HAS_MOVED, &Moved)', src)
        for method, operation in {
            "BeginTransaction(FString&": 'ExecuteSql(TEXT("BEGIN IMMEDIATE;',
            "CommitTransaction(FString&": 'ExecuteSql(TEXT("COMMIT;',
            "BackupTo(const FString&": "sqlite3_backup_init(",
            "Checkpoint(FString&": "sqlite3_wal_checkpoint_v2(",
        }.items():
            body = src.split("::" + method, 1)[1]
            self.assertLess(body.index("!OwnsOpenedWorldFile(OutError)"), body.index(operation))
