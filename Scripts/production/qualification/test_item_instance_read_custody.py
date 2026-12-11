"""Portable checks of the canonical typed item ownership decoder."""
from pathlib import Path
import sqlite3
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Items.cpp"
)


class ItemInstanceReadCustody(unittest.TestCase):
    def test_existing_malformed_owner_is_not_published_as_unowned(self):
        src = SOURCE.read_text()
        item = src.split("bool DecodeItemInstanceRow(", 1)[1].split("::UpsertItemInstance(", 1)[0]
        for marker in (
            'FName(*ItemColumnText(Statement, FirstColumn + 8)) != TEXT("item")',
            "sqlite3_column_type(Statement, FirstColumn + 1) != SQLITE_NULL && !Item.OwnerEntityId.IsValid()",
            "sqlite3_column_type(Statement, FirstColumn + 2) != SQLITE_NULL && !Item.CurrentRankId.IsValid()",
            "sqlite3_column_type(Statement, FirstColumn + 3) != SQLITE_NULL && !Item.QualityId.IsValid()",
        ):
            self.assertLess(item.index(marker), item.index("OutItem = MoveTemp(Item);"))
        point = src.split("::TryReadItemInstance(", 1)[1].split("::ListItemInstancesByOwner(", 1)[0]
        self.assertIn("bOutFound = DecodeItemInstanceRow", point)

    def test_sqlite_foreign_key_does_not_prove_exact_owner_identity(self):
        with sqlite3.connect(":memory:") as db:
            db.executescript(
                "PRAGMA foreign_keys=ON;"
                "CREATE TABLE entities(id TEXT PRIMARY KEY);"
                "CREATE TABLE items(owner TEXT REFERENCES entities(id));"
                "INSERT INTO entities VALUES ('malformed-owner');"
                "INSERT INTO items VALUES ('malformed-owner'), (NULL);"
            )
            self.assertEqual(db.execute("PRAGMA foreign_key_check").fetchall(), [])
            self.assertEqual(db.execute("SELECT typeof(owner) FROM items").fetchall(), [("text",), ("null",)])
