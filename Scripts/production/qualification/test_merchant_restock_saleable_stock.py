"""Portable wiring regression for the merchant's saleable inventory projection."""
from pathlib import Path
import unittest

OBJECTS = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Objects"


class MerchantSaleableStockTests(unittest.TestCase):
    def test_on_hand_respects_the_same_canonical_equipment_exclusion_as_exchange(self):
        source = (OBJECTS / "OGMerchantRestock.cpp").read_text(encoding="utf-8")
        on_hand = source.split("int32 OnHand=0;", 1)[1].split("const int32 Limit=", 1)[0]
        self.assertIn("Store.TryReadEquipmentBindingByItem(Item.ItemId,Equipped,Binding,Error)", on_hand)
        self.assertLess(on_hand.index("if (Equipped) continue;"), on_hand.index("OnHand+="))
        exchange = (OBJECTS / "OGObjectActionService.cpp").read_text(encoding="utf-8")
        self.assertRegex(exchange, r"Input\.Disposition!=EOGObjectInputDisposition::Retain && Equipped\.Contains\(Item\.ItemId\)\)\)\s+continue;")


if __name__ == "__main__":
    unittest.main()
