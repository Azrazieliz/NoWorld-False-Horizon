"""Portable SQLite evidence for exact canonical Dispatch settlement inputs."""
from pathlib import Path
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Strategy.cpp"


def table(name):
    prefix = f"CREATE TABLE IF NOT EXISTS {name} ("
    migration = (ROOT / "Database/Migrations/0005_dispatch_faction_war.sql").read_text()
    return prefix + migration.split(prefix, 1)[1].split(";", 1)[0] + ";"


class DispatchExactSettlementReadTests(unittest.TestCase):
    def test_existing_sqlite_domains_admit_aliases_that_would_settle_early(self):
        with sqlite3.connect(":memory:") as db:
            db.executescript(table("dispatches") + table("dispatch_participants"))
            db.execute("INSERT INTO dispatches VALUES ('d','r',NULL,257,257,0,10.75,0,-12,'{}')")
            row = db.execute("SELECT typeof(resolve_world_tick), CAST(resolve_world_tick AS INTEGER), "
                             "dispatch_type & 255,status & 255,10 >= resolve_world_tick,resolution_seed "
                             "FROM dispatches").fetchone()
            self.assertEqual(row, ("real", 10, 1, 1, 0, -12))
            db.execute("INSERT INTO dispatch_participants VALUES ('d','a',0),('d','b',0),('d','c',1.25)")
            self.assertEqual(db.execute("SELECT ordinal,typeof(ordinal) FROM dispatch_participants "
                                        "ORDER BY ordinal,participant_entity_id").fetchall(),
                             [(0, "integer"), (0, "integer"), (1.25, "real")])

    def test_production_reader_cannot_narrow_before_proof_or_publish_ambiguous_order(self):
        s = SOURCE.read_text()
        writer = s.split("::UpsertDispatch(", 1)[1].split("::TryReadDispatch(", 1)[0]
        self.assertIn("EOGDispatchType::Other", writer)
        self.assertIn("EOGDispatchStatus::Cancelled", writer)
        self.assertIn("Dispatch.StartWorldTick < 0", writer)
        read = s.split("::TryReadDispatch(", 1)[1].split("::UpsertFaction(", 1)[0]
        header = read.split("bOutFound = true;", 1)[0]
        for exact in ("Statement, 2, 0, static_cast<int64>(EOGDispatchType::Other)",
                      "Statement, 3, 0, static_cast<int64>(EOGDispatchStatus::Cancelled)",
                      "Statement, 4, 0, MAX_int64", "Statement, 5, StartTick, MAX_int64",
                      "Statement, 6, 0, 10000", "Statement, 7, 0, 10000",
                      "Statement, 10, StartTick, MAX_int64", "OGSQLiteExactInteger::IsExact(Statement, 11)"):
            self.assertIn(exact, header)
        self.assertIn("SELECT participant_entity_id, ordinal", read)
        self.assertIn("OGSQLiteExactInteger::InRange(Participants, 1, ExpectedOrdinal, ExpectedOrdinal)", read)
