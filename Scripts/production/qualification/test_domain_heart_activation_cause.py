"""Portable source contract for first canonical Domain-heart activation."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class DomainHeartActivationCauseTests(unittest.TestCase):
    def test_creation_proof_precedes_any_authoritative_activation_write(self):
        store = (ROOT / "Persistence/OGSQLiteWorldStore.Territory.cpp").read_text()
        read = store.split("bool FOGSQLiteWorldStore::TryReadDomainCore(", 1)[1]
        self.assertIn("e.created_world_tick", read)
        self.assertIn("OutCore.CreatedWorldTick = sqlite3_column_int64(Statement, 9)", read)
        service = (ROOT / "World/OGDomainCoreService.cpp").read_text()
        activate = service.split("bool FOGDomainCoreService::ActivateAwakenedCoreAsHeart(", 1)[1].split(
            "bool FOGDomainCoreService::MarkHeartLostIfActive(", 1)[0]
        self.assertIn("Core.CreatedWorldTick > WorldTick", activate)
        self.assertLess(activate.index("Core.CreatedWorldTick > WorldTick"), activate.index("Store.UpsertTerritoryDomainState("))

    def test_existing_active_heart_does_not_repeat_activation_or_report(self):
        service = (ROOT / "World/OGDomainCoreService.cpp").read_text()
        activate = service.split("bool FOGDomainCoreService::ActivateAwakenedCoreAsHeart(", 1)[1].split(
            "bool FOGDomainCoreService::MarkHeartLostIfActive(", 1)[0]
        self.assertIn("if (bOutChanged) *bOutChanged = false", activate)
        self.assertLess(activate.index("State.ActiveCoreId == Core.CoreId"),
                        activate.index('TEXT("domain.heart_activated")'))
        self.assertGreater(activate.index("if (bOutChanged) *bOutChanged = true"),
                           activate.index("Store.AppendWorldEvent("))
        runtime = (ROOT / "Runtime/OGFoundationStrategicRuntime.cpp").read_text()
        self.assertIn("ActivateAwakenedCoreAsHeart(Context.CoreId, C.WorldTick, Error, &Result.bChanged)", runtime)


if __name__ == "__main__":
    unittest.main()
