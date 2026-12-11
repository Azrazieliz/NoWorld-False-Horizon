"""Portable reproduction of a changed canonical source before activation's lock."""
from pathlib import Path
import sqlite3
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]


class OptionalActivationLockedSnapshot(unittest.TestCase):
    def test_external_cutoff_invalidates_the_prelock_read_stamp(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "world.db"
            first = sqlite3.connect(path, isolation_level=None)
            second = sqlite3.connect(path, isolation_level=None)
            try:
                first.execute("CREATE TABLE tracked(value INTEGER)")
                first.execute("INSERT INTO tracked VALUES(1)")
                local = first.total_changes
                old = first.execute("PRAGMA main.data_version").fetchone()
                second.execute("UPDATE tracked SET value=0")
                first.execute("BEGIN IMMEDIATE")
                self.assertNotEqual(first.execute("PRAGMA main.data_version").fetchone(), old)
                self.assertEqual(first.total_changes, local)
                self.assertEqual(first.execute("SELECT value FROM tracked").fetchone(), (0,))
                first.rollback()
            finally:
                second.close()
                first.close()

    def test_real_package_writer_compares_verified_snapshot_inside_lock(self):
        src = (ROOT / "Source/OfflineGame/Private/Runtime/OGOptionalPackageHost.cpp").read_text()
        body = src.split("bool FOGOptionalPackageHost::Acquire(", 1)[1].split(
            "bool FOGOptionalPackageHost::AcquirePublishedConsumer(", 1)[0]
        before = body.index("Store.BeginTransaction(Error)")
        inside = body.index("Store.TryGetActiveTransactionReadStamp(LockedSource)")
        after = body.index("Manager.ActivateVerifiedPackage(")
        self.assertLess(before, inside)
        self.assertLess(inside, after)
        for field in ("DatabaseEpoch", "DataVersion", "LocalChanges"):
            self.assertIn(f"LockedSource.{field}!=VerifiedSource.{field}", body[inside:after])
        self.assertIn("Store.RollbackTransaction(RollbackError)", body[inside:after])
