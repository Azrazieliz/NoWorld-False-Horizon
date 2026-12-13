"""Portable SQLite history query and production single-snapshot path."""
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence"


class WorldEventSingleSnapshot(unittest.TestCase):
    def test_paged_history_decodes_complete_rows_in_one_statement(self):
        page = (SOURCE / "OGSQLiteWorldStore.EventPages.cpp").read_text().split(
            "::ListWorldEventsPage(", 1)[1]
        self.assertIn("DecodeWorldEventRow(Statement, FOGEntityId(Guid), 1", page)
        self.assertNotIn("TryReadWorldEvent(", page)
        self.assertNotIn("TArray<FOGEntityId> Ids", page)
        query = re.search(r'TEXT\("(SELECT event_id, [^"]+)"\)', page).group(1)
        with sqlite3.connect(":memory:") as db:
            db.execute("CREATE TABLE world_events(event_id TEXT,event_type TEXT,world_tick INTEGER,"
                       "primary_entity_id TEXT,related_entities_json TEXT,payload_json TEXT,chronicle_eligible INTEGER)")
            db.executemany("INSERT INTO world_events VALUES (?,?,?,?,?,?,?)", [
                ("a", "saved", -5, None, "[]", '{"a":1}', 1),
                ("c", "saved", 4, None, "[]", '{"c":1}', 1),
                ("b", "saved", 4, None, "[]", '{"b":1}', 0),
            ])
            tail = " AND (world_tick < ? OR (world_tick = ? AND event_id < ?)) "
            order = "ORDER BY world_tick DESC, event_id DESC LIMIT ?;"
            rows = db.execute(query + tail + order, (4, 4, "c", 2)).fetchall()
            self.assertEqual([(row[0], row[2], row[5]) for row in rows],
                             [("b", 4, '{"b":1}'), ("a", -5, '{"a":1}')])

    def test_point_list_and_paged_history_share_exact_row_decoder(self):
        store = (SOURCE / "OGSQLiteWorldStore.cpp").read_text()
        point = store.split("::TryReadWorldEvent(", 1)[1]
        point, listing = point.split("::ListWorldEvents(", 1)
        self.assertIn("DecodeWorldEventRow(Statement, EventId, 0", point)
        self.assertIn("return ListWorldEventsPage(", listing)
