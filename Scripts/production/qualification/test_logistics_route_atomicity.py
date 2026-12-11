"""Reproduce the canonical Logistics route writer's nested FK failure in SQLite."""
from pathlib import Path
import re
import sqlite3
import unittest

from test_territory_authority_atomicity import statement, writer

ROOT = Path(__file__).resolve().parents[3]


class LogisticsRouteAtomicityTests(unittest.TestCase):
    def test_bad_endpoint_cannot_leak_new_entity_or_revision_into_parent(self):
        with sqlite3.connect(":memory:") as db:
            db.execute("PRAGMA foreign_keys=ON")
            for path in sorted((ROOT / "Database" / "Migrations").glob("*.sql")):
                db.executescript(path.read_text(encoding="utf-8"))
            route = writer("OGSQLiteWorldStore.StrategyExpansion.cpp", "UpsertLogisticsRoute")
            entity_sql = statement(writer("OGSQLiteWorldStore.cpp", "UpsertEntity"))
            route_sql = statement(route)
            for identifier, kind in (("owner","ruler"), ("home","region"), ("valid","logistics_route")):
                db.execute(entity_sql, (identifier, kind, 1, "{}"))
            db.execute("INSERT INTO locations(location_entity_id,kind) VALUES ('home','region')")
            db.execute(route_sql, ("valid","owner","home",None,"home",None,"test.travel",1,0,0,"open","{}",1))
            db.commit()
            db.execute("BEGIN IMMEDIATE")
            db.execute(entity_sql, ("unrelated","ruler",2,"{}"))
            local_frame = bool(re.search(r"if \(!BeginTransaction\(OutError\)\)", route))
            for identifier in ("rejected","valid"):
                if local_frame:
                    db.execute("SAVEPOINT route_write")
                db.execute(entity_sql, (identifier,"logistics_route",2,"{}"))
                with self.assertRaisesRegex(sqlite3.IntegrityError, "FOREIGN KEY"):
                    db.execute(route_sql, (identifier,"owner","home",None,"missing",None,
                                           "test.travel",1,0,0,"open","{}",2))
                if local_frame:
                    db.execute("ROLLBACK TO route_write")
                    db.execute("RELEASE route_write")
            db.commit()
            self.assertEqual(db.execute("SELECT id, revision FROM entities WHERE "
                                        "id IN ('valid','rejected','unrelated') ORDER BY id").fetchall(),
                             [("unrelated",0),("valid",0)])
            self.assertEqual(db.execute("SELECT route_entity_id,destination_location_entity_id "
                                        "FROM logistics_routes").fetchall(), [("valid","home")])

    def test_existing_typed_anchor_cannot_authorize_a_route_before_birth(self):
        with sqlite3.connect(":memory:") as db:
            db.execute("PRAGMA foreign_keys=ON")
            for path in sorted((ROOT / "Database" / "Migrations").glob("*.sql")):
                db.executescript(path.read_text(encoding="utf-8"))
            route = writer("OGSQLiteWorldStore.StrategyExpansion.cpp", "UpsertLogisticsRoute")
            route_sql = statement(route)
            entity_sql = statement(writer("OGSQLiteWorldStore.cpp", "UpsertEntity"))
            birth = 2**53 + 1
            for identifier, kind, tick in (("owner", "ruler", 1), ("future-owner", "ruler", birth),
                                           ("home", "region", 1), ("future", "region", birth),
                                           ("route", "logistics_route", 1)):
                db.execute(entity_sql, (identifier, kind, tick, "{}"))
            db.execute("INSERT INTO locations(location_entity_id,kind) VALUES ('home','region'),('future','region')")

            def save(owner, endpoint, tick):
                return db.execute(route_sql, ("route", owner, "home", None, endpoint, None,
                                              "test.travel", 1, 0, 0, "open", "{}", tick)).rowcount

            self.assertEqual(save("owner", "home", 2), 1)
            self.assertEqual(save("owner", "future", birth - 1), 0)
            self.assertEqual(save("future-owner", "home", birth - 1), 0)
            self.assertEqual(db.execute("SELECT destination_location_entity_id FROM logistics_routes").fetchone(),
                             ("home",))
            self.assertEqual(save("owner", "future", birth), 1)
        self.assertIn("sqlite3_changes(Database) == 1", route)

    def test_owner_is_stable_and_capability_guard_shares_route_publication_frame(self):
        with sqlite3.connect(":memory:") as db:
            db.execute("PRAGMA foreign_keys=ON")
            for path in sorted((ROOT / "Database" / "Migrations").glob("*.sql")):
                db.executescript(path.read_text(encoding="utf-8"))
            route = writer("OGSQLiteWorldStore.StrategyExpansion.cpp", "UpsertLogisticsRoute")
            route_sql = statement(route)
            entity_sql = statement(writer("OGSQLiteWorldStore.cpp", "UpsertEntity"))
            for identifier, kind in (("owner", "ruler"), ("rival", "ruler"), ("home", "region"),
                                     ("route", "logistics_route")):
                db.execute(entity_sql, (identifier, kind, 1, "{}"))
            db.execute("INSERT INTO locations(location_entity_id,kind) VALUES ('home','region')")

            def save(owner, capacity):
                return db.execute(route_sql, ("route", owner, "home", None, "home", None,
                                              "test.travel", capacity, 0, 0, "open", "{}", 2)).rowcount

            self.assertEqual(save("owner", 1), 1)
            self.assertEqual(save("rival", 2), 0)
            self.assertEqual(save("owner", 3), 1)
            self.assertEqual(db.execute("SELECT owner_entity_id,capacity_sig FROM logistics_routes").fetchone(),
                             ("owner", 3))
        service = (ROOT / "Source/OfflineGame/Private/World/OGCivilizationLogisticsService.cpp").read_text()
        service = service.split("bool FOGCivilizationLogisticsService::SaveLogisticsRoute(", 1)[1]
        self.assertLess(service.index("Store.BeginTransaction("), service.index("if (!CapabilityValidator("))
        self.assertLess(service.index("if (!CapabilityValidator("), service.index("Store.UpsertLogisticsRoute("))
        self.assertLess(service.index("Store.UpsertLogisticsRoute("), service.index("Store.CommitTransaction("))
        self.assertIn("Store.RollbackTransaction(", service)



if __name__ == "__main__":
    unittest.main()
