"""Portable SQLite tests of the actual canonical knowledge writer's chronology."""
import ast
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.World.cpp"


class KnowledgeFactChronologyTests(unittest.TestCase):
    def setUp(self):
        self.writer, self.reader = SOURCE.read_text().split("::UpsertKnowledgeFact(", 1)[1].split("::TryReadKnowledgeFact(", 1)
        sql = self.writer.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        self.sql = "".join(ast.literal_eval(s) for s in re.findall(r'"[^"\n]*"', sql))
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("""CREATE TABLE knowledge_facts(owner_entity_id TEXT, fact_key TEXT, subject_entity_id TEXT,
            value_json TEXT, learned_world_tick INTEGER, updated_world_tick INTEGER, belief_state TEXT,
            confidence_bps INTEGER, source_entity_id TEXT, source_event_id TEXT, evidence_world_tick INTEGER,
            language_context_content_id TEXT, PRIMARY KEY(owner_entity_id,fact_key,subject_entity_id))""")

    def record(self, learned, updated, event, evidence):
        return self.db.execute(self.sql, ("owner", "fact", "subject", "{}", learned, updated,
            "believed", 5000, "source", event, evidence, None)).rowcount

    def current(self):
        return self.db.execute("SELECT learned_world_tick, updated_world_tick, source_event_id, evidence_world_tick "
                               "FROM knowledge_facts").fetchone()

    def test_out_of_order_observation_cannot_replace_belief_or_provenance(self):
        self.assertEqual(self.record(10, 15, "new", 8), 1)
        self.assertEqual(self.record(9, 14, "stale", 9), 0)
        self.assertEqual(self.current(), (10, 15, "new", 8))
        self.assertEqual(self.record(15, 15, "same-tick", 11), 1)
        self.assertEqual(self.current(), (10, 15, "same-tick", 11))
        self.assertEqual(self.record(19, 20, "later", 17), 1)
        self.assertEqual(self.current(), (10, 20, "later", 17))

    def test_legacy_fractional_clock_cannot_be_aliased_into_valid_current_fact(self):
        self.db.execute("INSERT INTO knowledge_facts VALUES "
                        "('owner','fact','subject','{}',1.25,4,'believed',100,'source','original',NULL,NULL)")
        self.assertEqual(self.record(2, 5, "later", 2), 0)
        self.assertEqual(self.current(), (1.25, 4, "original", None))
        self.assertIn("Fact.UpdatedWorldTick < Fact.LearnedWorldTick", self.writer)
        self.assertIn("Fact.EvidenceWorldTick > Fact.UpdatedWorldTick", self.writer)
        self.assertIn("OGSQLiteExactInteger::InRange(Statement, 7, 0, UpdatedTick)", self.reader)

    def test_default_epoch_and_subjective_change_remain_valid(self):
        self.assertEqual(self.record(0, 0, "first", None), 1)
        self.assertEqual(self.current(), (0, 0, "first", None))
        result = self.db.execute(self.sql, ("owner", "fact", "subject", '{"disagrees":true}',
            0, 0, "disbelieved", 1200, "source", "contradiction", None, None))
        self.assertEqual(result.rowcount, 1)
        self.assertEqual(self.db.execute("SELECT belief_state, confidence_bps, value_json FROM knowledge_facts").fetchone(),
                         ("disbelieved", 1200, '{"disagrees":true}'))
