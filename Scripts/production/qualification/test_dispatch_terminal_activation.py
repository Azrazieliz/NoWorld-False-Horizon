"""Portable source contract for activated Dispatch settlement authority."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGGatheringDispatch.cpp"


class DispatchTerminalActivationTests(unittest.TestCase):
    def test_terminal_resolver_rereads_active_schedule_and_unique_receipt_before_effects(self):
        src = SOURCE.read_text(encoding="utf-8").split("::Resolve(", 1)[1]
        fence = src.split("bool Found=false; FOGDispatchRecord Order;", 1)[0]
        self.assertIn("Store.TryReadWorldDirectorSchedule(Schedule.ScheduleId", fence)
        self.assertLess(fence.index("Store.BeginTransaction("), fence.index("Store.TryReadWorldDirectorSchedule("))
        self.assertIn("Current.Status!=TEXT(\"active\")", fence)
        self.assertIn("Current.DecisionProvenanceJson!=Schedule.DecisionProvenanceJson", fence)
        self.assertIn("Current.ResolutionSeed!=Schedule.ResolutionSeed", fence)
        self.assertIn("world_director.activated", fence)
        self.assertIn("Activation.Num()!=1", fence)
        self.assertIn("Activation[0].PrimaryEntity!=Current.ScheduleId", fence)
        self.assertIn("Activation[0].WorldTick<Current.ScheduledStartWorldTick || Activation[0].WorldTick>Tick", fence)
        self.assertIn("ActivatedContent!=Current.ContentId.ToString()", fence)
        self.assertLess(src.index("world_director.activated"), src.index("ResolveDispatchWithAuthority("))


if __name__ == "__main__":
    unittest.main()
