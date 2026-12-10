"""Source-only regression: exercise real SQLite storage classes and check the
native canonical readers preserve exact values before coercion. Native fixture
execution remains a separate qualification obligation.
"""
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
SRC = ROOT / "Source/OfflineGame"
STORE = SRC / "Private/Persistence"

class PersistentIntegerDomainTests(unittest.TestCase):
    def test_sqlite_integer_affinity_does_not_prove_exact_integer_storage(self):
        with sqlite3.connect(":memory:") as db:
            db.execute("CREATE TABLE sample(v INTEGER NOT NULL CHECK(v >= 0))")
            for value, storage in ((0, "integer"), ((1 << 63)-1, "integer"),
                                   (1.5, "real"), (float(1 << 63), "real"),
                                   ("not-an-integer", "text")):
                db.execute("DELETE FROM sample")
                db.execute("INSERT INTO sample VALUES(?)", (value,))
                observed = db.execute("SELECT v, typeof(v) FROM sample").fetchone()
                self.assertEqual(observed, (value, storage))

    def test_shared_reader_checks_storage_class_before_conversion(self):
        text = (STORE / "OGSQLiteExactInteger.h").read_text(encoding="utf-8")
        self.assertIn("sqlite3_column_type(Statement, Column) == SQLITE_INTEGER", text)
        self.assertLess(text.index("if (!IsExact(Statement, Column))"),
                        text.index("sqlite3_column_int64(Statement, Column)"))
        self.assertIn("Value >= Minimum && Value <= Maximum", text)

    def test_each_corrected_reader_uses_exact_storage_validation(self):
        checks = {
            "Gacha.cpp": ("TryReadGachaState", "InRange(Statement, 0, 0, MAX_int32)",
                           "InRange(Statement, 2, 0, MAX_int64)"),
            "Territory.cpp": ("TryReadResourceBalance", "InRange(Statement, 0, 0, MAX_int64)"),
            "Items.cpp": ("ListContainerContents", "InRange(Statement, 1, 1, MAX_int64)"),
            "RealityTime.cpp": ("TryReadTimeDomain", "InRange(Statement, 1, 1, MAX_int64)",
                                "InRange(Statement, 2, 1, MAX_int64)", "IsExact(Statement, 3)"),
            "DomainHeart.cpp": ("ListDomainCoreFusionsForResult", "InRange(Statement, 4, 0, MAX_int64)"),
        }
        for suffix, (method, *tokens) in checks.items():
            text = (STORE / ("OGSQLiteWorldStore." + suffix)).read_text(encoding="utf-8")
            body = text.split("bool FOGSQLiteWorldStore::" + method + "(", 1)[1]
            body = body.split("\nbool FOGSQLiteWorldStore::", 1)[0]
            for token in tokens:
                self.assertIn("OGSQLiteExactInteger::" + token, body, method)

    def test_fusion_ordinal_matches_sqlite_integer_width_and_checked_increment(self):
        h = (SRC / "Public/World/OGTerritoryStateRecords.h").read_text(encoding="utf-8")
        service = (SRC / "Private/World/OGDomainCoreService.cpp").read_text(encoding="utf-8")
        persistence = (STORE / "OGSQLiteWorldStore.DomainHeart.cpp").read_text(encoding="utf-8")
        self.assertIn("int64 SequenceOrdinal = 0;", h)
        self.assertIn("int64 SequenceOrdinal = 0;", service)
        self.assertLess(service.index("Prior.SequenceOrdinal == MAX_int64"),
                        service.index("Prior.SequenceOrdinal + 1"))
        self.assertRegex(persistence, r"sqlite3_bind_int64\(\s*Statement,\s*6,\s*Fusion.SequenceOrdinal\)")
        self.assertRegex(persistence, r"Fusion.SequenceOrdinal\s*=\s*sqlite3_column_int64\(")

if __name__ == "__main__":
    unittest.main()
