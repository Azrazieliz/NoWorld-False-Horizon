"""Portable canonical World/clock ownership for strategic launch and recovery."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class StrategyClockStoreLeaseTests(unittest.TestCase):
    def test_existing_public_clock_owners_reject_wrong_world_before_mutation(self):
        cpp = (SRC / "Private/World/OGGatheringDispatch.cpp").read_text()
        start = cpp.split("bool FOGGatheringDispatch::Start(", 1)[1]
        attach = cpp.split("bool FOGGatheringDispatch::AttachClock(", 1)[1]
        self.assertLess(start.index("!Clock.IsBoundToStore(Store)"), start.index("Store.BeginTransaction("))
        self.assertLess(start.index("Clock.GetGameplayObservationTick()"), start.index("Store.BeginTransaction("))
        self.assertLess(start.index("!Clock.IsBoundToStore(Store) || Tick < 0"), start.index("Store.BeginTransaction("))
        self.assertLess(start.index("bNestedExecution && !Clock.IsResolvingGameplayAction()"), start.index("Store.BeginTransaction("))
        self.assertLess(attach.index("!Clock.IsBoundToStore(Store)"), attach.index("Clock.RegisterResolver("))
        self.assertLess(attach.index("Store.IsWriteTransactionActive()"), attach.index("RegisterOrder(Store,Clock"))

    def test_project_recovery_and_diagnostic_registry_share_the_same_world(self):
        cpp = (SRC / "Private/Runtime/OGFoundationStrategicRuntime.cpp").read_text()
        for method, first_effect in (("BindScheduledActions", "RegisterClockResolvers(Clock)"),
                                     ("RestoreProjectDeadlines", "Store.ListWorldEventsPage(")):
            body = cpp.split(f"bool FOGFoundationStrategicRuntime::{method}(", 1)[1]
            self.assertLess(body.index("!Clock.IsBoundToStore(Store)"), body.index(first_effect))
            self.assertLess(body.index("Clock.GetCanonicalWorldTick() < 0"), body.index(first_effect))
        header = (SRC / "Public/Runtime/OGCanonicalClockRuntime.h").read_text()
        self.assertIn("return &Store == &InStore;", header)


if __name__ == "__main__":
    unittest.main()
