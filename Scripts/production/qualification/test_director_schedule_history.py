"""Exercise the actual canonical Director schedule upsert and migration DDL."""
from pathlib import Path
import json
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Director.cpp"

class DirectorScheduleHistoryTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        for path in sorted((ROOT / "Database/Migrations").glob("*.sql")):
            self.db.executescript(path.read_text(encoding="utf-8"))
        self.db.execute("INSERT INTO entities(id,kind,created_world_tick) VALUES ('schedule','world_director_schedule',100)")
        body = STORE.read_text(encoding="utf-8").split("bool FOGSQLiteWorldStore::UpsertWorldDirectorSchedule(", 1)[1]
        literals = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body, re.S).group(1)
        self.sql = "".join(json.loads(x) for x in re.findall(r'"(?:[^"\\]|\\.)*"', literals))
        self.start = ("schedule","event","template","scheduled",100,120,180,42,"{}")
        self.assertEqual(self.write(self.start), 1)

    def write(self, row):
        self.db.execute(self.sql, row)
        return self.db.execute("SELECT changes()").fetchone()[0]

    def modified(self, row, **fields):
        keys = ("id","content","template","status","eligible","due","latest","seed","provenance")
        candidate = list(row)
        for key,value in fields.items():
            candidate[keys.index(key)] = value
        return tuple(candidate)

    def test_authored_identity_bounds_and_seed_are_immutable(self):
        for changed in (dict(content="another"),dict(template=None),dict(eligible=90),dict(latest=190),dict(seed=43),dict(due=119)):
            self.assertEqual(self.write(self.modified(self.start, **changed)),0)
        self.assertEqual(self.db.execute("SELECT * FROM world_director_schedule").fetchone(), self.start)
        self.assertEqual(self.write(self.modified(self.start, due=150, provenance='{"audit_reason":"delay"}')),1)

    def test_committed_lifecycle_and_receipt_inputs_are_immutable(self):
        self.assertEqual(self.write(self.modified(self.start,status="completed")),0)
        active = self.modified(self.start,status="active")
        self.assertEqual(self.write(active),1)
        for changed in (dict(status="scheduled"),dict(due=140),dict(provenance='{"rewritten":true}')):
            self.assertEqual(self.write(self.modified(active, **changed)),0)
        complete = self.modified(active,status="completed")
        self.assertEqual(self.write(complete),1)
        self.assertEqual(self.write(active),0)
        self.assertEqual(self.db.execute("SELECT * FROM world_director_schedule").fetchone(), complete)

if __name__ == "__main__":
    unittest.main()
