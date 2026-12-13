"""Portable contract: a later inventory snapshot cannot prove a past retail shortage."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class RestockDoesNotInferPastShortage(unittest.TestCase):
    def test_receiving_stock_uncertainty_cannot_allocate_supplier_property(self):
        src = (ROOT / "Source/OfflineGame/Private/Objects/OGMerchantRestock.cpp").read_text(
            encoding="utf-8"
        )
        receive = src.split("int32 OnHand=0;", 1)[1]
        receive = receive.split("TArray<FOGItemInstanceRecord> Supply;", 1)[0]
        self.assertIn("if (!Available) { CurrentStockProven=false; break; }", receive)
        self.assertLess(receive.index("if (!CurrentStockProven) continue;"), receive.index("MaximumOnHand-OnHand);"))

    def test_each_supplier_item_still_requires_positive_own_availability(self):
        src = (ROOT / "Source/OfflineGame/Private/Objects/OGMerchantRestock.cpp").read_text(
            encoding="utf-8"
        )
        supply = src.split("TArray<FOGItemInstanceRecord> Supply;", 1)[1]
        self.assertIn("if (!Available || Equipped) continue;", supply)
        self.assertLess(supply.index("FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error)"),
                        supply.index("if (!Available || Equipped) continue;"))
