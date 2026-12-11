"""Portable contract: all stowed rewards preserve an installed item archetype."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class StowedResourceArchetype(unittest.TestCase):
    def test_exact_native_object_initializes_reward_inside_stow_transaction(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGInventoryStorageService.cpp").read_text(
            encoding="utf-8"
        )
        acquire = src.split("bool FOGInventoryStorageService::AcquireStowedItem(", 1)[1]
        acquire = acquire.split("bool FOGInventoryStorageService::Move(", 1)[0]
        self.assertIn('Library->Resolve(TEXT("object"),ItemDefinition)', acquire)
        self.assertIn("Archetype->DefinitionId!=ItemDefinition", acquire)
        for marker in ('InitialRankId', 'InitialQualityId', 'InitialDurabilityJson', 'InitialEvolutionJson'):
            self.assertIn("Archetype->" + marker, acquire)
        self.assertLess(acquire.index("Store.BeginTransaction(Error)"), acquire.index("Store.UpsertItemInstance(Item,WorldTick,Error)"))
        self.assertLess(acquire.index("Store.UpsertItemInstance(Item,WorldTick,Error)"), acquire.index("Store.UpsertContainerContent"))
        self.assertIn("if (ObjectAsset)", acquire)
        self.assertEqual(acquire.count("Store.UpsertItemInstance(Item,WorldTick,Error)"), 1)
