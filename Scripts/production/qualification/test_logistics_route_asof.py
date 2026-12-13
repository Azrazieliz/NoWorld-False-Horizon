"""Portable source coverage of canonical Logistics row timestamps and their live consumer."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"
STORE = (ROOT / "Persistence/OGSQLiteWorldStore.StrategyExpansion.cpp").read_text()


class LogisticsRouteAsOfTests(unittest.TestCase):
    def test_route_writer_rejects_stale_states_before_first_mutation(self):
        write = STORE.split("bool FOGSQLiteWorldStore::UpsertLogisticsRoute(", 1)[1].split(
            "bool FOGSQLiteWorldStore::TryReadLogisticsRoute(", 1)[0]
        self.assertIn("CreatedWorldTick < ExistingRoute.LatestKnownWorldTick", write)
        self.assertLess(write.index("CreatedWorldTick < ExistingRoute.LatestKnownWorldTick"), write.index("if (!UpsertEntity("))
        self.assertIn('EntityPayload->SetStringField(TEXT("route_written_world_tick_exact"), LexToString(CreatedWorldTick))', write)

    def test_live_delivery_uses_exact_readback_and_historical_creation_floor(self):
        read = STORE.split("bool FOGSQLiteWorldStore::TryReadLogisticsRoute(", 1)[1].split(
            "bool FOGSQLiteWorldStore::ListLogisticsRoutesByOwner(", 1)[0]
        self.assertIn("e.created_world_tick, e.state_json", read)
        self.assertIn("Exact != LexToString(Written)", read)
        self.assertIn("Written < OutRoute.LatestKnownWorldTick", read)
        consumer = (ROOT / "Objects/OGMerchantRestock.cpp").read_text()
        self.assertIn("Route.LatestKnownWorldTick>Tick", consumer)
        self.assertLess(consumer.index("Route.LatestKnownWorldTick>Tick"), consumer.index("FOGCivilizationLogisticsService(Store).StartShipment("))


if __name__ == "__main__":
    unittest.main()
