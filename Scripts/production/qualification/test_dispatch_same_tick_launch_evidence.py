"""Portable call-path contract for authored Dispatch same-tick causal evidence."""
from pathlib import Path
import unittest

WORLD = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class DispatchSameTickLaunchEvidence(unittest.TestCase):
    def test_baseline_captures_before_launch_in_same_originating_transaction(self):
        dispatch = (WORLD / "OGGatheringDispatch.cpp").read_text()
        start = dispatch.split("::Start(", 1)[1].split("::AttachClock(", 1)[0]
        self.assertLess(start.index("Store.BeginTransaction("), start.index("CaptureLaunchEvidence("))
        self.assertLess(start.index("CaptureLaunchEvidence("),
                        start.index('SetArrayField(TEXT("objective_evidence_before_launch_at_same_tick")'))
        self.assertLess(start.index('SetArrayField(TEXT("objective_evidence_before_launch_at_same_tick")'),
                        start.index("Store.AppendWorldEvent(Event,Error)"))
        self.assertIn("Clock.CommitTransactionWithDueActions({Deadline.ScheduleId}", start)

    def test_settlement_uses_matching_direct_receipt_and_keeps_legacy_conservative(self):
        dispatch = (WORLD / "OGGatheringDispatch.cpp").read_text()
        settlement = dispatch.split("::Resolve(", 1)[1]
        self.assertLess(settlement.index("VerifyIssuedDeadline(Store, Order, Current, Error, &Issuance)"),
                        settlement.index("Parse(Issuance.PayloadJson, Start)"))
        self.assertIn("LaunchBaseline.IsSet() ? &LaunchBaseline.GetValue() : nullptr",settlement)
        evidence = (WORLD / "OGDispatchAuthored.cpp").read_text()
        finder = evidence.split("bool FindDispatchEvidence(",1)[1].split("bool EvaluateDispatchObjectives(",1)[0]
        self.assertIn("Event.WorldTick>Order.ResolveWorldTick",finder)
        self.assertIn("Event.WorldTick==Order.StartWorldTick && !LaunchBaseline",finder)
        self.assertIn("LaunchBaseline->Contains(Event.EventId)) continue",finder)
        self.assertIn("if (!bPrior",finder)
        capture = evidence.split("bool OGDispatchAuthored::CaptureLaunchEvidence(",1)[1]
        self.assertIn("if (!Objective.bAllowPriorEvidence",capture)
        self.assertIn("ListWorldEventsPage(Definition.TargetLocationId",capture)
        self.assertIn("Event.WorldTick != Tick",capture)


if __name__ == "__main__":
    unittest.main()
