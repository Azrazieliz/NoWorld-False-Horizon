"""Portable contract: both direct harvest replay modes prove actual item creation."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class DirectHarvestTypedItemOrigin(unittest.TestCase):
    def test_exact_origin_is_checked_as_historical_proof_not_current_custody(self):
        src = (ROOT / "OGInventoryStorageService.cpp").read_text(encoding="utf-8")
        check = src.split("bool FOGInventoryStorageService::CheckHarvestItemOrigin(", 1)[1]
        check = check.split("bool FOGInventoryStorageService::AcquireStowedItem(", 1)[0]
        self.assertIn('Receipt.HasField(TEXT("harvest_stock_origin"))', check)
        self.assertIn('History->HasField(TEXT("origin_harvest_event_id"))', check)
        self.assertIn("Item.DefinitionId==Definition", check)
        self.assertIn("Item.CreatedWorldTick==Event.WorldTick", check)
        self.assertIn("Origin==Event.EventId.ToString()", check)
        self.assertNotIn("OwnerEntityId", check)

    def test_streamed_and_packaged_writers_opt_into_the_typed_proof(self):
        for file in ("OGGate02R1EcologyMutation.cpp", "OGPackagedEcologySource.cpp"):
            with self.subTest(file=file):
                src = (ROOT / file).read_text(encoding="utf-8")
                self.assertIn('SetStringField(TEXT("harvest_stock_origin"),TEXT("v1"))', src)
                self.assertIn("FOGInventoryStorageService::CheckHarvestItemOrigin(", src)
