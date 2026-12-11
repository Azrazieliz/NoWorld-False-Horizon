"""Portable regressions for shared pity/guarantee carry and exact chronology."""
from pathlib import Path
import json
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Gacha.cpp"


class GachaPityCategoryCustodyTests(unittest.TestCase):
    def test_real_writer_refuses_past_progress_or_same_ordinal_rewrite(self):
        src = SOURCE.read_text().split("::UpsertGachaState(", 1)[1]
        sql = src.split("const char* Sql =", 1)[1].split("sqlite3_prepare_v2", 1)[0]
        sql = "".join(json.loads(m.group()) for m in re.finditer(r'"(?:\\.|[^"\\])*"', sql))
        with sqlite3.connect(":memory:") as db:
            db.execute("PRAGMA foreign_keys=ON")
            for path in sorted((ROOT / "Database/Migrations").glob("*.sql")):
                db.executescript(path.read_text())
            db.execute("INSERT INTO entities(id,kind) VALUES ('owner','ruler')")
            def write(pity, guarantee, total, tick):
                return db.execute(sql, ("owner","Limited",pity,guarantee,total,tick)).rowcount
            self.assertEqual(write(52,1,100,9007199254740993), 1)
            self.assertEqual(write(0,0,101,9007199254740992), 0)
            self.assertEqual(write(0,0,99,9007199254740994), 0)
            self.assertEqual(write(0,0,100,9007199254740993), 0)
            self.assertEqual(write(52,1,100,9007199254740993), 1)
            self.assertEqual(write(0,0,101,9007199254740993), 1)
            self.assertEqual(db.execute("SELECT pity_category,total_pulls,featured_guaranteed FROM gacha_states").fetchone(),
                             ("Limited",101,0))

    def test_both_apis_use_legacy_spelling_matching_native_fname_identity(self):
        src = SOURCE.read_text()
        helper = src.split("bool ResolvePityCategoryStorageKey(", 1)[1].split("::UpsertGachaState(", 1)[0]
        self.assertIn("FName(*Stored)==Category", helper)
        self.assertIn("if (bMatched)", helper)
        self.assertIn("cannot combine ambiguous", helper)
        for signature in ("::UpsertGachaState(", "::TryReadGachaState("):
            method = src.split(signature, 1)[1].split("\nbool FOGSQLiteWorldStore::", 1)[0]
            self.assertIn("ResolvePityCategoryStorageKey(Database", method)
            self.assertIn("BindGachaText(Statement, 2, StorageKey)", method)
        writer = src.split("::UpsertGachaState(", 1)[1].split("::TryReadGachaState(", 1)[0]
        self.assertLess(writer.index("BeginTransaction("), writer.index("ResolvePityCategoryStorageKey("))
