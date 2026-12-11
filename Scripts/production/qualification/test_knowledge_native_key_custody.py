"""Portable shared knowledge writer/point/list identity and exactness contracts."""
from pathlib import Path
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.World.cpp"


class KnowledgeNativeKeyCustodyTests(unittest.TestCase):
    def test_writer_and_point_read_resolve_same_native_fact_for_one_owner_subject(self):
        src = SOURCE.read_text()
        helper = src.split("bool ResolveKnowledgeFactStorageKey(", 1)[1]
        self.assertIn("SELECT fact_key FROM knowledge_facts WHERE owner_entity_id=? AND subject_entity_id=?", helper)
        self.assertIn("FName(*Stored)==FactKey", helper)
        self.assertIn("if (bMatched)", helper)
        writer = src.split("::UpsertKnowledgeFact(", 1)[1].split("::TryReadKnowledgeFact(", 1)[0]
        self.assertLess(writer.index("BeginTransaction("), writer.index("ResolveKnowledgeFactStorageKey("))
        self.assertIn("StorageKey)", writer)
        self.assertIn("RollbackTransaction", writer)
        point = src.split("::TryReadKnowledgeFact(", 1)[1].split("::ReadKnowledgeFactByStorageKey(", 1)[0]
        self.assertIn("ResolveKnowledgeFactStorageKey(", point)

    def test_owner_list_reads_exact_retained_keys_once_and_refuses_duplicate_native_names(self):
        src = SOURCE.read_text()
        listing = src.split("::ListKnowledgeFactsByOwner(", 1)[1]
        self.assertIn("Seen.FindOrAdd(SubjectId)", listing)
        self.assertIn("SubjectKeys.Contains(FactKey)", listing)
        self.assertIn("ReadKnowledgeFactByStorageKey(", listing)
        self.assertNotIn("TryReadKnowledgeFact(", listing)

    def test_fractional_confidence_is_representable_in_legacy_sql_but_not_authoritative(self):
        with sqlite3.connect(":memory:") as db:
            for path in sorted((ROOT / "Database/Migrations").glob("*.sql")):
                db.executescript(path.read_text())
            db.execute("INSERT INTO entities(id,kind) VALUES ('witness','npc')")
            db.execute("INSERT INTO knowledge_facts(owner_entity_id,fact_key,learned_world_tick,updated_world_tick,confidence_bps)"
                       " VALUES ('witness','opaque_key',0,1,9000.5)")
            self.assertEqual(db.execute("SELECT typeof(confidence_bps) FROM knowledge_facts").fetchone(), ("real",))
        reader = SOURCE.read_text().split("::ReadKnowledgeFactByStorageKey(", 1)[1].split("::ListKnowledgeFactsByOwner(", 1)[0]
        self.assertLess(reader.index("OGSQLiteExactInteger::InRange(Statement, 4, 0, 10000)"),
                        reader.index("sqlite3_column_int("))
