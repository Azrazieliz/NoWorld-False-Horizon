"""Portable SQLite and call-path checks for the existing World entry boundary."""
from pathlib import Path
import sqlite3
import unittest

CORE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Runtime/OGGameCoreSubsystem.cpp"
)


class ExistingWorldEntryValidation(unittest.TestCase):
    def test_existing_world_cannot_activate_runtime_with_invalid_application_state(self):
        startup = CORE.read_text().split("::Initialize(FSubsystemCollectionBase&", 1)[1]
        startup = startup.split("int64 CanonicalUtcMilliseconds", 1)[0]
        self.assertIn("bExistingDatabase && !WorldStore->RunApplicationValidation", startup)
        refusal = startup.split("!WorldStore->RunApplicationValidation", 1)[1]
        self.assertLess(refusal.index("WorldStore.Reset();"), refusal.index("InitializeCanonicalClock("))
        self.assertLess(refusal.index("return;"), refusal.index("InitializeCanonicalClock("))

    def test_sqlite_integrity_alone_does_not_establish_world_application_validity(self):
        with sqlite3.connect(":memory:") as db:
            db.executescript("CREATE TABLE entities(id INTEGER PRIMARY KEY); "
                             "CREATE TABLE world_events(actor REFERENCES entities(id)); "
                             "INSERT INTO world_events VALUES(999);")
            self.assertEqual(db.execute("PRAGMA integrity_check").fetchone(), ("ok",))
            self.assertEqual(db.execute("PRAGMA foreign_key_check").fetchone(),
                             ("world_events", 1, "entities", 0))
