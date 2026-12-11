"""Portable event-clock boundary and legacy keyset pagination coverage."""
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence"


class CanonicalEventClockTests(unittest.TestCase):
    def test_append_rejects_negative_tick_before_preparing_or_publishing(self):
        append = (SOURCE / "OGSQLiteWorldStore.cpp").read_text().split("::AppendWorldEvent(", 1)[1]
        append = append.split("::TryReadWorldEvent(", 1)[0]
        self.assertIn("Event.WorldTick < 0", append.split("sqlite3_prepare_v2", 1)[0])

    def test_legacy_signed_keyset_can_continue_without_rewriting_history(self):
        page = (SOURCE / "OGSQLiteWorldStore.EventPages.cpp").read_text()
        self.assertNotIn("Before.WorldTick < 0", page)
        cursor = re.search(r'Sql \+= TEXT\("(AND \(world_tick < \?[^"]*)"\);', page).group(1)
        order = re.search(r'Sql \+= TEXT\("(ORDER BY [^"]*)"\);', page).group(1)
        with sqlite3.connect(":memory:") as db:
            db.executescript(
                "CREATE TABLE world_events(event_id TEXT PRIMARY KEY, world_tick INTEGER);"
                "INSERT INTO world_events VALUES ('new',0),('legacy-c',-4),('legacy-b',-4),('legacy-a',-5);"
            )
            first = db.execute("SELECT event_id,world_tick FROM world_events WHERE 1=1 " + order, (2,)).fetchall()
            self.assertEqual(first, [("new", 0), ("legacy-c", -4)])
            event_id, tick = first[-1]
            next_page = db.execute(
                "SELECT event_id,world_tick FROM world_events WHERE 1=1 " + cursor + order,
                (tick, tick, event_id, 2),
            ).fetchall()
            self.assertEqual(next_page, [("legacy-b", -4), ("legacy-a", -5)])
