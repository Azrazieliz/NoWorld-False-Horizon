"""Portable SQLite tests against the exact wallet writer and historical read fence."""
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Territory.cpp"


class ResourceWalletTimelineTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("CREATE TABLE entities(id TEXT PRIMARY KEY, created_world_tick INTEGER)")
        self.db.execute("INSERT INTO entities VALUES ('old',0),('late',9007199254740993),('malformed',9.5)")
        self.db.execute("CREATE TABLE resource_balances(owner_entity_id TEXT, resource_content_id TEXT, amount INTEGER, PRIMARY KEY(owner_entity_id,resource_content_id))")
        self.db.execute("INSERT INTO resource_balances VALUES ('old','stock',15)")
        self.db.executescript((ROOT / "Database/Migrations/0019_exact_resource_wallet_timeline.sql").read_text())
        self.src = STORE.read_text()
        body = self.src.split("bool FOGSQLiteWorldStore::SetResourceBalance(", 1)[1]
        self.sql = "".join(re.findall(r'"([^"]*)"', body.split("const char* Sql =", 1)[1].split(
            "if (sqlite3_prepare_v2", 1)[0]))

    def save(self, owner, amount, tick):
        return self.db.execute(self.sql, (owner, "stock", amount, tick)).rowcount

    def test_exact_updates_never_rewind_or_lose_the_known_marker(self):
        tick = 9007199254740993
        self.assertEqual(self.db.execute("SELECT updated_world_tick FROM resource_balances").fetchone(), (None,))
        self.assertEqual(self.save("old", 17, tick), 1)
        self.assertEqual(self.save("old", 16, tick-1), 0)
        self.assertEqual(self.save("old", 18, None), 0)
        self.assertEqual(self.save("old", 17, None), 1)
        self.assertEqual(self.save("old", 18, tick), 1)
        self.assertEqual(self.save("old", 19, tick+1), 1)
        self.assertEqual(self.db.execute("SELECT amount, updated_world_tick FROM resource_balances").fetchone(), (19, tick+1))

    def test_wallet_mutation_cannot_predate_its_exact_owner(self):
        born = 9007199254740993
        self.assertEqual(self.save("late", 12, born - 1), 0)
        self.assertEqual(self.save("late", 12, born), 1)
        self.assertEqual(self.save("malformed", 12, born), 0)
        self.assertEqual(self.save("missing", 12, born), 0)

    def test_wallet_read_proves_owner_birth_without_rewriting_legacy_stock(self):
        reader = self.src.split("bool FOGSQLiteWorldStore::TryReadResourceBalance(", 1)[1]
        self.assertIn("LEFT JOIN entities owner ON owner.id = b.owner_entity_id", reader)
        self.assertIn("OwnerBirthTick > AsOfWorldTick.GetValue()", reader)
        self.assertIn("LatestWorldTick < OwnerBirthTick", reader)
        self.assertIn("sqlite3_column_type(Statement, 1) != SQLITE_NULL", reader)

    def test_actual_late_project_does_not_spend_future_stock(self):
        reader = self.src.split("bool FOGSQLiteWorldStore::TryReadResourceBalance(", 1)[1]
        self.assertIn("LatestWorldTick > AsOfWorldTick.GetValue()", reader)
        project = (ROOT / "Source/OfflineGame/Private/World/OGProjectService.cpp").read_text()
        phase = project.split("bool SettleConditionalPhase(", 1)[1]
        self.assertIn("bFound, Balance, Error, Phase.ResolveWorldTick)", phase)
        self.assertIn("Balances.FindChecked(Resource), Error, Phase.ResolveWorldTick)", phase)


if __name__ == "__main__":
    unittest.main()
