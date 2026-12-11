"""Portable call-path checks of direct autocommit World writers."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class WorldSqliteAutocommitCustody(unittest.TestCase):
    def test_generic_entity_and_event_autocommit_check_opened_world_first(self):
        store = (SOURCE / "Persistence/OGSQLiteWorldStore.cpp").read_text()
        for method in ("UpsertEntity", "AppendWorldEvent"):
            writer = store.split("::" + method + "(", 1)[1]
            self.assertLess(writer.index("!bTransactionActive && !OwnsOpenedWorldFile(OutError)"),
                            writer.index("sqlite3_prepare_v2("))
            self.assertIn("bTransactionActive != (sqlite3_get_autocommit(Database) == 0)", writer)

    def test_real_generation_seed_uses_direct_world_entity_writer(self):
        source = (SOURCE / "World/OGStartingRegionPresentation.cpp").read_text()
        self.assertRegex(source, r'!Store->UpsertEntity\(\s*MetadataId,\s*FName\(TEXT\("world_region_generation"')
