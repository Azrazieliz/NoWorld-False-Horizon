"""Portable SQLite tests against the actual language UPSERT source statement."""
import ast
from pathlib import Path
import re
import sqlite3
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.CharacterKnowledge.cpp").read_text()


class LanguageExactObservationSql(unittest.TestCase):
    def test_exact_native_statement_preserves_causal_language_observation(self):
        write = SOURCE.split("bool FOGSQLiteWorldStore::UpsertEntityLanguage(", 1)[1]
        statement = write.split("const char* Sql =", 1)[1].split('";', 1)[0] + '"'
        sql = "".join(ast.literal_eval(s) for s in re.findall(r'"[^"\n]*"', statement))
        db = sqlite3.connect(":memory:")
        db.execute("""CREATE TABLE entity_languages(entity_id TEXT, language_content_id TEXT,
                spoken_proficiency_bps INTEGER, written_proficiency_bps INTEGER,state_json TEXT,
                PRIMARY KEY(entity_id,language_content_id))""")
        def update(tick, spoken):
            state = '{}' if tick is None else '{"language_observed_world_tick_exact":"' + str(tick) + '"}'
            return db.execute(sql, ("body", "language", spoken, 0, state)).rowcount
        self.assertEqual(update(None, 1000), 1)
        self.assertEqual(update(9007199254740993, 2000), 1)
        self.assertEqual(update(9007199254740992, 3000), 0)
        self.assertEqual(update(None, 3000), 0)
        self.assertEqual(update(9007199254740993, 4000), 1)
        self.assertEqual(db.execute("SELECT spoken_proficiency_bps FROM entity_languages").fetchone()[0], 4000)
