"""Run the Territory writer's actual SQLite DML with its declared transaction scope.

The separately registered native fixture exercises the complete C++ writer.
This portable fixture reproduces the observed nested failure using production SQL.
"""
from pathlib import Path
import json
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence"


def writer(file, method):
    return (STORE / file).read_text(encoding="utf-8").split(
        f"bool FOGSQLiteWorldStore::{method}(", 1
    )[1].split("\nbool FOGSQLiteWorldStore::", 1)[0]


def statement(body):
    literals = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body, re.S).group(1)
    return "".join(json.loads(x) for x in re.findall(r'"(?:[^"\\]|\\.)*"', literals))


class TerritoryAuthorityAtomicityTests(unittest.TestCase):
    def test_second_main_failure_cannot_leak_entity_into_parent_commit(self):
        with sqlite3.connect(":memory:") as db:
            db.execute("PRAGMA foreign_keys=ON")
            for path in sorted((ROOT / "Database" / "Migrations").glob("*.sql")):
                db.executescript(path.read_text(encoding="utf-8"))
            territory = writer("OGSQLiteWorldStore.Territory.cpp", "UpsertTerritory")
            entity_sql = statement(writer("OGSQLiteWorldStore.cpp", "UpsertEntity"))
            territory_sql = statement(territory)
            db.executemany("INSERT INTO entities(id,kind) VALUES (?,?)",
                           (("ruler", "ruler"), ("home", "region"), ("elsewhere", "region"),
                            ("main", "territory"), ("holding", "territory")))
            db.executemany("INSERT INTO locations(location_entity_id,kind) VALUES (?,'region')",
                           (("home",), ("elsewhere",)))
            db.execute(territory_sql, ("main", "ruler", "home", 1, 0, "controlled", 0))
            db.execute(territory_sql, ("holding", "ruler", "elsewhere", 0, 0, "controlled", 0))
            db.commit()
            db.execute("BEGIN IMMEDIATE")
            db.execute(entity_sql, ("unrelated", "ruler", 2, "{}"))
            always_opens_frame = bool(re.search(r"if \(!BeginTransaction\(OutError\)\)", territory))
            for identifier in ("rejected", "holding"):
                if always_opens_frame:
                    db.execute("SAVEPOINT territory_write")
                try:
                    db.execute(entity_sql, (identifier, "territory", 2, "{}"))
                    db.execute(territory_sql, (identifier, "ruler", "elsewhere", 1, 0, "controlled", 2))
                except sqlite3.IntegrityError as error:
                    self.assertIn("UNIQUE", str(error))
                    if always_opens_frame:
                        db.execute("ROLLBACK TO territory_write")
                        db.execute("RELEASE territory_write")
                else:
                    self.fail("The second Main Territory was not rejected")
            db.commit()
            self.assertEqual(db.execute("SELECT id, revision FROM entities "
                                        "WHERE id IN ('rejected','holding','unrelated') ORDER BY id").fetchall(),
                             [("holding", 0), ("unrelated", 0)])
            self.assertEqual(db.execute("SELECT territory_entity_id,is_main FROM territories "
                                        "ORDER BY territory_entity_id").fetchall(),
                             [("holding", 0), ("main", 1)])

    def test_exact_owner_site_and_territory_must_exist_and_identity_cannot_be_substituted(self):
        with sqlite3.connect(":memory:") as db:
            db.execute("PRAGMA foreign_keys=ON")
            for path in sorted((ROOT / "Database" / "Migrations").glob("*.sql")):
                db.executescript(path.read_text(encoding="utf-8"))
            territory = writer("OGSQLiteWorldStore.Territory.cpp", "UpsertTerritory")
            sql = statement(territory)
            born = 2**53 + 1
            db.executemany("INSERT INTO entities(id,kind,created_world_tick) VALUES (?,?,?)",
                           (("ruler","ruler",born),("site","location",born+1),("holding","territory",born-1)))
            db.execute("INSERT INTO locations(location_entity_id,kind) VALUES ('site','region')")
            self.assertEqual(db.execute(sql, ("holding","ruler","site",0,0,"controlled",born-2)).rowcount,0)
            self.assertEqual(db.execute(sql, ("holding","ruler","site",0,0,"controlled",born)).rowcount,0)
            self.assertEqual(db.execute(sql, ("holding","ruler","site",0,0,"controlled",born+1)).rowcount,1)
            self.assertIn("bRootFound || Root.LatestGeometryWorldTick > CreatedWorldTick",territory)
            self.assertLess(territory.index('ExistingKind != TEXT("territory")'),territory.index("if (!UpsertEntity("))
            self.assertIn('bEntityFound ? ExistingState : TEXT("{}")',territory)



if __name__ == "__main__":
    unittest.main()
