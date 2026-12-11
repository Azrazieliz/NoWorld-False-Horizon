"""Portable SQLite evidence for an independent connection changing World data."""
from pathlib import Path
import sqlite3
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class WorldSqliteExternalReadEpoch(unittest.TestCase):
    def test_external_commit_changes_receipt_without_local_mutation(self):
        with tempfile.TemporaryDirectory() as work:
            world = Path(work) / "database.db"
            with sqlite3.connect(world) as reader, sqlite3.connect(world) as writer:
                reader.execute("PRAGMA journal_mode=WAL")
                reader.execute("CREATE TABLE state(value INTEGER)")
                reader.commit()
                local = reader.total_changes
                before = reader.execute("PRAGMA main.data_version;").fetchone()
                writer.execute("INSERT INTO state VALUES(1)")
                writer.commit()
                self.assertEqual(reader.total_changes, local)
                self.assertNotEqual(reader.execute("PRAGMA main.data_version;").fetchone(), before)

    def test_world_receipt_and_setup_witness_include_sqlite_data_version(self):
        store = (SOURCE / "Private/Persistence/OGSQLiteWorldStore.cpp").read_text()
        header = (SOURCE / "Public/Persistence/OGWorldStore.h").read_text()
        core = (SOURCE / "Private/Runtime/OGGameCoreSubsystem.cpp").read_text()
        self.assertIn('"PRAGMA main.data_version;"', store)
        self.assertEqual(store.count("!TryReadDataVersion(Out.DataVersion)"), 2)
        self.assertIn("DataVersion==Other.DataVersion", header)
        self.assertIn("Published.DataVersion==Transaction.DataVersion", core)
