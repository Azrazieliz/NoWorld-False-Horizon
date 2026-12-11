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
        self.assertEqual(self.write(self.start, lifecycle_authority=True), 1)

    def write(self, row, retiming_proof=False, lifecycle_authority=False):
        self.db.execute(self.sql, (*row, int(retiming_proof), int(lifecycle_authority)))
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
        self.assertEqual(self.write(self.modified(self.start, due=150), retiming_proof=True),1)

    def test_pending_raw_update_cannot_strip_execution_or_retime_without_receipt(self):
        changed = self.modified(self.start, due=150)
        self.assertEqual(self.write(changed), 0)
        self.assertEqual(self.write(self.modified(self.start, provenance='{"forged":true}')), 0)
        source = STORE.read_text().split("bool FOGSQLiteWorldStore::UpsertWorldDirectorSchedule(", 1)[1]
        self.assertIn("TryReadWorldEvent(DelayReceiptId", source)
        self.assertIn("Receipt.PrimaryEntity != Schedule.ScheduleId", source)
        self.assertEqual(self.write(self.modified(changed, provenance='{"forged":true}'), retiming_proof=True), 0)
        self.assertEqual(self.write(changed, retiming_proof=True), 1)

    def test_committed_lifecycle_and_receipt_inputs_are_immutable(self):
        self.assertEqual(self.write(self.modified(self.start,status="completed")),0)
        active = self.modified(self.start,status="active")
        self.assertEqual(self.write(active, lifecycle_authority=True),1)
        for changed in (dict(status="scheduled"),dict(due=140),dict(provenance='{"rewritten":true}')):
            self.assertEqual(self.write(self.modified(active, **changed)),0)
        complete = self.modified(active,status="completed")
        self.assertEqual(self.write(complete),0)
        self.assertEqual(self.write(complete, lifecycle_authority=True),1)
        self.assertEqual(self.write(active),0)
        self.assertEqual(self.db.execute("SELECT * FROM world_director_schedule").fetchone(), complete)


    def test_raw_writer_cannot_activate_complete_or_create_lifecycle(self):
        for state in ("active", "completed"):
            self.assertEqual(self.write(self.modified(self.start, status=state)), 0)
            self.db.execute("INSERT OR IGNORE INTO entities(id,kind,created_world_tick) VALUES "
                            "('orphan','world_director_schedule',100)")
            self.assertEqual(self.write(self.modified(self.start, id="orphan", status=state)), 0)
            self.assertEqual(self.write(self.modified(self.start, id="orphan", status=state),
                                        lifecycle_authority=True), 0)
        self.assertEqual(self.db.execute("SELECT status FROM world_director_schedule").fetchall(),
                         [("scheduled",)])

    def test_raw_writer_cannot_mint_schedule_or_pin_first_eligibility(self):
        self.db.execute("INSERT INTO entities(id,kind,created_world_tick) "
                        "VALUES ('forged','world_director_schedule',100)")
        self.assertEqual(self.write(self.modified(self.start, id="forged")), 0)
        self.assertEqual(self.write(self.modified(self.start, id="forged"), lifecycle_authority=True), 1)
        write = self.unlock_writer()
        self.assertEqual(write("eligible", eligible=180), 0)
        self.assertEqual(write("sealed"), 1)
        self.assertEqual(write("eligible", eligible=180), 0)
        self.assertEqual(write("eligible", eligible=100, authority=True), 1)
        self.assertEqual(write("eligible", eligible=100), 1)  # exact legacy replay
        self.assertEqual(write("eligible", eligible=180), 0)

    def unlock_writer(self):
        body = STORE.read_text(encoding="utf-8").split("bool FOGSQLiteWorldStore::UpsertContentUnlockState(", 1)[1]
        literals = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body, re.S).group(1)
        sql = "".join(json.loads(x) for x in re.findall(r'"(?:[^"\\]|\\.)*"', literals))
        def write(state, eligible=None, released=None, authority=False):
            self.db.execute(sql, ("core:sealed_event", state, eligible, released, "{}", int(authority)))
            return self.db.execute("SELECT changes()").fetchone()[0]
        return write

    def test_raw_release_cannot_poison_first_release_timestamp(self):
        write = self.unlock_writer()
        self.assertEqual(write("eligible", eligible=100, authority=True), 1)
        self.assertEqual(write("released", eligible=100, released=159), 0)
        self.assertEqual(self.db.execute("SELECT state,released_world_tick FROM content_unlock_state").fetchone(),
                         ("eligible", None))

    def test_release_history_is_monotonic_and_exact(self):
        write = self.unlock_writer()
        self.assertEqual(write("sealed"), 1)
        self.assertEqual(write("eligible", eligible=100, authority=True), 1)
        self.assertEqual(write("released", eligible=100, released=159, authority=True), 1)
        self.assertEqual(write("released", eligible=100, released=159), 1)
        for args in (("sealed",), ("eligible", 100), ("released", 110, 159), ("released", 100, 160)):
            with self.subTest(args=args):
                self.assertEqual(write(*args), 0)
        self.assertEqual(
            self.db.execute("SELECT state,eligible_world_tick,released_world_tick FROM content_unlock_state").fetchone(),
            ("released", 100, 159),
        )

    def test_unlock_states_require_correct_tick_evidence(self):
        write = self.unlock_writer()
        for args in (("unknown",), ("sealed", 100), ("eligible",), ("eligible", 100, 159), ("released", 100), ("released", 100, 99)):
            with self.subTest(args=args):
                self.assertEqual(write(*args), 0)
        self.assertEqual(write("released", 100, 159, authority=True), 0)
        self.assertEqual(write("eligible", 100, authority=True), 1)
        self.assertEqual(write("sealed"), 0)
        self.assertEqual(write("released", 100, 159, authority=True), 1)


    def test_existing_mixed_case_eligibility_stays_usable(self):
        write = self.unlock_writer()
        self.db.execute(
            "INSERT INTO content_unlock_state VALUES ('core:sealed_event','Eligible',100,NULL,'{}')"
        )
        self.assertEqual(write("released", 100, 159, authority=True), 1)
        self.assertEqual(write("eligible", 100), 0)

    def test_legacy_released_without_tick_is_not_backfilled_by_a_rerun(self):
        write = self.unlock_writer()
        self.db.execute(
            "INSERT INTO content_unlock_state VALUES ('core:sealed_event','Released',100,NULL,'{}')"
        )
        self.assertEqual(write("released", 100, 159, authority=True), 0)
        self.assertEqual(self.db.execute("SELECT released_world_tick FROM content_unlock_state").fetchone(), (None,))


    def test_imported_fractional_or_text_release_is_not_exact_tick_evidence(self):
        for invalid in ("not-a-world-tick", 159.5):
            self.db.execute(
                "INSERT OR REPLACE INTO content_unlock_state VALUES ('core:sealed_event','released',100,?,'{}')",
                (invalid,),
            )
            self.assertNotEqual(
                self.db.execute("SELECT typeof(released_world_tick) FROM content_unlock_state").fetchone()[0],
                "integer",
            )
        reader = STORE.read_text(encoding="utf-8").split("::TryReadContentUnlockState(", 1)[1]
        type_check = reader.index("ReleasedType!=SQLITE_NULL && ReleasedType!=SQLITE_INTEGER")
        self.assertLess(type_check, reader.index("OutUnlock.bHasReleasedWorldTick"))
        self.assertIn("EligibleType!=SQLITE_NULL && EligibleType!=SQLITE_INTEGER", reader)
        self.assertLess(type_check, reader.index("sqlite3_column_int64"))
        self.assertLess(reader.index("bOutFound = false;", type_check),
                        reader.index("OutUnlock.bHasReleasedWorldTick"))


    def test_equal_due_keys_are_stably_ordered_by_saved_registration(self):
        clock = (ROOT / "Source/OfflineGame/Private/Runtime/OGCanonicalClockRuntime.cpp").read_text(
            encoding="utf-8"
        )
        drain = clock.split("bool FOGCanonicalClockRuntime::DrainDueActions(", 1)[1]
        comparison = re.search(r"Ready\.(StableSort|Sort)\(.*?\n    \}\);", drain, re.S)
        self.assertIsNotNone(comparison)
        self.assertEqual(comparison.group(1), "StableSort",
                         "equal due/content/seed keys must retain persisted registry order")
        self.assertNotIn("ScheduleId", comparison.group(0))
        self.assertLess(drain.index("for (const auto& Action : DueActions)"),
                        drain.index("Ready.Add(Entry)"))
        load = clock.split("bool FOGCanonicalClockRuntime::LoadOrCreate(", 1)[1].split(
            "bool FOGCanonicalClockRuntime::PersistClockRecord(", 1
        )[0]
        self.assertLess(load.index("for (const auto& Value : *Actions)"), load.index("DueActions.Add(Action)"))
        persist = clock.split("bool FOGCanonicalClockRuntime::PersistClockRecord(", 1)[1].split(
            "bool FOGCanonicalClockRuntime::Save(", 1
        )[0]
        self.assertLess(persist.index("for (const FDueAction& Action : Actions)"),
                        persist.index('Object->SetArrayField(TEXT("due_actions"), Entries)'))


if __name__ == "__main__":
    unittest.main()
