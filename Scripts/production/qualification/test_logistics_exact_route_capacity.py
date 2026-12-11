"""Portable exact-capacity route writer/consumer custody checks."""
from decimal import Decimal
from pathlib import Path
import json
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
SRC = ROOT / "Source/OfflineGame/Private"


def sql_from(source, method):
    segment = source.read_text().split(f"::{method}(", 1)[1]
    sql = segment.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
    return "".join(json.loads(m.group()) for m in re.finditer(r'"(?:\\.|[^"\\])*"', sql))


class LogisticsExactRouteCapacityTests(unittest.TestCase):
    def test_exact_envelope_is_written_and_restored_before_merchant_comparison(self):
        src = (SRC / "Persistence/OGSQLiteWorldStore.StrategyExpansion.cpp").read_text()
        writer = src.split("::UpsertLogisticsRoute(", 1)[1].split("::TryReadLogisticsRoute(", 1)[0]
        self.assertIn("Route.Capacity.HasValidExactEncoding()", writer)
        self.assertLess(writer.index('EntityPayload->SetStringField(TEXT("route_capacity_exact")'),
                        writer.index("UpsertEntity("))
        reader = src.split("::TryReadLogisticsRoute(", 1)[1].split("::ListLogisticsRoutesByOwner(", 1)[0]
        self.assertLess(reader.index("OGSQLiteExactInteger::InRange(Statement, 7, MIN_int32, MAX_int32)"),
                        reader.index("sqlite3_column_int(Statement, 7)"))
        self.assertIn('EntityPayload->HasField(TEXT("route_capacity_exact"))', reader)
        self.assertIn("FOGLargeNumber::TryParseExactString(Exact,ExactCapacity)", reader)
        self.assertIn("ExactCapacity.Significand!=CapacitySig || ExactCapacity.Exponent10!=CapacityExp", reader)
        self.assertIn("OutRoute.Capacity=MoveTemp(ExactCapacity)", reader)
        merchant = (SRC / "Objects/OGMerchantRestock.cpp").read_text()
        self.assertLess(merchant.index("Store.TryReadLogisticsRoute"), merchant.index("Compare(NextLoad,Route.Capacity)"))

    def test_real_route_sql_retains_envelope_beside_compatible_columns(self):
        with sqlite3.connect(":memory:") as db:
            db.execute("PRAGMA foreign_keys=ON")
            for path in sorted((ROOT / "Database/Migrations").glob("*.sql")):
                db.executescript(path.read_text())
            common = SRC / "Persistence/OGSQLiteWorldStore.cpp"
            expansion = SRC / "Persistence/OGSQLiteWorldStore.StrategyExpansion.cpp"
            entity = sql_from(common, "UpsertEntity")
            write = sql_from(expansion, "UpsertLogisticsRoute")
            read = sql_from(expansion, "TryReadLogisticsRoute")
            db.executemany("INSERT INTO entities(id,kind) VALUES (?,?)",
                           [("owner","npc"),("origin","location"),("destination","location")])
            db.executemany("INSERT INTO locations(location_entity_id,kind) VALUES (?,'region')",
                           [("origin",),("destination",)])
            exact = "bd1;0:1;15:1"
            db.execute(entity, ("route","logistics_route",0,json.dumps({"route_capacity_exact":exact})))
            db.execute(write, ("route","owner","origin",None,"destination",None,"test:road",1,15,0,"open","{}",0))
            row = db.execute(read, ("route",)).fetchone()
            self.assertEqual(row[6:9], (1,15,0))
            self.assertEqual(json.loads(row[12])["route_capacity_exact"], exact)
            quantity = sum(Decimal(coefficient)*Decimal(10)**int(power)
                           for power,coefficient in (term.split(":") for term in exact.split(";")[1:]))
            self.assertLess(Decimal(row[6])*Decimal(10)**row[7], quantity)
