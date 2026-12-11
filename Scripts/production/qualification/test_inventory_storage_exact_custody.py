"""Portable source contract for exact physical storage movement."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/World/OGInventoryStorageService.cpp").read_text()


class InventoryStorageExactCustody(unittest.TestCase):
    def test_move_review_validates_selected_stock_and_exact_body_as_of(self):
        custody = SOURCE.split("bool ReadOwnedItem(", 1)[1].split("bool IsEquipped(", 1)[0]
        self.assertIn("Owner.ManifestationId==Item.OwnerEntityId", custody)
        self.assertIn("Owner.AcquisitionWorldTick<=AsOfWorldTick.GetValue()", custody)
        review = SOURCE.split("bool FOGInventoryStorageService::ReviewPlacement(", 1)[1].split(
            "bool FOGInventoryStorageService::CheckHarvestItemOrigin(", 1)[0]
        self.assertLess(review.index("ReadAvailableAt(Item,AsOfWorldTick.GetValue()"),
                        review.index("ListContainerPlacementsForItem"))

    def test_replay_proves_same_physical_owner_origin_and_quantity(self):
        move = SOURCE.split("bool FOGInventoryStorageService::Move(", 1)[1]
        for marker in ('Previous.EventId!=Request', 'Previous.WorldTick>Tick',
                       'Previous.RelatedEntities.Contains(Reviewed.ItemId)',
                       'Owner!=Reviewed.OwnerId.ToString()', 'From!=ExpectedFrom',
                       'Amount!=LexToString(Reviewed.Amount)'):
            self.assertIn(marker, move)
