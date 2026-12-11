"""Portable source contract for recovery catalog schema metadata admission."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGRecoveryCatalogService.cpp"


class RecoveryCatalogSchemaTests(unittest.TestCase):
    def test_present_schema_must_be_exact_before_narrowing(self):
        reader = SOURCE.read_text().split("::LoadEntries(", 1)[1].split("::AddOrUpdateEntry(", 1)[0]
        cast = reader.index("static_cast<int32>(Schema)")
        validation = reader.index('Values.Find(TEXT("schema_version"))')
        self.assertLess(validation, cast)
        checks = reader[validation:cast]
        for branch in ("Type != EJson::Number", "TryGetNumber(Schema)", "!FMath::IsFinite(Schema)", "Schema < 0",
                       "Schema > MAX_int32", "FMath::TruncToDouble(Schema) != Schema",
                       "OutEntries.Reset()", "return false"):
            self.assertIn(branch, checks)
        self.assertIn("double Schema = 0.0;", reader[:validation])

    def test_update_does_not_replace_catalog_after_failed_read(self):
        writer = SOURCE.read_text().split("::AddOrUpdateEntry(", 1)[1]
        failed_read = writer.split("LoadEntries(", 1)[1].split("return false;", 1)
        self.assertEqual(len(failed_read), 2)
        self.assertIn("if (!LoadEntries(", writer)
        self.assertNotIn("WriteRecoveryCatalogEntries", failed_read[0])
        self.assertIn("WriteRecoveryCatalogEntries", failed_read[1])
