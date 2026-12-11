"""Portable contract: physical harvest items retain the exact acquisition receipt."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class HarvestItemDurableOrigin(unittest.TestCase):
    def test_three_production_modes_pass_the_exact_receipt_before_stow(self):
        for file, field in (
            ("OGGate02R1EcologyMutation.cpp", "CanonicalTick, RequestId, AcquiredItem"),
            ("OGPackagedEcologySource.cpp", "Tick,Request,Item,Compartment"),
            ("OGGatheringDispatch.cpp", "Tick, ReceiptId, Item, Compartment"),
        ):
            with self.subTest(file=file):
                src = (ROOT / file).read_text(encoding="utf-8")
                acquire = src.split(".AcquireStowedItem(", 1)[1]
                self.assertIn(field, acquire[:360])

    def test_exact_origin_is_written_before_capacity_and_receipt_commit(self):
        src = (ROOT / "OGInventoryStorageService.cpp").read_text(encoding="utf-8")
        acquire = src.split("bool FOGInventoryStorageService::AcquireStowedItem(", 1)[1]
        acquire = acquire.split("bool FOGInventoryStorageService::Move(", 1)[0]
        self.assertIn("!OriginReceiptId.IsValid()", acquire)
        self.assertLess(acquire.index('SetStringField(TEXT("origin_harvest_event_id"),OriginReceiptId.ToString())'),
                        acquire.index("Store.UpsertItemInstance(Item,WorldTick,Error)"))
        self.assertLess(acquire.index("Store.UpsertItemInstance(Item,WorldTick,Error)"),
                        acquire.index("Store.UpsertContainerContent"))
