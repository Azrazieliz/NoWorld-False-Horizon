"""Portable contract: never settle a storage capacity claim from newer contents."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class CompartmentCapacityCausalStock(unittest.TestCase):
    def test_existing_stock_must_be_effective_at_actual_move_or_payout_tick(self):
        src = (ROOT / "World/OGInventoryStorageService.cpp").read_text(encoding="utf-8")
        self.assertIn("FOGPhysicalItemStack::ReadAvailableAt(Stored,AsOfWorldTick.GetValue(),bAvailable,Error)", src)
        self.assertIn("Units, Review, Error, WorldTick, &bAwaitingHistory", src)
        self.assertIn("Reviewed.Destination,Fresh,Error,Tick", src)
        self.assertLess(src.index("if (bAnyAwaitingHistory)"),src.index('Error = TEXT("The required compartments cannot hold the harvested items.")'))
        self.assertIn("if (bAwaitingHistory) *bAwaitingHistory=true;", src)

    def test_native_storage_read_and_review_use_current_world_tick(self):
        src = (ROOT / "Runtime/OGGate12RulerSessionInventory.cpp").read_text(encoding="utf-8")
        self.assertIn("ReadDestinations(BoundRulerId,Item,Out,Error,Core->GetCanonicalWorldTick())", src)
        self.assertIn("Review(BoundRulerId,Item,Destination,Out,Error,Core->GetCanonicalWorldTick())", src)
