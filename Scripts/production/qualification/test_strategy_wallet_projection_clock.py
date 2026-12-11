"""Portable contract: strategic display and paid project review share the World tick."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class StrategyWalletProjectionClock(unittest.TestCase):
    def test_strategic_resource_and_issued_order_cost_quote_use_as_of_wallet(self):
        src = (ROOT / "Runtime/OGFoundationStrategicRuntime.cpp").read_text(encoding="utf-8")
        ui = (ROOT / "UI/OGGate12NativeRulerProjects.cpp").read_text(encoding="utf-8")
        self.assertIn("Store.TryReadResourceBalance(C.OwnerId, ResourceId, bKnown, Balance.Amount, Error, Tick)", src)
        self.assertIn("Runtime.Store->TryReadResourceBalance(Session.BoundRulerId, Cost.ResourceId, bFound, Balance, Error, Runtime.Tick)", ui)
        self.assertIn("ScheduleContext.ResourceIds.Reset();", src)
        self.assertIn("BuildProjection(ScheduleContext, Clock.GetCanonicalWorldTick()", src)
