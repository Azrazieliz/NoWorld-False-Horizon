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
        exact = src.index("FOGLargeNumber::TryAccumulate(ReservedLoad,Load->LoadPerUnit,Next)")
        self.assertIn("FOGLargeNumber::Compare(Load->LoadPerUnit,Rule.RouteLoadPerItem)!=0", src)
        capacity = src.index("FOGLargeNumber::Compare(Next,Route.Capacity)")
        transfer = src.index("FOGCivilizationLogisticsService(Store).StartShipment(")
        self.assertLess(exact, capacity)
        self.assertLess(capacity, transfer)
        self.assertNotIn("FOGLargeNumber::Add(Load,Rule.RouteLoadPerItem)", src)
        execution = (ROOT / "Source/OfflineGame/Private/World/OGLogisticsExecution.cpp").read_text()
        reserve = execution.split("bool ReserveCapacity(", 1)[1].split("bool EnterLeg(", 1)[0]
        self.assertLess(reserve.index("TryAccumulate(UsedRoute,Load,Required)"), reserve.index("Compare(Required,Route.Capacity)"))
        leg = execution.split("bool EnterLeg(", 1)[1]
        self.assertLess(leg.index("ReserveCapacity("), leg.index("if (!CapacityAvailable)"))
        shipment = execution.split("::StartShipment(", 1)[1].split("::RefreshShipmentDeadline(", 1)[0]
        self.assertIn("if (!Committed)", shipment)
        self.assertLess(shipment.index("!EnterLeg("), shipment.index("Store.CommitTransaction("))
