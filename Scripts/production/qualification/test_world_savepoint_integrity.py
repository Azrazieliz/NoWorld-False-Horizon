"""Reproduce SQLite implicit root rollback and guard canonical savepoint boundaries."""

from contextlib import closing
from pathlib import Path
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.cpp"
)


class WorldSavepointIntegrityTests(unittest.TestCase):
    def test_conflict_rollback_destroys_sqlite_root_and_all_child_frames(self):
        with closing(sqlite3.connect(":memory:", isolation_level=None)) as db:
            db.execute("CREATE TABLE state (id INTEGER PRIMARY KEY)")
            db.execute("BEGIN IMMEDIATE")
            db.execute("INSERT INTO state VALUES (1)")
            db.execute("SAVEPOINT og_world_tx_2")
            with self.assertRaises(sqlite3.IntegrityError):
                db.execute("INSERT OR ROLLBACK INTO state VALUES (1)")
            self.assertFalse(db.in_transaction)
            self.assertEqual(db.execute("SELECT id FROM state").fetchall(), [])

            # A stale logical frame cannot use a SAVEPOINT as a nested scope:
            # SQLite treats external START/RELEASE as a brand-new root commit.
            db.execute("SAVEPOINT og_world_tx_3")
            db.execute("INSERT INTO state VALUES (2)")
            db.execute("RELEASE SAVEPOINT og_world_tx_3")
            self.assertFalse(db.in_transaction)
            self.assertEqual(db.execute("SELECT id FROM state").fetchall(), [(2,)])

    def test_canonical_boundaries_do_not_reuse_or_publish_aborted_scope(self):
        source = SOURCE.read_text(encoding="utf-8")
        begin = source.split("::BeginTransaction(", 1)[1].split("::CommitTransaction(", 1)[0]
        commit = source.split("::CommitTransaction(", 1)[1].split("::RollbackTransaction(", 1)[0]
        rollback = source.split("::RollbackTransaction(", 1)[1].split("::UpsertEntity(", 1)[0]
        append = source.split("::AppendWorldEvent(", 1)[1].split("::TryReadWorldEvent(", 1)[0]
        self.assertLess(begin.index("sqlite3_get_autocommit"), begin.index("SAVEPOINT"))
        self.assertLess(commit.index("sqlite3_get_autocommit"), commit.index("Broadcast"))
        self.assertLess(append.index("sqlite3_get_autocommit"), append.index("INSERT INTO world_events"))
        self.assertLess(rollback.index("sqlite3_get_autocommit"), rollback.index("TransactionFrameIds.Reset()"))
        self.assertLess(rollback.index("ROLLBACK TO SAVEPOINT"), rollback.index("PendingCommittedEvents.SetNum"))
        self.assertLess(rollback.index("PendingCommittedEvents.SetNum"), rollback.index("RELEASE SAVEPOINT"))


if __name__ == "__main__":
    unittest.main()
