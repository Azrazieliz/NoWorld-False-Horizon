"""Portable qualification of exact saved Time Domain projection revisions."""
from pathlib import Path
import json
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
MIGRATIONS = ROOT / "Database/Migrations"
STORE = ROOT / "Source/OfflineGame/Private/Persistence"


def source_sql(source, start, name="Sql"):
    method = source.split(start, 1)[1]
    sql = method.split(f"const char* {name} =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
    return "".join(json.loads(m.group()) for m in re.finditer(r'"(?:\\.|[^"\\])*"', sql))


class TimeDomainMappingHistoryTests(unittest.TestCase):
    def test_existing_world_captures_current_mapping_without_inventing_its_past(self):
        with sqlite3.connect(":memory:") as db:
            db.execute("PRAGMA foreign_keys=ON")
            for path in sorted(MIGRATIONS.glob("*.sql")):
                if not path.name.startswith("0018"):
                    db.executescript(path.read_text())
            db.execute("INSERT INTO entities(id,kind,state_json) VALUES "
                       "('c10c0400-f001-4000-8a10-000000000001','runtime.canonical_clock','{\"world_tick\":\"9007199254740993\"}'),"
                       "('legacy','time_domain','{}')")
            db.execute("INSERT INTO time_domains(time_domain_entity_id,rate_numerator,rate_denominator,local_epoch_tick) "
                       "VALUES ('legacy',1,3,-7)")
            ddl = (MIGRATIONS / "0018_time_domain_mapping_history.sql").read_text()
            db.executescript(ddl)
            source = (STORE / "OGSQLiteWorldStore.RealityTime.cpp").read_text()
            transform = source.split("::MigrateTimeDomainMapping0018(", 1)[1]
            self.assertIn("Tick!=LexToString(Frontier)", transform)
            self.assertIn("FOGCanonicalClockRuntime::ClockEntityId()", transform)
            self.assertEqual(db.execute("SELECT COUNT(*) FROM time_domain_mapping_history").fetchone(), (0,))
            value = json.loads(db.execute("SELECT state_json FROM entities WHERE kind='runtime.canonical_clock'")
                               .fetchone()[0])["world_tick"]
            self.assertEqual(str(int(value)), value)
            db.execute(source_sql(source, "::MigrateTimeDomainMapping0018("), (int(value),))
            self.assertEqual(db.execute("SELECT effective_world_tick,rate_numerator,rate_denominator,local_epoch_tick "
                                        "FROM time_domain_mapping_history").fetchall(),
                             [(9007199254740993,1,3,-7)])
            self.assertEqual(db.execute("PRAGMA foreign_key_check").fetchall(), [])

    def test_calendar_span_reloads_changed_ancestor_mappings_and_checks_boundaries(self):
        service = (ROOT / "Source/OfflineGame/Private/World/OGWorldTimeService.cpp").read_text()
        body = service.split("::HasCalendarDuration(", 1)[1]
        for marker in ("BuildHistoricalDomainChain", "TryReadNextTimeDomainMappingTick",
                       "BoundaryLocal!=ReopenedLocal", "Reopened.Last().CalendarId!=CalendarId"):
            self.assertIn(marker, body)

    def test_exact_writer_and_historical_read_preserve_signed_epochs_across_two_revisions(self):
        with sqlite3.connect(":memory:") as db:
            db.execute("PRAGMA foreign_keys=ON")
            for path in sorted(MIGRATIONS.glob("*.sql")):
                db.executescript(path.read_text())
            source = (STORE / "OGSQLiteWorldStore.RealityTime.cpp").read_text()
            write = source_sql(source, "::UpsertTimeDomain(")
            history = source_sql(source, "::UpsertTimeDomain(", "MappingSql")
            at = source_sql(source, "::TryReadTimeDomainMappingAt(")
            db.executemany("INSERT INTO entities(id,kind) VALUES (?,'time_domain')", [("parent",), ("child",)])
            exact = 9007199254740993
            def save(entity, parent, rate, local, tick):
                changed = db.execute(write, (entity,parent,rate,1,0,local,None,"{}",tick)).rowcount
                if changed == -1: # CTE INSERT accounting depends on Python sqlite version.
                    changed = db.execute("SELECT changes()").fetchone()[0]
                if changed:
                    db.execute(history, (entity,tick))
                return changed
            self.assertEqual(save("parent",None,1,-1,exact), 1)
            self.assertEqual(save("child","parent",3,-7,exact), 1)
            self.assertEqual(save("parent",None,2,-1,exact+2), 1)
            self.assertEqual(save("parent",None,3,-2,exact+2), 1)  # same tick latest observation
            self.assertEqual(save("parent",None,4,-3,exact+1), 0)  # no backdating
            self.assertEqual(db.execute(at, ("parent",exact-1)).fetchone()[6], exact)
            self.assertEqual(db.execute(at, ("parent",exact+1)).fetchone()[1:5], (1,1,0,-1))
            self.assertEqual(db.execute(at, ("parent",exact+2)).fetchone()[1:5], (3,1,0,-2))
            self.assertEqual(db.execute(at, ("child",exact+2)).fetchone()[:5], ("parent",3,1,0,-7))
