"""Run the actual SQLite Location parent mutation against all current migrations."""
from pathlib import Path
import json
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.World.cpp"


class WorldLocationTopologyTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        for path in sorted((ROOT / "Database/Migrations").glob("*.sql")):
            self.db.executescript(path.read_text(encoding="utf-8"))
        self.db.executemany("INSERT INTO entities(id,kind) VALUES(?,'location')",
                            ((i,) for i in ("root", "branch", "leaf", "other", "candidate")))
        self.db.executemany("INSERT INTO locations(location_entity_id,parent_location_entity_id,kind) VALUES(?,?,'room')",
                            (("root",None), ("branch","root"), ("leaf","branch"), ("other",None)))
        body = STORE.read_text(encoding="utf-8").split("bool FOGSQLiteWorldStore::UpsertLocation(", 1)[1]
        literals = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body, re.S).group(1)
        self.sql = "".join(json.loads(x) for x in re.findall(r'"(?:[^"\\]|\\.)*"', literals))

    def write(self, location, parent):
        self.db.execute(self.sql, (location, parent, "room", None, 1))
        return self.db.execute("SELECT changes()").fetchone()[0]

    def test_self_and_descendant_cannot_be_parents(self):
        self.assertEqual(self.write("candidate", "candidate"), 0)
        self.assertEqual(self.write("root", "leaf"), 0)
        self.assertEqual(self.db.execute("SELECT parent_location_entity_id FROM locations "
                                         "WHERE location_entity_id='root'").fetchone(), (None,))
        self.assertIsNone(self.db.execute("SELECT 1 FROM locations "
                                          "WHERE location_entity_id='candidate'").fetchone())

    def test_cannot_join_an_already_corrupt_parent_cycle(self):
        self.db.execute("UPDATE locations SET parent_location_entity_id='leaf' WHERE location_entity_id='root'")
        self.assertEqual(self.write("candidate", "leaf"), 0)

    def test_reparent_to_other_root_and_parentless_locations_work(self):
        self.assertEqual(self.write("branch", "other"), 1)
        self.assertEqual(self.write("candidate", None), 1)
        self.assertEqual(self.write("branch", "other"), 1)
        self.assertEqual(self.db.execute("SELECT parent_location_entity_id FROM locations "
                                         "WHERE location_entity_id='branch'").fetchone(), ("other",))

    def test_location_geometry_does_not_replace_an_existing_actor_or_domain_identity(self):
        src = STORE.read_text()
        writer = src.split("bool FOGSQLiteWorldStore::UpsertLocation(",1)[1]
        proof = writer.index('bEntityFound && EntityKind != TEXT("location")')
        self.assertLess(writer.index("BeginTransaction("), proof)
        self.assertLess(proof, writer.index("if (!UpsertEntity("))
        self.assertIn("return Fail", writer[proof:writer.index("if (!UpsertEntity(")])

    def test_physical_collection_cannot_debit_and_credit_same_wallet(self):
        gather = (STORE.parent.parent / "World/OGGatheringDispatch.cpp").read_text()
        offer = gather.split("::PreviewParty(",1)[1].split("::Start(",1)[0]
        self.assertIn("bGathering && !bPhysicalSource && Out.LocationId == Ruler", offer)
        settle = gather.split("::Resolve(",1)[1].split("::ReadOrders(",1)[0]
        self.assertLess(settle.index("Order.TargetEntityId == Order.OwnerEntityId"),
                        settle.index("Store.SetResourceBalance(Order.TargetEntityId"))
        self.assertLess(settle.index("Order.TargetEntityId == Order.OwnerEntityId"),
                        settle.index("Store.SetResourceBalance(Order.OwnerEntityId"))



if __name__ == "__main__":
    unittest.main()
