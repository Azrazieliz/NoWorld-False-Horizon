"""Exercise the actual faction link statement against canonical migration DDL."""
from pathlib import Path
import json
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Strategy.cpp"
ALLIANCE, SUPPORT, SUBORDINATION = range(3)


class FactionSubordinationDagTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        for path in sorted((ROOT / "Database/Migrations").glob("*.sql")):
            self.db.executescript(path.read_text(encoding="utf-8"))
        self.db.executemany("INSERT INTO entities(id,kind) VALUES(?,'faction')",
                            ((i,) for i in ("a", "b", "c")))
        self.db.executemany("INSERT INTO factions(faction_entity_id,kind) VALUES(?,'core:faction')",
                            ((i,) for i in ("a", "b", "c")))
        body = STORE.read_text(encoding="utf-8").split("bool FOGSQLiteWorldStore::UpsertFactionLink(", 1)[1]
        literals = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body, re.S).group(1)
        self.sql = "".join(json.loads(x) for x in re.findall(r'"(?:[^"\\]|\\.)*"', literals))

    def write(self, source, target, kind=SUBORDINATION, active=1, tick=10):
        self.db.execute(self.sql, (source,target,kind,active,tick))
        return self.db.execute("SELECT changes()").fetchone()[0]

    def test_active_subordination_cannot_close_indirect_cycle(self):
        self.assertEqual(self.write("a", "b"), 1)
        self.assertEqual(self.write("b", "c"), 1)
        self.assertEqual(self.write("c", "a"), 0)
        self.assertEqual(self.write("c", "a", active=0), 1)
        self.assertEqual(self.write("c", "a", tick=11), 0)
        self.assertEqual(self.db.execute("SELECT active,updated_world_tick FROM faction_links "
                                         "WHERE source_faction_entity_id='c' AND target_faction_entity_id='a' "
                                         "AND link_type=2").fetchone(), (0,10))
        self.assertEqual(self.write("b", "c", active=0, tick=12), 1)
        self.assertEqual(self.write("c", "a", tick=13), 1)

    def test_support_and_alliances_are_not_authority_hierarchy(self):
        self.assertEqual(self.write("a", "b"), 1)
        self.assertEqual(self.write("b", "c"), 1)
        self.assertEqual(self.write("c", "a", kind=SUPPORT), 1)
        self.assertEqual(self.write("a", "c", kind=SUPPORT), 1)
        self.assertEqual(self.write("a", "c", kind=ALLIANCE), 1)
        self.assertEqual(self.write("a", "b"), 1)

    def test_all_live_link_types_keep_the_latest_retained_tick(self):
        for kind in (ALLIANCE, SUPPORT, SUBORDINATION):
            with self.subTest(kind=kind):
                self.assertEqual(self.write("a", "b", kind, active=1, tick=-1), 0)
                self.assertEqual(self.write("a", "b", kind, active=1, tick=20), 1)
                self.assertEqual(self.write("a", "b", kind, active=0, tick=19), 0)
                self.assertEqual(self.db.execute("SELECT active,updated_world_tick FROM faction_links "
                                                 "WHERE source_faction_entity_id='a' AND target_faction_entity_id='b' "
                                                 "AND link_type=?", (kind,)).fetchone(), (1,20))
                self.assertEqual(self.write("a", "b", kind, active=0, tick=20), 1)
                self.assertEqual(self.write("a", "b", kind, active=1, tick=19), 0)
                self.assertEqual(self.write("a", "b", kind, active=1, tick=21), 1)

    def test_deactivation_can_repair_a_legacy_active_cycle(self):
        self.db.executemany("INSERT INTO faction_links VALUES(?,?,2,1,1)", (("a","b"),("b","a")))
        self.assertEqual(self.write("b", "a"), 0)
        self.assertEqual(self.write("b", "a", active=0), 1)
        self.assertEqual(self.write("a", "b"), 1)


if __name__ == "__main__":
    unittest.main()
