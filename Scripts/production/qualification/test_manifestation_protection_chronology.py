"""Exercise the actual Manifestation protection writer against stale commands."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.PackagesReports.cpp"


class ManifestationProtectionChronologyTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        for path in sorted((ROOT / "Database/Migrations").glob("*.sql")):
            self.db.executescript(path.read_text(encoding="utf-8"))
        self.db.executemany("INSERT INTO entities(id,kind,created_world_tick) VALUES(?,?,0)",
                            [("ruler", "ruler"), ("copy", "character_manifestation")])
        self.db.execute(
            "INSERT INTO character_manifestations(manifestation_entity_id, owning_ruler_entity_id, "
            "identity_content_id, active_version_content_id) VALUES('copy','ruler','char:id','char:version')")
        body = STORE.read_text(encoding="utf-8").split(
            "bool FOGSQLiteWorldStore::UpsertManifestationManagementMetadata(", 1)[1]
        definition = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body, re.S).group(1)
        self.upsert = "".join(json.loads(value) for value in re.findall(r'"(?:[^"\\]|\\.)*"', definition))

    def write(self, favorite, protected, locked, tick):
        self.db.execute(self.upsert, ("copy", favorite, protected, locked, tick, "{}"))
        return self.db.execute("SELECT changes()").fetchone()[0]

    def read(self):
        return self.db.execute("SELECT favorite, protected_state, locked_state, updated_world_tick "
                               "FROM manifestation_management_metadata").fetchone()

    def test_stale_command_cannot_clear_protection_but_current_commands_can(self):
        exact = 2 ** 53 + 1
        self.assertEqual(self.write(0, 1, 1, exact), 1)
        self.assertEqual(self.write(1, 0, 0, exact - 1), 0)
        self.assertEqual(self.read(), (0, 1, 1, exact))
        self.assertEqual(self.write(1, 1, 0, exact), 1)
        self.assertEqual(self.write(0, 0, 0, exact + 1), 1)
        self.assertEqual(self.read(), (0, 0, 0, exact + 1))


if __name__ == "__main__":
    unittest.main()
