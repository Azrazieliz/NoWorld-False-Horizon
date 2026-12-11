"""Portable common admission contract for stowed physical jobs."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class StowedAcquisitionOwnerClock(unittest.TestCase):
    def test_owner_is_proved_at_acquisition_before_allocating_container_stock(self):
        src = (ROOT / "Private/World/OGInventoryStorageService.cpp").read_text(encoding="utf-8")
        acquire = src.split("bool FOGInventoryStorageService::AcquireStowedItem(", 1)[1]
        acquire = acquire.split("bool FOGInventoryStorageService::Move(", 1)[0]
        self.assertIn("Store.TryReadCharacterManifestation(Owner,Found,Recipient,Error)", acquire)
        for proof in ("Recipient.ManifestationId!=Owner", "Recipient.OwningRulerId!=Ruler",
                      "!Recipient.IsLiveLifecycle()", "Recipient.AcquisitionWorldTick>WorldTick"):
            self.assertLess(acquire.index(proof), acquire.index("Store.ListInventoryContainersByOwner"))
