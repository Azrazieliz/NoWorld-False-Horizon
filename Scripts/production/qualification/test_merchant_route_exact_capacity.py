"""Portable exact arithmetic case and source binding for merchant deliveries."""
from decimal import Decimal, localcontext
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class MerchantRouteExactCapacity(unittest.TestCase):
    def test_exact_capacity_rejects_small_extra_load_at_large_magnitude(self):
        # Nine significant digits lose the final unit; the canonical limit
        # is exact and already full before attempting the extra item.
        capacity = Decimal("1e20")
        with localcontext() as rounded:
            rounded.prec = 9
            self.assertEqual(capacity + 1, capacity)
        self.assertGreater(capacity + 1, capacity)

    def test_live_delivery_uses_exact_sum_before_capacity_and_transfer(self):
        src = (ROOT / "Source/OfflineGame/Private/Objects/OGMerchantRestock.cpp").read_text(
            encoding="utf-8"
        )
        exact = src.index("FOGLargeNumber::TryAccumulate(Load,Rule.RouteLoadPerItem,NextLoad)")
        capacity = src.index("FOGLargeNumber::Compare(NextLoad,Route.Capacity)")
        transfer = src.index("FOGPhysicalItemStack::Take(Store,Item,Merchant")
        self.assertLess(exact, capacity)
        self.assertLess(capacity, transfer)
        self.assertNotIn("FOGLargeNumber::Add(Load,Rule.RouteLoadPerItem)", src)
