"""Portable common admission contract for stowed physical jobs."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class StowedAcquisitionOwnerClock(unittest.TestCase):
    def test_owner_is_proved_at_acquisition_before_allocating_container_stock(self):
        src = (ROOT / "Private/World/OGInventoryStorageService.cpp").read_text(encoding="utf-8")
        acquire = src.split("bool FOGInventoryStorageService::AcquireStowedItem(", 1)[1]
        acquire = acquire.split("bool FOGInventoryStorageService::Move(", 1)[0]
        for proof in ("CanManageIndividual(Ruler,Owner,WorldTick,NAME_None,Commandable,Error)", "if (!Commandable)"):
            self.assertLess(acquire.index(proof), acquire.index("Store.ListInventoryContainersByOwner"))
        authority = (ROOT / "Private/World/OGCharacterWorldLifeExecution.cpp").read_text()
        manage = authority.split("::CanManageIndividual(", 1)[1].split("::ListContractIndividuals(", 1)[0]
        for proof in ("Copy.ManifestationId!=EntityId", "!Copy.IsLiveLifecycle()", "Copy.AcquisitionWorldTick>WorldTick"):
            self.assertLess(manage.index(proof), manage.index("RulerId==EntityId || View.ContractRulerId==RulerId"))
