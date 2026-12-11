"""Portable contract: storage moves participate in physical stock chronology."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class StoragePhysicalMutationClock(unittest.TestCase):
    def test_move_shares_clock_with_consumption_and_commits_it_atomically(self):
        src = (ROOT / "Private/World/OGInventoryStorageService.cpp").read_text(encoding="utf-8")
        move = src.split("bool FOGInventoryStorageService::Move(", 1)[1]
        self.assertIn("FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error)", move)
        self.assertIn("FOGPhysicalItemStack::MutationTickField,LexToString(Tick)", move)
        self.assertLess(move.index("if (!Available)"), move.index("Store.DeleteContainerContentsForItem"))
        self.assertLess(move.index("Store.UpsertItemInstance(Item,Tick,Error)"),
                        move.index("Store.AppendWorldEvent(Event,Error)"))
        stack = (ROOT / "Private/World/OGPhysicalItemStack.cpp").read_text(encoding="utf-8")
        self.assertIn("History->HasField(MutationTickField)", stack)
